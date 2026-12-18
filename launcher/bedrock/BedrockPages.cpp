// SPDX-License-Identifier: GPL-3.0-only
#include "BedrockPages.h"

#include <QApplication>
#include <QCheckBox>
#include <QDesktopServices>
#include <QFileDialog>
#include <QProgressDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QRegularExpression>
#include <QProcessEnvironment>
#include <QFile>
#include <QPushButton>
#include <QSet>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include "Application.h"
#include "FileSystem.h"
#include "InstanceList.h"
#include "settings/INISettingsObject.h"
#include "ui/dialogs/NewInstanceDialog.h"
#include "ui/dialogs/ProgressDialog.h"
#include "MMCZip.h"
#include "archive/ExportToZipTask.h"

#include "BedrockInstance.h"
#include "BedrockInstaller.h"
#include "BedrockIntegration.h"
#include "BedrockStore.h"
#include "BedrockVersionList.h"

namespace Bedrock {

// ---------------------------------------------------------------- VersionPicker

VersionPicker::VersionPicker(QWidget* parent) : QWidget(parent)
{
    m_filter = new QLineEdit;
    m_filter->setPlaceholderText(tr("Search versions..."));
    m_filter->setClearButtonEnabled(true);
    m_release = new QCheckBox(tr("Releases"));
    m_release->setChecked(true);
    m_preview = new QCheckBox(tr("Previews"));
    auto* refresh = new QPushButton(QIcon::fromTheme("refresh"), tr("Refresh"));

    auto* filterRow = new QHBoxLayout;
    filterRow->addWidget(m_filter, 1);
    filterRow->addWidget(m_release);
    filterRow->addWidget(m_preview);
    filterRow->addWidget(refresh);

    m_tree = new QTreeWidget;
    m_tree->setHeaderLabels({ tr("Version"), tr("Released"), tr("Type"), tr("Downloaded") });
    m_tree->setRootIsDecorated(false);
    m_tree->setUniformRowHeights(true);
    m_tree->setAlternatingRowColors(true);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int c = 1; c <= 3; ++c)
        m_tree->header()->setSectionResizeMode(c, QHeaderView::ResizeToContents);

    m_status = new QLabel;
    m_status->setWordWrap(true);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addLayout(filterRow);
    layout->addWidget(m_tree, 1);
    layout->addWidget(m_status);

    connect(m_filter, &QLineEdit::textChanged, this, &VersionPicker::rebuild);
    connect(m_release, &QCheckBox::toggled, this, &VersionPicker::rebuild);
    connect(m_preview, &QCheckBox::toggled, this, &VersionPicker::rebuild);
    connect(refresh, &QPushButton::clicked, this, [this] {
        m_status->setText(tr("Refreshing..."));
        versionList()->refresh();
    });
    connect(m_tree, &QTreeWidget::currentItemChanged, this, &VersionPicker::selectionChanged);
    connect(versionList(), &VersionList::updated, this, [this] {
        m_status->clear();
        rebuild();
    });
    connect(versionList(), &VersionList::refreshFailed, this,
            [this](const QString& err) { m_status->setText(tr("Could not refresh the version list: %1").arg(err)); });
    rebuild();
}

const Version* VersionPicker::selected() const
{
    auto* item = m_tree->currentItem();
    return item ? versionList()->find(item->data(0, Qt::UserRole).toString()) : nullptr;
}

void VersionPicker::select(const QString& id)
{
    m_wanted = id;
    if (id.startsWith("preview-") && !m_preview->isChecked())
        m_preview->setChecked(true);  // triggers rebuild
    else
        rebuild();
}

