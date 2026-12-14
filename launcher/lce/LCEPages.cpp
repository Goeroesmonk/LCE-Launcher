// SPDX-License-Identifier: GPL-3.0-only
#include "LCEPages.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QTimer>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "Application.h"
#include "DesktopServices.h"
#include "FileSystem.h"
#include "icons/IconList.h"
#include "lce/LCE.h"
#include "lce/LCEInstance.h"
#include "lce/LCETasks.h"
#include "lce/LCEVersionLists.h"
#include "ui/widgets/VersionSelectWidget.h"
#include "minecraft/auth/AccountList.h"
#include "ui/dialogs/NewInstanceDialog.h"
#include "ui/pages/instance/LogPage.h"
#include "ui/pages/instance/NotesPage.h"
#include "ui/pages/instance/OtherLogsPage.h"
#include "ui/pages/instance/ScreenshotsPage.h"

// ---------------------------------------------------------------------------
// Release picker: Prism-style version lists (branches on top, builds of the branch below)
// ---------------------------------------------------------------------------
LCEReleasePicker::LCEReleasePicker(QWidget* parent) : QWidget(parent)
{
    m_branchList = new LCEReleaseList(LCEReleaseList::Mode::Branches, this);
    m_buildList = new LCEReleaseList(LCEReleaseList::Mode::Builds, this);

    auto* grid = new QGridLayout(this);
    grid->setContentsMargins(0, 0, 0, 0);

    m_branchView = new VersionSelectWidget(this);
    m_branchView->setEmptyString(tr("This download link has no releases to choose from."));
    m_branchView->setEmptyErrorString(tr("Could not load the releases."));
    grid->addWidget(m_branchView, 0, 0);

    auto* side = new QVBoxLayout();
    auto* refresh = new QPushButton(tr("Refresh"), this);
    side->addWidget(refresh);
    side->addStretch(1);
    grid->addLayout(side, 0, 1);

    auto* buildBox = new QGroupBox(tr("Build"), this);
    auto* buildLayout = new QHBoxLayout(buildBox);
    m_buildView = new VersionSelectWidget(buildBox);
    m_buildView->setEmptyString(tr("Pick a branch to see its builds."));
    buildLayout->addWidget(m_buildView, 1);
    auto* hint = new QLabel(tr("The newest build (Recommended) keeps getting updates. Pick an older build to stay on it."), buildBox);
    hint->setWordWrap(true);
    hint->setAlignment(Qt::AlignTop);
    hint->setMaximumWidth(160);
    buildLayout->addWidget(hint);
    grid->addWidget(buildBox, 1, 0, 1, 2);
    grid->setRowStretch(0, 3);
    grid->setRowStretch(1, 2);

    m_branchView->initialize(m_branchList);
    m_buildView->initialize(m_buildList);

    // after the releases are (re)loaded, select the branch the current value belongs to
    connect(m_branchList, &QAbstractItemModel::modelReset, this, [this] {
        const auto info = LCE::cachedBranches(m_url);
        m_branchView->setCurrentVersion(info ? info->branchOf(m_value) : m_value);
        QTimer::singleShot(0, this, [this] {
            m_branchView->selectCurrent();
            if (!m_branchView->selectedVersion())
                m_branchView->selectRecommended();
        });
    });
    connect(m_branchView, &VersionSelectWidget::selectedVersionChanged, this, &LCEReleasePicker::branchSelected);
    connect(m_buildView, &VersionSelectWidget::selectedVersionChanged, this, &LCEReleasePicker::buildSelected);
    connect(refresh, &QPushButton::clicked, this, [this] { load(true); });
}

void LCEReleasePicker::setUrl(const QString& url, const QString& value)
{
    m_value = value.isEmpty() ? "Stable" : value;
    const bool changed = url != m_url;
    m_url = url;
    m_branchList->setUrl(url);
    m_buildList->setUrl(url);
    if (changed)
        load(false);
}

void LCEReleasePicker::load(bool force)
{
    m_branchView->loadList(force);
}

