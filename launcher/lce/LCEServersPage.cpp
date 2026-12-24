// SPDX-License-Identifier: GPL-3.0-only
#include "LCEServersPage.h"

#include <QAction>
#include <QDir>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QRegularExpression>
#include <QSpinBox>
#include <QTcpSocket>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <algorithm>

#include "Application.h"
#include "InstanceList.h"
#include "lce/LCEInstance.h"
#include "minecraft/launch/MinecraftTarget.h"
#include "settings/SettingsObject.h"
#include "ui/dialogs/CustomMessageBox.h"
#include "ui/widgets/WideBar.h"

static QString fullAddress(const LCE::Server& server)
{
    return server.ip.isEmpty() ? QString() : QString("%1:%2").arg(server.ip).arg(server.port);
}

static bool sameServer(const LCE::Server& a, const LCE::Server& b)
{
    return a.port == b.port && a.ip.compare(b.ip, Qt::CaseInsensitive) == 0;
}

LCEServersPage::LCEServersPage(LCEInstance* inst, QWidget* parent) : QMainWindow(parent), m_inst(inst)
{
    auto* central = new QWidget(this);
    auto* layout = new QVBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);

    m_view = new QTreeWidget(central);
    m_view->setHeaderLabels({ tr("Name"), tr("Address"), tr("Status") });
    m_view->setRootIsDecorated(false);
    m_view->setAlternatingRowColors(true);
    m_view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_view->setIconSize(QSize(32, 32));
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    m_view->header()->setStretchLastSection(false);
    m_view->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_view->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_view->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    layout->addWidget(m_view, 1);

    m_name = new QLineEdit(central);
    m_name->setMaxLength(64);
    m_address = new QLineEdit(central);
    m_address->setMaxLength(255);
    m_address->setPlaceholderText(tr("e.g. lce.example.net"));
    m_port = new QSpinBox(central);
    m_port->setRange(1, 65535);
    m_port->setValue(LCE::DefaultPort);
    auto* form = new QFormLayout();
    form->setContentsMargins(6, 0, 6, 0);
    form->addRow(tr("&Name"), m_name);
    form->addRow(tr("Address"), m_address);
    form->addRow(tr("Port"), m_port);
    layout->addLayout(form);

    m_hint = new QLabel(central);
    m_hint->setWordWrap(true);
    m_hint->setContentsMargins(6, 0, 6, 6);
    layout->addWidget(m_hint);
    setCentralWidget(central);

    m_bar = new WideBar(tr("Actions"), this);
    m_bar->setAllowedAreas(Qt::LeftToolBarArea | Qt::RightToolBarArea);
    m_bar->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_bar->setFloatable(false);
    m_add = new QAction(tr("Add"), this);
    m_remove = new QAction(tr("Remove"), this);
    m_up = new QAction(tr("Move Up"), this);
    m_down = new QAction(tr("Move Down"), this);
    m_join = new QAction(tr("Join"), this);
    m_refresh = new QAction(tr("Refresh"), this);
    for (auto* action : { m_add, m_remove, m_up, m_down, m_join })
        m_bar->addAction(action);
    m_bar->addSeparator();
    m_bar->addAction(m_refresh);
    addToolBar(Qt::RightToolBarArea, m_bar);

    connect(m_add, &QAction::triggered, this, &LCEServersPage::add);
    connect(m_remove, &QAction::triggered, this, &LCEServersPage::removeSelected);
    connect(m_up, &QAction::triggered, this, [this] { move(-1); });
    connect(m_down, &QAction::triggered, this, [this] { move(1); });
    connect(m_join, &QAction::triggered, this, &LCEServersPage::join);
    connect(m_refresh, &QAction::triggered, this, [this] {
        m_status.clear();
        checkServers();
    });
    connect(m_view, &QTreeWidget::itemSelectionChanged, this, &LCEServersPage::updateState);
    connect(m_view, &QTreeWidget::itemActivated, this, [this] {
        if (m_join->isEnabled())
            join();
    });
    connect(m_view, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        std::unique_ptr<QMenu> menu(m_bar->createContextMenu(this, tr("Context menu")));
        menu->exec(m_view->viewport()->mapToGlobal(pos));
    });
    connect(m_name, &QLineEdit::textEdited, this, [this](const QString& text) {
        const int row = editedRow();
        if (row < 0)
            return;
        m_servers[row].name = text;
        updateRow(row);
        changed();
    });
    connect(m_address, &QLineEdit::textEdited, this, &LCEServersPage::addressEdited);
    connect(m_address, &QLineEdit::editingFinished, this, [this] {
        const int row = editedRow();
        if (row >= 0)
            m_address->setText(m_servers[row].ip);  // the port of "address:port" is in its own field by now
    });
    connect(m_port, &QSpinBox::valueChanged, this, [this](int port) {
        const int row = editedRow();
        if (row < 0 || m_servers[row].port == port)
            return;
        m_servers[row].port = static_cast<quint16>(port);
        updateRow(row);
        updateState();
        changed();
    });

    m_saveTimer.setSingleShot(true);
    m_saveTimer.setInterval(1000);
    connect(&m_saveTimer, &QTimer::timeout, this, [this] {
        save();
        checkServers();
    });

    // The game reads the list when it starts and may write it, so it is only edited while no game uses it.
    auto* instances = APPLICATION->instances();
    for (int i = 0; i < instances->count(); i++) {
        if (auto* other = dynamic_cast<LCEInstance*>(instances->at(i)))
            connect(other, &BaseInstance::runningStatusChanged, this, &LCEServersPage::runningChanged);
    }
    load();
}