void VersionPicker::rebuild()
{
    const QString keep = m_tree->currentItem() ? m_tree->currentItem()->data(0, Qt::UserRole).toString() : m_wanted;
    QSet<QString> downloaded;
    for (const auto& iv : store()->installed())
        downloaded.insert(iv.id);

    m_tree->clear();
    QTreeWidgetItem* toSelect = nullptr;
    QTreeWidgetItem* first = nullptr;
    const QString filter = m_filter->text().trimmed();
    for (const auto& v : versionList()->versions()) {
        if (v.preview ? !m_preview->isChecked() : !m_release->isChecked())
            continue;
        if (!filter.isEmpty() && !v.name.contains(filter, Qt::CaseInsensitive))
            continue;
        auto* item = new QTreeWidgetItem(m_tree, { v.name, v.released.isValid() ? QLocale().toString(v.released, QLocale::ShortFormat) : QString(),
                                                   v.preview ? tr("Preview") : tr("Release"),
                                                   downloaded.contains(v.id()) ? tr("Yes") : QString() });
        item->setData(0, Qt::UserRole, v.id());
        if (!first)
            first = item;
        if (v.id() == keep)
            toSelect = item;
    }
    if (versionList()->versions().isEmpty())
        m_status->setText(tr("Loading versions..."));
    m_tree->setCurrentItem(toSelect ? toSelect : first);
    emit selectionChanged();
}

// ---------------------------------------------------------------- NewInstancePage

NewInstancePage::NewInstancePage(NewInstanceDialog* dialog, QWidget* parent) : QWidget(parent), m_dialog(dialog)
{
    m_picker = new VersionPicker;
#ifdef Q_OS_WIN
    auto* note = new QLabel(tr("The game is downloaded the first time you launch the instance. "
                               "Needs Windows Developer Mode and Minecraft for Windows on your Microsoft account."));
#else
    auto* note = new QLabel(tr("The build is downloaded from the configured build address the first time you launch the instance, "
                               "or imported on its Version page. It runs through BedrockOnLinux (WineGDK) with your Microsoft account."));
#endif
    note->setWordWrap(true);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(m_picker, 1);
    layout->addWidget(note);
    connect(m_picker, &VersionPicker::selectionChanged, this, &NewInstancePage::suggestCurrent);
}

void NewInstancePage::suggestCurrent()
{
    if (!isOpened)
        return;
    const Version* v = m_picker->selected();
    if (!v) {
        m_dialog->setSuggestedPack();
        return;
    }
    m_dialog->setSuggestedPack(tr("Bedrock %1%2").arg(v->name, v->preview ? tr(" Preview") : QString()), new CreationTask(*v));
    m_dialog->setSuggestedIcon("bedrock");
}

// ---------------------------------------------------------------- InstanceVersionPage

InstanceVersionPage::InstanceVersionPage(BedrockInstance* inst, QWidget* parent) : QWidget(parent), m_inst(inst)
{
    m_current = new QLabel;
    m_picker = new VersionPicker;
    auto* use = new QPushButton(tr("Use selected version"));
    auto* folder = new QPushButton(QIcon::fromTheme("viewfolder"), tr("Game files"));
    auto* importBuild = new QPushButton(QIcon::fromTheme("import"), tr("Import build..."));
    importBuild->setToolTip(tr("Install this instance's version from a build archive (.zip made with \"Export build\")."));
    auto* exportBuild = new QPushButton(QIcon::fromTheme("export"), tr("Export build..."));
    exportBuild->setToolTip(tr("Save this instance's installed version as a build archive, to install it on another computer."));
    auto* cleanup = new QPushButton(QIcon::fromTheme("delete"), tr("Delete unused downloads"));
    cleanup->setToolTip(tr("Delete downloaded Bedrock versions that no instance uses. Worlds are not affected."));

    auto* buttons = new QHBoxLayout;
    buttons->addWidget(use);
    buttons->addStretch(1);
    buttons->addWidget(importBuild);
    buttons->addWidget(exportBuild);
    buttons->addWidget(folder);
    buttons->addWidget(cleanup);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(m_current);
    layout->addWidget(m_picker, 1);
    layout->addLayout(buttons);

    connect(use, &QPushButton::clicked, this, [this] {
        const Version* v = m_picker->selected();
        if (!v)
            return;
        if (m_inst->isRunning()) {
            QMessageBox::information(this, tr("Instance running"), tr("Close the game before changing its version."));
            return;
        }
        m_inst->setVersion(*v);
        updateLabel();
    });
    connect(folder, &QPushButton::clicked, this, [this] {
        const auto installed = store()->installed();
        const auto* iv = store()->findInstalled(installed, m_inst->versionId());
        QDesktopServices::openUrl(QUrl::fromLocalFile(iv ? iv->dir : store()->versionsDir()));
    });
    connect(cleanup, &QPushButton::clicked, this, &InstanceVersionPage::removeUnused);
    connect(importBuild, &QPushButton::clicked, this, &InstanceVersionPage::importBuild);
    connect(exportBuild, &QPushButton::clicked, this, &InstanceVersionPage::exportBuild);
    updateLabel();
}

