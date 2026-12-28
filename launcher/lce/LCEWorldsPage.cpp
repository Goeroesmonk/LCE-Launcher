// SPDX-License-Identifier: GPL-3.0-only
#include "LCEWorldsPage.h"

#include <QAction>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QtConcurrentRun>
#include <algorithm>

#include "Application.h"
#include "DesktopServices.h"
#include "FileSystem.h"
#include "InstanceList.h"
#include "StringUtils.h"
#include "lce/LCEInstance.h"
#include "lce/LCEWorkshopDialog.h"
#include "settings/SettingsObject.h"
#include "ui/dialogs/CustomMessageBox.h"
#include "ui/widgets/WideBar.h"

using ConvertType = LCEWorldConvertTask::Type;

LCEWorldsPage::LCEWorldsPage(LCEInstance* inst, QWidget* parent) : QMainWindow(parent), m_inst(inst)
{
    auto* central = new QWidget(this);
    auto* layout = new QVBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);
    m_view = new QTreeWidget(central);
    m_view->setHeaderLabels({ tr("Name"), tr("Game Mode"), tr("Last Played"), tr("Size") });
    m_view->setRootIsDecorated(false);
    m_view->setAlternatingRowColors(true);
    m_view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_view->setIconSize(QSize(64, 64));
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    m_view->header()->setStretchLastSection(false);
    m_view->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int column = 1; column < 4; column++)
        m_view->header()->setSectionResizeMode(column, QHeaderView::ResizeToContents);
    m_view->installEventFilter(this);
    layout->addWidget(m_view, 1);
    m_hint = new QLabel(central);
    m_hint->setWordWrap(true);
    m_hint->setContentsMargins(6, 0, 6, 6);
    layout->addWidget(m_hint);
    setCentralWidget(central);

    m_bar = new WideBar(tr("Actions"), this);
    m_bar->setAllowedAreas(Qt::LeftToolBarArea | Qt::RightToolBarArea);
    m_bar->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_bar->setFloatable(false);
    m_download = new QAction(tr("Download Worlds"), this);
    m_download->setToolTip(tr("Get worlds made by other players from the LCE Workshop."));
    m_add = new QAction(tr("Add File"), this);
    m_add->setToolTip(tr("Add a world from a zip or .ms file."));
    m_java = new QAction(tr("Import Java World"), this);
    m_xbox = new QAction(tr("Import Xbox 360 World"), this);
    m_ps3 = new QAction(tr("Import PS3 World"), this);
    m_rename = new QAction(tr("Rename"), this);
    m_copy = new QAction(tr("Copy"), this);
    m_remove = new QAction(tr("Delete"), this);
    m_seed = new QAction(tr("Copy Seed"), this);
    m_refresh = new QAction(tr("Refresh"), this);
    m_folder = new QAction(tr("View Folder"), this);
    for (auto* action : { m_download, m_add })
        m_bar->addAction(action);
    if (!LCE::worldConverterPath().isEmpty()) {
        m_bar->addSeparator();
        for (auto* action : { m_java, m_xbox, m_ps3 })
            m_bar->addAction(action);
    }
    m_bar->addSeparator();
    for (auto* action : { m_rename, m_copy, m_remove, m_seed })
        m_bar->addAction(action);
    m_bar->addSeparator();
    for (auto* action : { m_refresh, m_folder })
        m_bar->addAction(action);
    addToolBar(Qt::RightToolBarArea, m_bar);

    connect(m_download, &QAction::triggered, this, &LCEWorldsPage::download);
    connect(m_add, &QAction::triggered, this, &LCEWorldsPage::add);
    connect(m_java, &QAction::triggered, this, [this] { importWorld(ConvertType::Java); });
    connect(m_xbox, &QAction::triggered, this, [this] { importWorld(ConvertType::Xbox360); });
    connect(m_ps3, &QAction::triggered, this, [this] { importWorld(ConvertType::Ps3); });
    connect(m_rename, &QAction::triggered, this, &LCEWorldsPage::rename);
    connect(m_copy, &QAction::triggered, this, &LCEWorldsPage::copy);
    connect(m_remove, &QAction::triggered, this, &LCEWorldsPage::removeSelected);
    connect(m_seed, &QAction::triggered, this, &LCEWorldsPage::copySeed);
    connect(m_refresh, &QAction::triggered, this, &LCEWorldsPage::load);
    connect(m_folder, &QAction::triggered, this, [this] {
        FS::ensureFolderPathExists(m_dir);
        DesktopServices::openPath(m_dir, true);
    });
    connect(m_view, &QTreeWidget::itemSelectionChanged, this, &LCEWorldsPage::updateState);
    connect(m_view, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        std::unique_ptr<QMenu> menu(m_bar->createContextMenu(this, tr("Context menu")));
        menu->exec(m_view->viewport()->mapToGlobal(pos));
    });
    connect(&m_watcher, &QFutureWatcherBase::finished, this, [this] {
        m_loading = false;
        m_worlds = m_watcher.result();
        fill();
        if (m_reload)
            load();
    });

    auto* instances = APPLICATION->instances();
    for (int i = 0; i < instances->count(); i++) {
        if (auto* other = dynamic_cast<LCEInstance*>(instances->at(i)))
            connect(other, &BaseInstance::runningStatusChanged, this, &LCEWorldsPage::load);
    }
    m_dir = m_inst->worldsFolder();
    updateState();
}

