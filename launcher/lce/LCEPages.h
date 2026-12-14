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
class VersionSelectWidget;
class LCEReleaseList;
#include "BaseVersion.h"

/**
 * Prism-style release picker: the branches of a game in a version list, and the builds of the selected
 * branch below it (where Prism has the mod loader versions). Its value is a branch ("Stable", "Beta",
 * "nightly", ...) to follow the newest build, or a release tag to stay on that build.
 */
class LCEReleasePicker : public QWidget {
    Q_OBJECT
   public:
    explicit LCEReleasePicker(QWidget* parent = nullptr);
    void setUrl(const QString& url, const QString& value);
    void load(bool force);
    QString value() const { return m_value; }
    /** How a value is shown ("Stable" is "Beta" for games with only beta releases). */
    QString label(const QString& value) const;

   signals:
    void valueChanged(const QString& value);

   private:
    void branchSelected(BaseVersion::Ptr version);
    void buildSelected(BaseVersion::Ptr version);

    LCEReleaseList* m_branchList;
    LCEReleaseList* m_buildList;
    VersionSelectWidget* m_branchView;
    VersionSelectWidget* m_buildView;
    QString m_url;
    QString m_value = "Stable";
};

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
    void suggest();

    NewInstanceDialog* m_dialog;
    QString m_editionId;
    QLineEdit* m_url;
    LCEReleasePicker* m_picker;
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
    LCEReleasePicker* m_picker;
    QLabel* m_resolved;
    QLabel* m_state;
    QLabel* m_stamp;
    QPushButton* m_install;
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