Version InstanceVersionPage::instanceVersion() const
{
    if (const Version* v = versionList()->find(m_inst->versionId()))
        return *v;
    Version v;
    v.name = m_inst->versionName();
    v.preview = m_inst->isPreview();
    v.kind = m_inst->packageKind();
    return v;
}

void InstanceVersionPage::importBuild()
{
    if (m_inst->isRunning()) {
        QMessageBox::information(this, tr("Instance running"), tr("Close the game first."));
        return;
    }
    const Version v = instanceVersion();
    const QString file = QFileDialog::getOpenFileName(this, tr("Import Bedrock %1 build").arg(v.name), QDir::homePath(),
                                                      tr("Build archives (*.zip)"));
    if (file.isEmpty())
        return;

    auto* installer = new Installer(store(), v, this);
    installer->setLocalArchive(file);
    auto* dialog = new QProgressDialog(tr("Importing %1...").arg(v.name), tr("Cancel"), 0, 0, this);
    dialog->setWindowModality(Qt::WindowModal);
    dialog->setMinimumDuration(0);
    connect(dialog, &QProgressDialog::canceled, installer, &Installer::cancel);
    connect(installer, &Installer::progress, dialog, [dialog](const QString& status, qint64, qint64) { dialog->setLabelText(status); });
    connect(installer, &Installer::finished, this, [this, installer, dialog, v](bool ok, const QString& error) {
        installer->deleteLater();
        dialog->deleteLater();
        if (ok)
            QMessageBox::information(this, tr("Imported"), tr("Bedrock %1 is installed.").arg(v.name));
        else
            QMessageBox::warning(this, tr("Import failed"), error);
        updateLabel();
    });
    dialog->show();
    installer->start();
}

void InstanceVersionPage::exportBuild()
{
    const auto installed = store()->installed();
    const InstalledVersion* iv = store()->findInstalled(installed, m_inst->versionId());
    if (!iv) {
        QMessageBox::information(this, tr("Not installed"),
                                 tr("Bedrock %1 is not installed yet. Launch the instance once to install it.").arg(m_inst->versionName()));
        return;
    }
    const QString output = QFileDialog::getSaveFileName(this, tr("Export Bedrock %1 build").arg(iv->name),
                                                        QDir(QDir::homePath()).filePath(iv->id + ".zip"), tr("Build archives (*.zip)"));
    if (output.isEmpty())
        return;

    QFileInfoList files;
    MMCZip::collectFileListRecursively(iv->dir, nullptr, &files,
                                       [](const QFileInfo& f) { return f.fileName() == ".prism-bol-prepared"; });
    auto task = makeShared<MMCZip::ExportToZipTask>(output, iv->dir, files, "", false);
    ProgressDialog progress(this);
    progress.execWithTask(task.get());
    if (task->wasSuccessful())
        QMessageBox::information(this, tr("Exported"),
                                 tr("Saved %1.\n\nUpload it so that the build download address finds it as %2.zip, "
                                    "or import it on the other computer.")
                                     .arg(output, iv->id));
    else
        QMessageBox::warning(this, tr("Export failed"), task->failReason());
}

