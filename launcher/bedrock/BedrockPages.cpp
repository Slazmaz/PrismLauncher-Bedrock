// SPDX-License-Identifier: GPL-3.0-only
#include "BedrockPages.h"

#include <QCheckBox>
#include <QDesktopServices>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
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

#include "BedrockInstance.h"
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
    auto* note = new QLabel(tr("The game is downloaded the first time you launch the instance. "
                               "Needs Windows Developer Mode and Minecraft for Windows on your Microsoft account."));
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
    auto* cleanup = new QPushButton(QIcon::fromTheme("delete"), tr("Delete unused downloads"));
    cleanup->setToolTip(tr("Delete downloaded Bedrock versions that no instance uses. Worlds are not affected."));

    auto* buttons = new QHBoxLayout;
    buttons->addWidget(use);
    buttons->addStretch(1);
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
    updateLabel();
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
    BedrockInstance inst(m_globalSettings, std::make_unique<INISettingsObject>(FS::PathCombine(m_stagingPath, "instance.cfg")),
                         m_stagingPath);
    {
        const SettingsObject::Lock lock(inst.settings());
        inst.setVersion(m_version);
        inst.setName(name());
        // The dialog only shows suggested icons; unless the user picked one, it hands us "default" (grass).
        inst.setIconKey(m_instIcon.isEmpty() || m_instIcon == "default" ? QStringLiteral("bedrock") : m_instIcon);
    }
    emitSucceeded();
}

}  // namespace Bedrock