void LCEReleasePicker::branchSelected(BaseVersion::Ptr version)
{
    if (!version)
        return;
    const auto branch = version->descriptor();
    m_buildList->setBranch(branch);
    m_buildList->setInfo(LCE::cachedBranches(m_url));
    // keep a pinned build when it is in this branch, otherwise follow the newest
    const auto info = LCE::cachedBranches(m_url);
    const bool pinnedHere = info && m_value != branch && info->branchOf(m_value) == branch;
    QTimer::singleShot(0, this, [this, pinnedHere] {
        if (pinnedHere) {
            m_buildView->setCurrentVersion(m_value);
            m_buildView->selectCurrent();
        }
        if (!m_buildView->selectedVersion() || !pinnedHere)
            m_buildView->selectRecommended();
    });
}

void LCEReleasePicker::buildSelected(BaseVersion::Ptr version)
{
    auto build = std::dynamic_pointer_cast<LCEReleaseVersion>(version);
    auto branch = m_branchView->selectedVersion();
    if (!build || !branch)
        return;
    // the newest build follows the branch; an older one is pinned by its tag
    const auto value = build->recommended() ? branch->descriptor() : build->descriptor();
    if (value == m_value)
        return;
    m_value = value;
    emit valueChanged(value);
}

QString LCEReleasePicker::label(const QString& value) const
{
    const auto info = LCE::cachedBranches(m_url);
    return info ? info->branchLabel(value) : value;
}

// ---------------------------------------------------------------------------
// New instance pages: one sidebar entry per edition
// ---------------------------------------------------------------------------
LCENewInstancePage::LCENewInstancePage(NewInstanceDialog* dialog, const QString& editionId, QWidget* parent)
    : QWidget(parent), m_dialog(dialog), m_editionId(editionId)
{
    const auto* e = LCE::edition(editionId);
    const bool custom = !e || e->id == LCE::CustomEditionId;

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);

    auto* description = new QLabel(e ? e->description : QString(), this);
    description->setWordWrap(true);
    layout->addWidget(description);

    auto* form = new QFormLayout();
    m_url = new QLineEdit(this);
    m_url->setPlaceholderText(tr("Link to a zip, e.g. a GitHub, Gitea or GitLab release download"));
    m_url->setReadOnly(!custom);
    m_url->setText(custom ? QString() : e->url);
    form->addRow(tr("Download URL:"), m_url);
    layout->addLayout(form);
    m_picker = new LCEReleasePicker(this);
    layout->addWidget(m_picker, 1);

    connect(m_url, &QLineEdit::editingFinished, this, [this] {
        m_picker->setUrl(templateUrl(), m_picker->value());
        suggest();
    });
    connect(m_picker, &LCEReleasePicker::valueChanged, this, &LCENewInstancePage::suggest);
}

QString LCENewInstancePage::displayName() const
{
    const auto* e = LCE::edition(m_editionId);
    return e ? e->name : m_editionId;
}

QIcon LCENewInstancePage::icon() const
{
    const auto* e = LCE::edition(m_editionId);
    return APPLICATION->icons()->getIcon(e ? e->iconKey : "lce_custom");
}

void LCENewInstancePage::openedImpl()
{
    if (!m_branchesLoaded) {
        m_branchesLoaded = true;
        m_picker->setUrl(templateUrl(), "Stable");
    }
    suggest();
}

QString LCENewInstancePage::templateUrl() const
{
    return m_url->text().trimmed();
}

void LCENewInstancePage::suggest()
{
    if (!isOpened)
        return;
    const auto* e = LCE::edition(m_editionId);
    const bool custom = !e || e->id == LCE::CustomEditionId;
    if (!e || (custom && templateUrl().isEmpty())) {
        m_dialog->setSuggestedPack();
        return;
    }
    const auto branch = m_picker->value();
    const auto name = custom ? tr("LCE") : e->name;
    const auto label = m_picker->label(branch);
    m_dialog->setSuggestedPack(branch == "Stable" ? name : QString("%1 (%2)").arg(name, label),
                               new LCECreationTask(e->id, branch, custom ? templateUrl() : QString()));
    m_dialog->setSuggestedIcon(e->iconKey);
}