LCEWorldsPage::~LCEWorldsPage()
{
    m_watcher.disconnect(this);
    m_watcher.waitForFinished();
}

QMenu* LCEWorldsPage::createPopupMenu()
{
    auto* menu = QMainWindow::createPopupMenu();
    menu->removeAction(m_bar->toggleViewAction());
    return menu;
}

bool LCEWorldsPage::eventFilter(QObject* obj, QEvent* ev)
{
    if (obj == m_view && ev->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(ev)->key() == Qt::Key_Delete && m_remove->isEnabled()) {
        removeSelected();
        return true;
    }
    return QMainWindow::eventFilter(obj, ev);
}

void LCEWorldsPage::openedImpl()
{
    load();
}

bool LCEWorldsPage::locked() const
{
    auto* instances = APPLICATION->instances();
    for (int i = 0; i < instances->count(); i++) {
        auto* other = dynamic_cast<LCEInstance*>(instances->at(i));
        if (other && other->isRunning() && QDir(other->worldsFolder()) == QDir(m_dir))
            return true;
    }
    return false;
}

LCE::WorldTarget LCEWorldsPage::target() const
{
    return { m_dir, !m_inst || LCE::usesWorldNameFile(m_inst->exePath()) };
}

void LCEWorldsPage::load()
{
    if (!m_inst)
        return;
    if (m_loading) {
        m_reload = true;  // something may have changed after the worlds were read
        return;
    }
    m_reload = false;
    m_loading = true;
    m_dir = m_inst->worldsFolder();
    m_watcher.setFuture(QtConcurrent::run(&LCE::readWorlds, m_dir));
    updateState();
}

void LCEWorldsPage::fill()
{
    QStringList selected;
    for (auto* item : m_view->selectedItems())
        selected << item->data(0, Qt::UserRole).toString();
    {
        const QSignalBlocker blocker(m_view);
        m_view->clear();
        for (const auto& world : m_worlds) {
            auto* item = new QTreeWidgetItem(m_view);
            item->setData(0, Qt::UserRole, world.folder);
            item->setText(0, world.name);
            item->setIcon(0, world.icon.isNull() ? QIcon::fromTheme("unknown_server") : QIcon(QPixmap::fromImage(world.icon)));
            static const QStringList modes{ tr("Survival"), tr("Creative"), tr("Adventure") };
            item->setText(1, world.gameType ? modes.value(*world.gameType, tr("Unknown")) : tr("Unknown"));
            item->setText(2, QLocale().toString(world.lastPlayed, QLocale::ShortFormat));
            item->setText(3, StringUtils::humanReadableFileSize(world.size));
            QStringList tip{ QDir::toNativeSeparators(world.folder) };
            if (world.chunks > 0)
                tip << tr("World size: %1 × %1 blocks").arg(world.chunks * 16);
            if (!world.readable)
                tip << tr("This save could not be read. It may be damaged.");
            item->setToolTip(0, tip.join('\n'));
            item->setSelected(selected.contains(world.folder));
        }
    }
    updateState();
}

QList<int> LCEWorldsPage::selectedRows() const
{
    QList<int> rows;
    for (auto* item : m_view->selectedItems())
        rows << m_view->indexOfTopLevelItem(item);
    std::sort(rows.begin(), rows.end());
    return rows;
}

int LCEWorldsPage::currentRow() const
{
    const auto rows = selectedRows();
    return rows.size() == 1 && rows.first() < m_worlds.size() ? rows.first() : -1;
}