LCEServersPage::~LCEServersPage()
{
    save();
}

QMenu* LCEServersPage::createPopupMenu()
{
    auto* menu = QMainWindow::createPopupMenu();
    menu->removeAction(m_bar->toggleViewAction());
    return menu;
}

bool LCEServersPage::apply()
{
    save();
    return true;
}

void LCEServersPage::openedImpl()
{
    save();
    if (!m_dirty)
        load();
    m_status.clear();
    checkServers();
}

void LCEServersPage::closedImpl()
{
    save();
}

QList<LCEInstance*> LCEServersPage::sharingInstances() const
{
    QList<LCEInstance*> out;
    auto* instances = APPLICATION->instances();
    for (int i = 0; i < instances->count(); i++) {
        auto* other = dynamic_cast<LCEInstance*>(instances->at(i));
        if (other && (other == m_inst || QDir(other->serversFolder()) == QDir(m_dir)))
            out << other;
    }
    return out;
}

void LCEServersPage::runningChanged()
{
    save();
    // The game may have changed the list.
    if (!m_dirty)
        load();
}

void LCEServersPage::load()
{
    if (!m_inst)
        return;
    m_saveTimer.stop();
    m_dirty = false;
    m_saveFailed = false;
    m_dir = m_inst->serversFolder();
    m_features = LCE::gameFeatures(m_inst->exePath());
    const auto sharing = sharingInstances();
    m_locked = std::any_of(sharing.begin(), sharing.end(), [](LCEInstance* i) { return i->isRunning(); });

    const auto servers = LCE::readServersDb(m_dir);
    m_loaded = servers.has_value();
    const int row = editedRow();
    const auto previous = row >= 0 ? m_servers[row] : LCE::Server{};
    m_servers = servers.value_or(QList<LCE::Server>{});

    // Show the list as it will be in the game: launching makes these same changes.
    auto* settings = m_inst->settings();
    if (m_loaded && settings->get("LCEAddDefaultServers").toBool()) {
        if (!settings->get("LCERetiredServersRemoved").toBool())
            LCE::removeServers(m_servers, LCE::retiredServers());
        for (const auto& server : LCE::defaultServers()) {
            if (std::none_of(m_servers.begin(), m_servers.end(), [&](const LCE::Server& s) { return sameServer(s, server); }))
                m_servers << server;
        }
    }

    int select = -1;
    for (int i = 0; row >= 0 && i < m_servers.size() && select < 0; i++) {
        if (sameServer(m_servers[i], previous))
            select = i;
    }
    fill(select);
}

void LCEServersPage::changed()
{
    m_dirty = true;
    m_saveTimer.start();
}

