// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QPointer>
#include <QWidget>

#include "ui/pages/BasePage.h"
#include "ui/pages/BasePageProvider.h"

class NewInstanceDialog;
class LCEInstance;
class QTreeWidget;
class QLineEdit;
class QComboBox;
class QPushButton;
class QLabel;
class QCheckBox;

/** One page of the New Instance dialog's sidebar per LCE edition: pick a branch (or a URL for "Custom URL"). */
class LCENewInstancePage : public QWidget, public BasePage {
    Q_OBJECT
   public:
    LCENewInstancePage(NewInstanceDialog* dialog, const QString& editionId, QWidget* parent = nullptr);
    QString displayName() const override;
    QIcon icon() const override;
    QString id() const override { return "lce_" + m_editionId; }
    void openedImpl() override;

   private:
    QString templateUrl() const;
    void refreshBranches(bool force);
    void suggest();

    NewInstanceDialog* m_dialog;
    QString m_editionId;
    QLineEdit* m_url;
    QComboBox* m_branch;
    QPushButton* m_refresh;
    bool m_branchesLoaded = false;
};

/** Version page of an LCE instance: edition, branch, install/update. */
class LCEVersionPage : public QWidget, public BasePage {
    Q_OBJECT
   public:
    explicit LCEVersionPage(LCEInstance* inst, QWidget* parent = nullptr);
    QString displayName() const override { return tr("Version"); }
    QIcon icon() const override;
    QString id() const override { return "version"; }
    void openedImpl() override;

   private:
    void refresh();
    void loadBranches(bool force);

    QPointer<LCEInstance> m_inst;
    QLabel* m_edition;
    QLineEdit* m_url;
    QComboBox* m_branch;
    QLabel* m_resolved;
    QLabel* m_state;
    QLabel* m_stamp;
    QPushButton* m_install;
    QCheckBox* m_autoUpdate;
};

/** Settings page of an LCE instance: account, arguments, wrapper, game folder. */
class LCESettingsPage : public QWidget, public BasePage {
    Q_OBJECT
   public:
    explicit LCESettingsPage(LCEInstance* inst, QWidget* parent = nullptr);
    QString displayName() const override { return tr("Settings"); }
    QIcon icon() const override;
    QString id() const override { return "settings"; }
    bool apply() override;
    void openedImpl() override;

   private:
    void load();

    QPointer<LCEInstance> m_inst;
    QComboBox* m_account;
    QLineEdit* m_args;
    QLineEdit* m_wrapper;
    QLineEdit* m_gameDir;
    QCheckBox* m_servers;
    QCheckBox* m_autoUpdate;
};

class LCEPageProvider : public QObject, public BasePageProvider {
    Q_OBJECT
   public:
    explicit LCEPageProvider(LCEInstance* inst) : m_inst(inst) {}
    QList<BasePage*> getPages() override;
    QString dialogTitle() override;

   private:
    LCEInstance* m_inst;
};
