// SPDX-License-Identifier: GPL-3.0-only
// [bedrock-fork] UI: version picker, Add Instance page, instance version page, creation task.
#pragma once

#include <QWidget>

#include "InstanceTask.h"
#include "ui/pages/BasePage.h"

#include "BedrockVersion.h"

class BedrockInstance;
class NewInstanceDialog;
class QCheckBox;
class QLabel;
class QLineEdit;
class QTreeWidget;

namespace Bedrock {

/// Filterable list of Bedrock versions (shared by both pages).
class VersionPicker : public QWidget {
    Q_OBJECT
   public:
    explicit VersionPicker(QWidget* parent = nullptr);
    /// Selected version, or nullptr.
    const Version* selected() const;
    void select(const QString& id);

   signals:
    void selectionChanged();

   private:
    void rebuild();
    QLineEdit* m_filter;
    QCheckBox* m_release;
    QCheckBox* m_preview;
    QTreeWidget* m_tree;
    QLabel* m_status;
    QString m_wanted;
};

/// "Bedrock" in the Add Instance dialog.
class NewInstancePage : public QWidget, public BasePage {
    Q_OBJECT
   public:
    explicit NewInstancePage(NewInstanceDialog* dialog, QWidget* parent = nullptr);
    QString displayName() const override { return tr("Bedrock"); }
    QIcon icon() const override { return QIcon::fromTheme("bedrock"); }
    QString id() const override { return "bedrock"; }
    void openedImpl() override { suggestCurrent(); }

   private:
    void suggestCurrent();
    NewInstanceDialog* m_dialog;
    VersionPicker* m_picker;
};

/// "Version" page in a Bedrock instance's Edit window.
class InstanceVersionPage : public QWidget, public BasePage {
    Q_OBJECT
   public:
    explicit InstanceVersionPage(BedrockInstance* inst, QWidget* parent = nullptr);
    QString displayName() const override { return tr("Version"); }
    QIcon icon() const override { return QIcon::fromTheme("minecraft"); }
    QString id() const override { return "version"; }
    void openedImpl() override;

   private:
    void updateLabel();
    void removeUnused();
    BedrockInstance* m_inst;
    VersionPicker* m_picker;
    QLabel* m_current;
};

/// Writes a new Bedrock instance.cfg; the game itself is downloaded on first launch.
class CreationTask : public InstanceTask {
    Q_OBJECT
   public:
    explicit CreationTask(const Version& v) : m_version(v) {}
    void executeTask() override;

   private:
    Version m_version;
};

}  // namespace Bedrock