void InstanceVersionPage::openedImpl()
{
    m_picker->select(m_inst->versionId());
}

void InstanceVersionPage::updateLabel()
{
    m_current->setText(tr("<b>Current version:</b> %1 %2")
                           .arg(m_inst->versionName(), m_inst->isPreview() ? tr("(Preview)") : tr("(Release)")));
}

void InstanceVersionPage::removeUnused()
{
    QSet<QString> used;
    auto* instances = APPLICATION->instances();
    for (int i = 0; i < instances->count(); ++i)
        if (auto* b = dynamic_cast<BedrockInstance*>(instances->at(i)))
            used.insert(b->versionId());

    QList<InstalledVersion> unused;
    QStringList names;
    for (const auto& iv : store()->installed()) {
        if (!used.contains(iv.id)) {
            unused << iv;
            names << iv.name + (iv.preview ? " (Preview)" : "");
        }
    }
    if (unused.isEmpty()) {
        QMessageBox::information(this, tr("Nothing to delete"), tr("Every downloaded version is used by an instance."));
        return;
    }
    if (QMessageBox::question(this, tr("Delete unused downloads"),
                              tr("Delete these downloaded versions?\n\n%1\n\nWorlds are not affected.").arg(names.join('\n'))) !=
        QMessageBox::Yes)
        return;

    // Remove one after another (each may need to unregister a package).
    auto next = std::make_shared<std::function<void(int)>>();
    *next = [this, unused, next](int i) {
        if (i >= unused.size()) {
            m_picker->select(m_inst->versionId());
            return;
        }
        store()->removeVersion(unused[i], [this, unused, next, i](const PsResult& r) {
            if (!r.ok)
                QMessageBox::warning(this, tr("Delete failed"), tr("Could not delete %1:\n%2").arg(unused[i].name, r.err));
            (*next)(i + 1);
        });
    };
    (*next)(0);
}

// ---------------------------------------------------------------- CreationTask

void CreationTask::executeTask()
{
    setStatus(tr("Creating Bedrock instance %1").arg(m_version.name));
    setAbortable(true);
    writeInstance();

    const auto installed = store()->installed();
    if (store()->findInstalled(installed, m_version.id()))
        return prepare();  // shared between instances: already downloaded

    if (m_version.kind == PackageKind::Gdk) {
        // Installing a GDK build temporarily replaces whatever build of the package Windows has (no-op on Linux).
        confirmReplacingStoreInstall(QApplication::activeWindow(), m_version.preview, [this](bool proceed) {
            if (proceed)
                install();
            else
                emitAborted();
        });
    } else {
        install();
    }
}

void CreationTask::writeInstance()
{
    BedrockInstance inst(m_globalSettings, std::make_unique<INISettingsObject>(FS::PathCombine(m_stagingPath, "instance.cfg")),
                         m_stagingPath);
    const SettingsObject::Lock lock(inst.settings());
    inst.setVersion(m_version);
    inst.setName(name());
    // The dialog only shows suggested icons; unless the user picked one, it hands us "default" (grass).
    inst.setIconKey(m_instIcon.isEmpty() || m_instIcon == "default" ? QStringLiteral("bedrock") : m_instIcon);
}

void CreationTask::install()
{
    if (m_aborting)
        return emitAborted();
    auto* installer = new Installer(store(), m_version, this);
    m_installer = installer;
    connect(installer, &Installer::progress, this, [this](const QString& status, qint64 done, qint64 total) {
        setStatus(status);
        if (total > 0) {
            setDetails(tr("%1 of %2").arg(QLocale().formattedDataSize(done), QLocale().formattedDataSize(total)));
            setProgress(done, total);
        } else {
            setDetails({});
            setProgress(0, 0);
        }
    });
    connect(installer, &Installer::finished, this, [this, installer](bool ok, const QString& error) {
        installer->deleteLater();
        if (ok)
            prepare();
        else if (m_aborting)
            emitAborted();
        else
            emitFailed(tr("Installing Bedrock %1 failed:\n%2").arg(m_version.name, error));
    });
    installer->start();
}