void LCEWorldsPage::updateState()
{
    const bool canEdit = m_inst && !locked();
    const int row = currentRow();
    for (auto* action : { m_download, m_add, m_java, m_xbox, m_ps3 })
        action->setEnabled(canEdit);
    m_rename->setEnabled(canEdit && row >= 0);
    m_copy->setEnabled(canEdit && row >= 0);
    m_remove->setEnabled(canEdit && !m_view->selectedItems().isEmpty());
    m_seed->setEnabled(row >= 0 && m_worlds[row].seed);

    QStringList hints;
    if (!canEdit)
        hints << tr("Close the game to change its worlds.");
    if (m_loading && m_worlds.isEmpty())
        hints << tr("Reading worlds...");
    else if (m_worlds.isEmpty())
        hints << tr("There are no worlds yet. Make one in the game, or use Download Worlds or an import.");
    if (m_inst && !m_dir.startsWith(QDir::cleanPath(m_inst->gameRoot()), Qt::CaseInsensitive))
        hints << tr("All your Todd Client instances share these worlds.");
    m_hint->setText(hints.join('\n'));
    m_hint->setVisible(!hints.isEmpty());
}

void LCEWorldsPage::add()
{
    addFiles(QFileDialog::getOpenFileNames(this, tr("Add worlds"), {}, tr("Worlds (*.zip *.ms)")));
}

void LCEWorldsPage::addFiles(const QStringList& files)
{
    for (const auto& file : files) {
        LCEWorldAddTask task(target(), file, QFileInfo(file).completeBaseName());
        if (LCE::runWorldTask(this, tr("Add worlds"), task) && !task.javaWorld().isEmpty()) {
            if (LCE::worldConverterPath().isEmpty())
                QMessageBox::warning(this, tr("Add worlds"), tr("%1 has a world from the Java Edition.").arg(QFileInfo(file).fileName()));
            else
                importJava(task.javaWorld());
        }
    }
    load();
}

void LCEWorldsPage::download()
{
    if (!m_inst)
        return;
    LCEWorkshopContent content;
    content.title = tr("Download Worlds");
    content.category = "World";
    content.destinations = QStringList{ "{GameHDD}" };
    content.icon = "worlds";
    content.installed = LCE::installedWorkshopWorlds(m_dir);
    content.task = [target = target()](const QList<QUrl>& parts, const QString& id, const QString& name) {
        return std::make_unique<LCEWorldAddTask>(target, parts, id, name);
    };
    LCEWorkshopDialog dialog(std::move(content), m_inst->editionId(), this);
    dialog.exec();
    load();
}

void LCEWorldsPage::importWorld(ConvertType type)
{
    auto* settings = APPLICATION->settings();
    const auto key = type == ConvertType::Java ? "LCEImportDirJava" : type == ConvertType::Xbox360 ? "LCEImportDirXbox360" : "LCEImportDirPS3";
    settings->getOrRegisterSetting(key, QString());
    const auto start = settings->get(key).toString();

    QString source;
    if (type == ConvertType::Xbox360)
        source = QFileDialog::getOpenFileName(this, tr("Choose an Xbox 360 world"), start, tr("Xbox 360 saves (*.bin);;All files (*)"));
    else if (type == ConvertType::Ps3)
        source = QFileDialog::getExistingDirectory(this, tr("Choose the folder of a PS3 world (with GAMEDATA in it)"), start);
    else
        source = QFileDialog::getExistingDirectory(this, tr("Choose the folder of a Java world (with level.dat in it)"), start);
    if (source.isEmpty())
        return;
    settings->set(key, QFileInfo(source).path());

    const QString needed = type == ConvertType::Java ? "level.dat" : type == ConvertType::Ps3 ? "GAMEDATA" : QString();
    if (!needed.isEmpty() && !QFileInfo::exists(QDir(source).filePath(needed))) {
        QMessageBox::warning(this, tr("Import World"),
                             tr("There is no world in this folder: it has no file called %1.\n%2").arg(needed, QDir::toNativeSeparators(source)));
        return;
    }
    if (type == ConvertType::Java)
        importJava(source);
    else
        convert(type, source, 54);  // the size of every world on these consoles
    load();
}