void LCEServersPage::save()
{
    m_saveTimer.stop();
    if (!m_dirty || !m_loaded || !m_inst)
        return;
    QList<LCE::Server> out;
    for (auto server : m_servers) {
        // The game stops reading at an entry without an address, which would hide the servers below it.
        if (server.ip.isEmpty())
            continue;
        server.name = server.name.trimmed();
        if (server.name.isEmpty())
            server.name = server.ip;
        out << server;
    }
    m_saveFailed = !LCE::saveServersDb(m_dir, out);
    if (!m_saveFailed) {
        m_dirty = false;
        const auto defaults = LCE::defaultServers();
        const bool defaultRemoved = std::any_of(defaults.begin(), defaults.end(), [&out](const LCE::Server& d) {
            return std::none_of(out.begin(), out.end(), [&d](const LCE::Server& s) { return sameServer(s, d); });
        });
        for (auto* inst : sharingInstances()) {
            // The player's list is final: launching must not bring back or take out anything.
            inst->settings()->set("LCERetiredServersRemoved", true);
            if (defaultRemoved)
                inst->settings()->set("LCEAddDefaultServers", false);
        }
    }
    updateState();
}

void LCEServersPage::fill(int select)
{
    {
        const QSignalBlocker blocker(m_view);
        m_view->clear();
        for (int i = 0; i < m_servers.size(); i++) {
            auto* item = new QTreeWidgetItem(m_view);
            item->setIcon(0, QIcon::fromTheme("unknown_server"));
            updateRow(i);
        }
        if (select >= 0 && select < m_servers.size())
            m_view->setCurrentItem(m_view->topLevelItem(select));
    }
    updateState();
}

void LCEServersPage::updateRow(int row)
{
    auto* item = m_view->topLevelItem(row);
    if (!item)
        return;
    const auto& server = m_servers[row];
    const auto address = fullAddress(server);
    item->setText(0, server.name);
    item->setText(1, address.isEmpty() ? tr("No address yet") : address);
    item->setText(2, m_status.value(address));
}

QList<int> LCEServersPage::selectedRows() const
{
    QList<int> rows;
    for (auto* item : m_view->selectedItems())
        rows << m_view->indexOfTopLevelItem(item);
    std::sort(rows.begin(), rows.end());
    return rows;
}

int LCEServersPage::editedRow() const
{
    const auto rows = selectedRows();
    return rows.size() == 1 && rows.first() < m_servers.size() ? rows.first() : -1;
}

void LCEServersPage::updateState()
{
    const bool canEdit = m_loaded && !m_locked;
    const int row = editedRow();
    const auto server = row >= 0 ? m_servers[row] : LCE::Server{ {}, {}, LCE::DefaultPort };
    // Leave a field that is being typed in alone.
    if (m_name->text() != server.name)
        m_name->setText(server.name);
    if (!(m_address->hasFocus() && m_address->text().startsWith(server.ip)) || row < 0 || server.ip.isEmpty())
        m_address->setText(server.ip);
    {
        const QSignalBlocker blocker(m_port);
        m_port->setValue(server.port);
    }
    for (QWidget* w : std::initializer_list<QWidget*>{ m_name, m_address, m_port })
        w->setEnabled(canEdit && row >= 0);
    m_add->setEnabled(canEdit);
    m_remove->setEnabled(canEdit && !m_view->selectedItems().isEmpty());
    m_up->setEnabled(canEdit && row > 0);
    m_down->setEnabled(canEdit && row >= 0 && row + 1 < m_servers.size());
    m_join->setEnabled(m_inst && !m_inst->isRunning() && m_inst->isInstalled() && m_features.join && row >= 0 && !server.ip.isEmpty());

    QStringList hints;
    if (!m_loaded)
        hints << tr("The server list could not be read, so it can't be edited here:\n%1").arg(QDir::toNativeSeparators(m_dir + "/servers.db"));
    if (m_saveFailed)
        hints << tr("The server list could not be saved to %1").arg(QDir::toNativeSeparators(m_dir + "/servers.db"));
    if (m_locked)
        hints << tr("Close the game to edit its server list.");
    if (m_inst && m_inst->isInstalled() && !m_features.servers)
        hints << tr("This build of the game does not seem to have a server list, so these servers may not show up in it.");
    if (m_inst && QDir(m_dir) != QDir(m_inst->gameRoot()))
        hints << tr("All your Todd Client instances share this server list.");
    m_hint->setText(hints.join('\n'));
    m_hint->setVisible(!hints.isEmpty());
}

