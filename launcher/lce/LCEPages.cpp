// SPDX-License-Identifier: GPL-3.0-only
#include "LCEPages.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QFormLayout>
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
#include "minecraft/auth/AccountList.h"
#include "ui/dialogs/NewInstanceDialog.h"
#include "ui/pages/instance/LogPage.h"
#include "ui/pages/instance/NotesPage.h"
#include "ui/pages/instance/OtherLogsPage.h"
#include "ui/pages/instance/ScreenshotsPage.h"

static void fillBranches(QComboBox* box, const LCE::BranchInfo& info, const QString& current)
{
    box->clear();
    for (const auto& b : info.branches) {
        const auto label = (b == "Stable" && !info.stableTag.isEmpty()) ? QString("Stable (%1)").arg(info.stableTag) : b;
        box->addItem(label, b);
    }
    if (box->findData(current) < 0)
        box->addItem(current, current);
    box->setCurrentIndex(box->findData(current));
}

// ---------------------------------------------------------------------------
// New instance page
// ---------------------------------------------------------------------------
LCENewInstancePage::LCENewInstancePage(NewInstanceDialog* dialog, QWidget* parent) : QWidget(parent), m_dialog(dialog)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);

    m_tree = new QTreeWidget(this);
    m_tree->setHeaderLabels({ tr("Edition"), tr("Description") });
    m_tree->setRootIsDecorated(false);
    m_tree->setIconSize(QSize(32, 32));
    for (const auto& e : LCE::editions()) {
        auto* item = new QTreeWidgetItem({ e.name, e.description });
        item->setIcon(0, APPLICATION->icons()->getIcon(e.iconKey));
        item->setData(0, Qt::UserRole, e.id);
        m_tree->addTopLevelItem(item);
    }
    m_tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_tree->header()->setStretchLastSection(true);
    layout->addWidget(m_tree, 1);

    auto* form = new QFormLayout();
    m_url = new QLineEdit(this);
    m_url->setPlaceholderText("https://github.com/<owner>/<repo>/releases/download/<tag>/<file>.zip");
    form->addRow(tr("Download URL:"), m_url);
    auto* branchRow = new QHBoxLayout();
    m_branch = new QComboBox(this);
    m_refresh = new QPushButton(tr("Refresh"), this);
    branchRow->addWidget(m_branch, 1);
    branchRow->addWidget(m_refresh);
    form->addRow(tr("Branch:"), branchRow);
    layout->addLayout(form);

    connect(m_tree, &QTreeWidget::currentItemChanged, this, &LCENewInstancePage::editionChanged);
    connect(m_url, &QLineEdit::editingFinished, this, [this] {
        refreshBranches(false);
        suggest();
    });
    connect(m_branch, &QComboBox::currentIndexChanged, this, &LCENewInstancePage::suggest);
    connect(m_refresh, &QPushButton::clicked, this, [this] { refreshBranches(true); });
}

QIcon LCENewInstancePage::icon() const
{
    return APPLICATION->icons()->getIcon("lce_neolegacy");
}

void LCENewInstancePage::openedImpl()
{
    if (!m_tree->currentItem())
        m_tree->setCurrentItem(m_tree->topLevelItem(0));
    else
        suggest();
}

QString LCENewInstancePage::selectedEditionId() const
{
    auto* item = m_tree->currentItem();
    return item ? item->data(0, Qt::UserRole).toString() : QString();
}

QString LCENewInstancePage::templateUrl() const
{
    return m_url->text().trimmed();
}

void LCENewInstancePage::editionChanged()
{
    const auto* e = LCE::edition(selectedEditionId());
    if (!e)
        return;
    const bool custom = e->id == LCE::CustomEditionId;
    m_url->setReadOnly(!custom);
    m_url->setText(custom ? QString() : e->url);
    refreshBranches(false);
    suggest();
}

void LCENewInstancePage::refreshBranches(bool force)
{
    const auto url = templateUrl();
    m_branch->blockSignals(true);
    m_branch->clear();
    m_branch->addItem("Stable", "Stable");
    m_branch->blockSignals(false);
    if (!LCE::isReleaseUrl(url))
        return;
    m_refresh->setEnabled(false);
    LCE::fetchBranches(
        url, this,
        [this, url](std::optional<LCE::BranchInfo> info) {
            m_refresh->setEnabled(true);
            if (!info || url != templateUrl())
                return;
            const auto current = m_branch->currentData().toString();
            m_branch->blockSignals(true);
            fillBranches(m_branch, *info, current.isEmpty() ? "Stable" : current);
            m_branch->blockSignals(false);
            suggest();
        },
        force);
}

void LCENewInstancePage::suggest()
{
    if (!isOpened)
        return;
    const auto* e = LCE::edition(selectedEditionId());
    if (!e || (e->id == LCE::CustomEditionId && templateUrl().isEmpty())) {
        m_dialog->setSuggestedPack();
        return;
    }
    const auto branch = m_branch->currentData().toString().isEmpty() ? "Stable" : m_branch->currentData().toString();
    const auto name = e->id == LCE::CustomEditionId ? tr("LCE") : e->name;
    m_dialog->setSuggestedPack(branch == "Stable" ? name : QString("%1 (%2)").arg(name, branch),
                               new LCECreationTask(e->id, branch, e->id == LCE::CustomEditionId ? templateUrl() : QString()));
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
    m_branch = new QComboBox(this);
    auto* refreshBranches = new QPushButton(tr("Refresh"), this);
    auto* branchRow = new QHBoxLayout();
    branchRow->addWidget(m_branch, 1);
    branchRow->addWidget(refreshBranches);
    m_resolved = new QLabel(this);
    m_resolved->setWordWrap(true);
    m_resolved->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_state = new QLabel(this);
    m_stamp = new QLabel(this);
    form->addRow(tr("Edition:"), m_edition);
    form->addRow(tr("Download URL:"), m_url);
    form->addRow(tr("Branch:"), branchRow);
    form->addRow(tr("Resolved URL:"), m_resolved);
    form->addRow(tr("Status:"), m_state);
    form->addRow(tr("Build date:"), m_stamp);
    layout->addLayout(form);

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
    layout->addStretch(1);

    connect(refreshBranches, &QPushButton::clicked, this, [this] { loadBranches(true); });
    connect(m_branch, &QComboBox::activated, this, [this] {
        if (m_inst)
            m_inst->setBranch(m_branch->currentData().toString());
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

void LCEVersionPage::loadBranches(bool force)
{
    if (!m_inst)
        return;
    const auto current = m_inst->branch();
    m_branch->clear();
    m_branch->addItem(current, current);
    const auto tmpl = m_inst->templateUrl();
    if (!LCE::isReleaseUrl(tmpl))
        return;
    LCE::fetchBranches(
        tmpl, this,
        [this](std::optional<LCE::BranchInfo> info) {
            if (info && m_inst)
                fillBranches(m_branch, *info, m_inst->branch());
            refresh();
        },
        force);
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