// ---------------------------------------------------------------------------
// Version page
// ---------------------------------------------------------------------------
LCEVersionPage::LCEVersionPage(LCEInstance* inst, QWidget* parent) : QWidget(parent), m_inst(inst)
{
    auto* layout = new QVBoxLayout(this);
    auto* form = new QFormLayout();
    m_edition = new QLabel(this);
    m_url = new QLineEdit(this);
    m_picker = new LCEReleasePicker(this);
    m_resolved = new QLabel(this);
    m_resolved->setWordWrap(true);
    m_resolved->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_state = new QLabel(this);
    m_stamp = new QLabel(this);
    form->addRow(tr("Edition:"), m_edition);
    form->addRow(tr("Download URL:"), m_url);
    form->addRow(tr("Resolved URL:"), m_resolved);
    form->addRow(tr("Status:"), m_state);
    form->addRow(tr("Build date:"), m_stamp);
    layout->addLayout(form);
    layout->addWidget(m_picker, 1);

    auto* buttons = new QHBoxLayout();
    m_install = new QPushButton(this);
    auto* fromZip = new QPushButton(tr("Install from Zip..."), this);
    auto* check = new QPushButton(tr("Check for Update"), this);
    auto* folder = new QPushButton(tr("Open Game Folder"), this);
    buttons->addWidget(m_install);
    buttons->addWidget(fromZip);
    buttons->addWidget(check);
    buttons->addWidget(folder);
    buttons->addStretch(1);
    layout->addLayout(buttons);
    auto* hint = new QLabel(tr("Updating keeps your worlds, settings, uid.dat and server list."), this);
    hint->setWordWrap(true);
    layout->addWidget(hint);

    connect(m_picker, &LCEReleasePicker::valueChanged, this, [this](const QString& value) {
        if (m_inst)
            m_inst->setBranch(value);
        refresh();
    });
    connect(m_url, &QLineEdit::editingFinished, this, [this] {
        if (m_inst && !m_url->isReadOnly() && m_url->text().trimmed() != m_inst->templateUrl()) {
            m_inst->setCustomUrl(m_url->text().trimmed());
            loadBranches(false);
        }
    });
    connect(m_install, &QPushButton::clicked, this, [this] {
        LCE::installWithDialog(this, m_inst);
        refresh();
    });
    connect(fromZip, &QPushButton::clicked, this, [this] {
        const auto zip = QFileDialog::getOpenFileName(this, tr("Install from zip"), QString(), tr("Zip archives (*.zip)"));
        if (!zip.isEmpty())
            LCE::installWithDialog(this, m_inst, zip);
        refresh();
    });
    connect(check, &QPushButton::clicked, this, [this] {
        if (!m_inst)
            return;
        auto* task = new LCEUpdateCheckTask({ m_inst.data() });
        connect(task, &Task::finished, this, [this, task] {
            task->deleteLater();
            refresh();
            if (!task->errors().isEmpty())
                m_state->setText(task->errors().join("\n"));
        });
        m_state->setText(tr("Checking..."));
        task->start();
    });
    connect(folder, &QPushButton::clicked, this, [this] {
        if (m_inst) {
            QDir().mkpath(m_inst->gameRoot());
            DesktopServices::openPath(m_inst->gameRoot(), true);
        }
    });
    if (m_inst)
        connect(m_inst, &BaseInstance::propertiesChanged, this, &LCEVersionPage::refresh);
}

QIcon LCEVersionPage::icon() const
{
    return APPLICATION->icons()->getIcon("lce_neolegacy");
}

void LCEVersionPage::openedImpl()
{
    loadBranches(false);
    refresh();
}

void LCEVersionPage::loadBranches(bool)
{
    if (m_inst)
        m_picker->setUrl(m_inst->templateUrl(), m_inst->branch());
}

void LCEVersionPage::refresh()
{
    if (!m_inst)
        return;
    const bool custom = m_inst->editionId() == LCE::CustomEditionId || !LCE::edition(m_inst->editionId());
    m_edition->setText(m_inst->editionName());
    m_url->setReadOnly(!custom);
    if (!m_url->hasFocus())
        m_url->setText(m_inst->templateUrl());
    m_resolved->setText(m_inst->downloadUrl().isEmpty() ? "-" : m_inst->downloadUrl());
    QString state;
    if (m_inst->isRunning())
        state = tr("Running");
    else if (!m_inst->isInstalled())
        state = tr("Not installed");
    else if (m_inst->hasUpdateAvailable())
        state = tr("Installed, update available");
    else
        state = tr("Installed");
    m_state->setText(state);
    m_stamp->setText(m_inst->buildTimestamp().isEmpty() ? "-" : m_inst->buildTimestamp());
    m_install->setText(!m_inst->isInstalled() ? tr("Install") : (m_inst->hasUpdateAvailable() ? tr("Update") : tr("Reinstall")));
    m_install->setEnabled(!m_inst->isRunning());
}