void LCEServersPage::addressEdited(const QString& text)
{
    const int row = editedRow();
    if (row < 0)
        return;
    auto& server = m_servers[row];
    // "address:port", as servers are usually written
    static const QRegularExpression withPort("^([^:\\s]+):(\\d{0,5})$");
    const auto match = withPort.match(text.trimmed());
    server.ip = match.hasMatch() ? match.captured(1) : text.trimmed();
    const int port = match.captured(2).toInt();
    if (port > 0 && port <= 65535) {
        server.port = static_cast<quint16>(port);
        const QSignalBlocker blocker(m_port);
        m_port->setValue(port);
    }
    updateRow(row);
    m_join->setEnabled(m_inst && !m_inst->isRunning() && m_inst->isInstalled() && m_features.join && !server.ip.isEmpty());
    changed();
}

void LCEServersPage::add()
{
    const int row = editedRow() < 0 ? static_cast<int>(m_servers.size()) : editedRow() + 1;
    m_servers.insert(row, { tr("Minecraft Server"), {}, LCE::DefaultPort });
    fill(row);
    changed();
    m_name->setFocus();
    m_name->selectAll();
}

void LCEServersPage::removeSelected()
{
    const auto rows = selectedRows();
    if (rows.isEmpty())
        return;
    const auto text = rows.size() == 1 ? tr("Remove \"%1\" from the server list?").arg(m_servers[rows.first()].name)
                                       : tr("Remove the %1 selected servers from the server list?").arg(rows.size());
    if (CustomMessageBox::selectable(this, tr("Confirm Removal"), text, QMessageBox::Warning, QMessageBox::Yes | QMessageBox::No,
                                     QMessageBox::No)
            ->exec() != QMessageBox::Yes)
        return;
    // The list may have been reloaded behind the question, for example because the game was started.
    if (m_locked || rows != selectedRows())
        return;
    for (auto it = rows.rbegin(); it != rows.rend(); ++it)
        m_servers.removeAt(*it);
    fill(std::min(rows.first(), static_cast<int>(m_servers.size()) - 1));
    changed();
}

void LCEServersPage::move(int offset)
{
    const int row = editedRow(), target = row + offset;
    if (row < 0 || target < 0 || target >= m_servers.size())
        return;
    m_servers.swapItemsAt(row, target);
    fill(target);
    changed();
}

void LCEServersPage::join()
{
    const int row = editedRow();
    if (row < 0 || !m_inst)
        return;
    const auto server = m_servers[row];
    save();
    MinecraftTarget target;
    target.address = server.ip;
    target.port = server.port;
    APPLICATION->launch(m_inst, LaunchMode::Normal, std::make_shared<MinecraftTarget>(target));
}

void LCEServersPage::checkServers()
{
    // LCE servers have no status request like Java servers, so only see whether something accepts connections.
    for (const auto& server : m_servers) {
        const auto address = fullAddress(server);
        if (address.isEmpty() || m_status.contains(address))
            continue;
        m_status[address] = tr("Checking...");
        auto* socket = new QTcpSocket(this);
        auto finish = [this, socket, address](const QString& status) {
            socket->disconnect(this);
            socket->abort();
            socket->deleteLater();
            m_status[address] = status;
            for (int i = 0; i < m_servers.size(); i++)
                updateRow(i);
        };
        connect(socket, &QTcpSocket::connected, this, [finish] { finish(tr("Online")); });
        connect(socket, &QTcpSocket::errorOccurred, this, [finish] { finish(tr("No answer")); });
        auto* timeout = new QTimer(socket);
        timeout->setSingleShot(true);
        connect(timeout, &QTimer::timeout, this, [finish] { finish(tr("No answer")); });
        timeout->start(5000);
        socket->connectToHost(server.ip, server.port);
    }
    for (int i = 0; i < m_servers.size(); i++)
        updateRow(i);
}