void CreationTask::prepare()
{
#ifdef Q_OS_WIN
    emitSucceeded();
#else
    if (m_aborting)
        return emitAborted();
    const auto installed = store()->installed();
    const InstalledVersion* v = store()->findInstalled(installed, m_version.id());
    if (!v)
        return emitFailed(tr("Bedrock %1 was installed but cannot be found.").arg(m_version.name));
    if (QFile::exists(QDir(v->dir).filePath(BOL_PREPARED_MARKER)))
        return emitSucceeded();

    const QString bol = ensureBolExecutable(QApplication::activeWindow());
    if (bol.isEmpty())
        return emitSucceeded();  // the game is installed; launching asks again and prepares it then
    QString error;
    if (!store()->pointBolAt(*v, &error))
        return emitFailed(error);

    setStatus(tr("Preparing Bedrock %1...").arg(m_version.name));
    setDetails({});
    setProgress(0, 0);
    m_output.clear();

    auto* proc = new QProcess(this);
    m_proc = proc;
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("BOL_HOME", store()->bolHome());
    env.insert("NO_COLOR", "1");
    proc->setProcessEnvironment(env);
    proc->setWorkingDirectory(store()->bolHome());
    proc->setProcessChannelMode(QProcess::MergedChannels);
    connect(proc, &QProcess::readyReadStandardOutput, this, [this, proc] {
        static const QRegularExpression ansi(QStringLiteral("\\x1b\\[[0-9;?]*[A-Za-z]"));
        static const QRegularExpression lineBreak(QStringLiteral("[\\r\\n]"));
        for (QString line : QString::fromUtf8(proc->readAllStandardOutput()).split(lineBreak)) {
            line = line.remove(ansi).trimmed();
            if (line.isEmpty())
                continue;
            // Shown beside the status: keep it short so it doesn't squeeze the status into a narrow column.
            constexpr int maxDetails = 48;
            setDetails(line.size() > maxDetails ? line.left(maxDetails - 1).trimmed() + QChar(0x2026) : line);
            m_output << line;  // full lines go into the error message if setup fails
            if (m_output.size() > 15)
                m_output.removeFirst();
        }
    });
    connect(proc, &QProcess::errorOccurred, this, [this, proc, bol](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart)
            return;
        proc->deleteLater();
        emitFailed(tr("Could not start %1: %2").arg(bol, proc->errorString()));
    });
    connect(proc, &QProcess::finished, this, [this, proc, dir = v->dir](int code, QProcess::ExitStatus exit) {
        proc->deleteLater();
        if (m_aborting)
            return emitAborted();
        if (exit != QProcess::NormalExit || code != 0)
            return emitFailed(tr("Preparing Bedrock %1 failed (bedrock-on-linux setup, exit code %2):\n\n%3")
                                  .arg(m_version.name)
                                  .arg(code)
                                  .arg(m_output.join('\n')));
        QFile marker(QDir(dir).filePath(BOL_PREPARED_MARKER));
        if (marker.open(QIODevice::WriteOnly))
            marker.close();
        emitSucceeded();
    });
    proc->start(bol, { "setup" });
#endif
}

bool CreationTask::abort()
{
    if (!isRunning())
        return false;
    m_aborting = true;
    if (m_installer)
        m_installer->cancel();  // reports back through Installer::finished
    if (m_proc && m_proc->state() != QProcess::NotRunning) {
        m_proc->terminate();
        if (!m_proc->waitForFinished(10000))
            m_proc->kill();
    }
    return true;
}

}  // namespace Bedrock