// ---------------------------------------------------------------------------
// Settings page
// ---------------------------------------------------------------------------
LCESettingsPage::LCESettingsPage(LCEInstance* inst, QWidget* parent) : QWidget(parent), m_inst(inst)
{
    auto* layout = new QVBoxLayout(this);
    auto* form = new QFormLayout();
    m_account = new QComboBox(this);
    m_args = new QLineEdit(this);
    m_args->setPlaceholderText(tr("Extra arguments passed to Minecraft.Client.exe"));
    m_wrapper = new QLineEdit(this);
    m_wrapper->setPlaceholderText(tr("e.g. wine (Linux/macOS)"));
    m_gameDir = new QLineEdit(this);
    m_gameDir->setPlaceholderText(inst ? FS::PathCombine(inst->instanceRoot(), "game") : QString());
    auto* browse = new QPushButton(tr("Browse..."), this);
    auto* dirRow = new QHBoxLayout();
    dirRow->addWidget(m_gameDir, 1);
    dirRow->addWidget(browse);
    m_servers = new QCheckBox(tr("Add the Emerald partner servers to the in-game server list"), this);
    form->addRow(tr("Account:"), m_account);
    form->addRow(tr("Launch arguments:"), m_args);
    form->addRow(tr("Wrapper command:"), m_wrapper);
    form->addRow(tr("Game folder:"), dirRow);
    form->addRow(m_servers);
    layout->addLayout(form);
    auto* hint = new QLabel(tr("Use an existing game folder (for example one from Emerald) to share its worlds. "
                               "Leave empty to use the instance's own folder."),
                            this);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    layout->addStretch(1);
    connect(browse, &QPushButton::clicked, this, [this] {
        const auto dir = QFileDialog::getExistingDirectory(this, tr("Select game folder"), m_gameDir->text());
        if (!dir.isEmpty())
            m_gameDir->setText(dir);
    });
    load();
}

QIcon LCESettingsPage::icon() const
{
    return QIcon::fromTheme("instance-settings");
}

void LCESettingsPage::openedImpl()
{
    load();
}

void LCESettingsPage::load()
{
    if (!m_inst)
        return;
    auto* s = m_inst->settings();
    m_account->clear();
    m_account->addItem(tr("Use default account"), QString());
    auto* accounts = APPLICATION->accounts();
    for (int i = 0; i < accounts->count(); i++) {
        auto account = accounts->at(i);
        if (account->isLCE())
            m_account->addItem(QIcon(account->getFace()), account->profileName(), account->profileId());
    }
    const auto idx = m_account->findData(s->get("InstanceAccountId").toString());
    m_account->setCurrentIndex(idx < 0 ? 0 : idx);
    m_args->setText(s->get("LCEExtraArgs").toString());
    m_wrapper->setText(s->get("LCEWrapperCommand").toString());
    m_gameDir->setText(s->get("LCEGameDir").toString());
    m_servers->setChecked(s->get("LCEAddDefaultServers").toBool());
}

bool LCESettingsPage::apply()
{
    if (!m_inst)
        return true;
    auto* s = m_inst->settings();
    const auto account = m_account->currentData().toString();
    if (account.isEmpty())
        s->reset("InstanceAccountId");
    else
        s->set("InstanceAccountId", account);
    s->set("LCEExtraArgs", m_args->text().trimmed());
    s->set("LCEWrapperCommand", m_wrapper->text().trimmed());
    s->set("LCEGameDir", m_gameDir->text().trimmed());
    s->set("LCEAddDefaultServers", m_servers->isChecked());
    emit m_inst->propertiesChanged();
    return true;
}

// ---------------------------------------------------------------------------
// Page provider
// ---------------------------------------------------------------------------
QList<BasePage*> LCEPageProvider::getPages()
{
    QList<BasePage*> values;
    values.append(new LogPage(m_inst));
    values.append(new OtherLogsPage("logs", tr("Other Logs"), "Other-Logs", m_inst));
    values.append(new LCEVersionPage(m_inst));
    values.append(new LCESettingsPage(m_inst));
    values.append(new NotesPage(m_inst));
    values.append(new ScreenshotsPage(FS::PathCombine(m_inst->gameRoot(), "screenshots")));
    return values;
}

QString LCEPageProvider::dialogTitle()
{
    return tr("Edit Instance (%1)").arg(m_inst->name());
}