void LCEWorldsPage::importJava(const QString& folder)
{
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Import Java World"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* text = new QLabel(tr("Blocks, signs and what is in chests are copied. Mobs and what you carry are not.\n\n"
                               "LCE worlds have an edge, so only the area around the spawn point fits, up to a height of 128 blocks. "
                               "Blocks that don't exist in LCE are replaced by similar ones, and items that don't exist in LCE are removed. "
                               "Chests that nobody has opened yet are empty, because Java only fills them when they are opened. "
                               "Your Java world is not changed."),
                            &dialog);
    text->setWordWrap(true);
    layout->addWidget(text);
    auto* size = new QComboBox(&dialog);
    size->addItem(tr("Classic (864 × 864 blocks), works in every game"), 54);
    size->addItem(tr("Small (1024 × 1024 blocks)"), 64);
    size->addItem(tr("Medium (3072 × 3072 blocks)"), 192);
    size->addItem(tr("Large (5120 × 5120 blocks)"), 320);
    auto* form = new QFormLayout();
    form->addRow(tr("World size:"), size);
    layout->addLayout(form);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Import"));
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.setMinimumWidth(480);
    if (dialog.exec() == QDialog::Accepted)
        convert(ConvertType::Java, folder, size->currentData().toInt());
}

void LCEWorldsPage::convert(ConvertType type, const QString& source, int chunks)
{
    LCEWorldConvertTask task(target(), type, source, chunks);
    if (!LCE::runWorldTask(this, tr("Import World"), task))
        return;
    QStringList notes;
    if (task.blocksOnly())
        notes << tr("This world was last played in a newer version than the one LCE for Windows is based on. Its blocks, signs and chests were copied, "
                    "but not mobs and what players carried.");
    if (task.removedItems() > 0)
        notes << tr("%n stack(s) of items in chests were removed, because LCE doesn't have them.", nullptr, task.removedItems());
    if (task.outsideItems() > 0)
        notes << tr("%n stack(s) of items were in chests below height 0 or above height 127, which LCE worlds don't have.", nullptr,
                    task.outsideItems());
    if (task.unopenedChests() > 0)
        notes << tr("%n chest(s) were never opened in Java, so they are empty.", nullptr, task.unopenedChests());
    if (task.damagedChunks() > 0)
        notes << tr("%n chunk(s) of the world are damaged and are empty now.", nullptr, task.damagedChunks());
    if (!notes.isEmpty())
        QMessageBox::information(this, tr("World imported"), notes.join("\n\n"));
}

void LCEWorldsPage::rename()
{
    const int row = currentRow();
    if (row < 0)
        return;
    const auto world = m_worlds[row];
    bool ok = false;
    const auto name = QInputDialog::getText(this, tr("World name"), tr("Enter a new world name."), QLineEdit::Normal, world.name, &ok);
    if (!ok || name == world.name || locked())
        return;
    const auto error = LCE::renameWorld(world.folder, name, target().nameFile);
    if (!error.isEmpty())
        QMessageBox::warning(this, tr("Rename World"), error);
    load();
}

void LCEWorldsPage::copy()
{
    const int row = currentRow();
    if (row < 0)
        return;
    const auto world = m_worlds[row];
    bool ok = false;
    const auto name =
        QInputDialog::getText(this, tr("World name"), tr("Enter a new name for the copy."), QLineEdit::Normal, tr("%1 (copy)").arg(world.name), &ok);
    if (!ok || name.simplified().isEmpty() || locked())
        return;
    const auto dir = LCE::newWorldDir(m_dir);
    auto error = FS::copy(world.folder, dir)() ? QString() : tr("The world could not be copied.");
    if (error.isEmpty())
        error = LCE::renameWorld(dir, name, target().nameFile);
    if (!error.isEmpty())
        QMessageBox::warning(this, tr("Copy World"), error);
    load();
}

void LCEWorldsPage::removeSelected()
{
    QStringList folders;
    for (const int row : selectedRows())
        folders << m_worlds[row].folder;
    if (folders.isEmpty())
        return;
    const auto text = folders.size() == 1 ? tr("Delete the world \"%1\"?").arg(m_worlds[selectedRows().first()].name)
                                          : tr("Delete the %1 selected worlds?").arg(folders.size());
    if (CustomMessageBox::selectable(this, tr("Confirm Deletion"), text + "\n\n" + tr("It is moved to the Recycle Bin if there is one."),
                                     QMessageBox::Warning, QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
            ->exec() != QMessageBox::Yes)
        return;
    if (locked())  // the game may have been started behind the question
        return;
    QStringList failed;
    for (const auto& folder : folders) {
        if (!FS::trash(folder) && !FS::deletePath(folder))
            failed << QDir::toNativeSeparators(folder);
    }
    if (!failed.isEmpty())
        QMessageBox::warning(this, tr("Delete World"), tr("Could not delete:\n%1").arg(failed.join('\n')));
    load();
}

void LCEWorldsPage::copySeed()
{
    const int row = currentRow();
    if (row >= 0 && m_worlds[row].seed)
        APPLICATION->clipboard()->setText(QString::number(*m_worlds[row].seed));
}
