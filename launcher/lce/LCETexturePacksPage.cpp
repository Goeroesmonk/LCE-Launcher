// SPDX-License-Identifier: GPL-3.0-only
#include "LCETexturePacksPage.h"

#include <QAction>
#include <QDir>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QtConcurrentRun>
#include <algorithm>

#include "DesktopServices.h"
#include "FileSystem.h"
#include "StringUtils.h"
#include "lce/LCEInstance.h"
#include "lce/LCEWorkshopDialog.h"
#include "ui/dialogs/CustomMessageBox.h"
#include "ui/widgets/InfoFrame.h"
#include "ui/widgets/WideBar.h"

LCETexturePacksPage::LCETexturePacksPage(LCEInstance* inst, QWidget* parent) : QMainWindow(parent), m_inst(inst)
{
    auto* central = new QWidget(this);
    auto* layout = new QVBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);
    m_view = new QTreeWidget(central);
    m_view->setHeaderLabels({ tr("Name"), tr("Type"), tr("Size") });
    m_view->setRootIsDecorated(false);
    m_view->setAlternatingRowColors(true);
    m_view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_view->setIconSize(QSize(32, 32));
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    m_view->header()->setStretchLastSection(false);
    m_view->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int column = 1; column < 3; column++)
        m_view->header()->setSectionResizeMode(column, QHeaderView::ResizeToContents);
    m_view->installEventFilter(this);
    m_view->viewport()->setAcceptDrops(true);
    m_view->viewport()->installEventFilter(this);
    layout->addWidget(m_view, 1);
    m_frame = new InfoFrame(central);
    m_frame->hide();
    layout->addWidget(m_frame);
    m_hint = new QLabel(central);
    m_hint->setWordWrap(true);
    m_hint->setContentsMargins(6, 0, 6, 6);
    layout->addWidget(m_hint);
    m_search = new QLineEdit(central);
    m_search->setPlaceholderText(tr("Search"));
    m_search->setClearButtonEnabled(true);
    layout->addWidget(m_search);
    setCentralWidget(central);

    m_bar = new WideBar(tr("Actions"), this);
    m_bar->setAllowedAreas(Qt::LeftToolBarArea | Qt::RightToolBarArea);
    m_bar->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_bar->setFloatable(false);
    m_download = new QAction(tr("Download Packs"), this);
    m_download->setToolTip(tr("Get texture packs from the LCE Workshop."));
    m_add = new QAction(tr("Add File"), this);
    m_add->setToolTip(tr("Add a texture pack from a zip file. Resource packs of the Java Edition are converted."));
    m_remove = new QAction(tr("Remove"), this);
    m_enable = new QAction(tr("Enable"), this);
    m_disable = new QAction(tr("Disable"), this);
    m_disable->setToolTip(tr("Keep the pack, but hide it from the game."));
    m_refresh = new QAction(tr("Refresh"), this);
    m_folder = new QAction(tr("View Folder"), this);
    for (auto* action : { m_download, m_add })
        m_bar->addAction(action);
    m_bar->addSeparator();
    for (auto* action : { m_remove, m_enable, m_disable })
        m_bar->addAction(action);
    m_bar->addSeparator();
    for (auto* action : { m_refresh, m_folder })
        m_bar->addAction(action);
    addToolBar(Qt::RightToolBarArea, m_bar);

    connect(m_download, &QAction::triggered, this, &LCETexturePacksPage::download);
    connect(m_add, &QAction::triggered, this, &LCETexturePacksPage::add);
    connect(m_remove, &QAction::triggered, this, &LCETexturePacksPage::removeSelected);
    connect(m_enable, &QAction::triggered, this, [this] { setEnabledFor(selected(), true); });
    connect(m_disable, &QAction::triggered, this, [this] { setEnabledFor(selected(), false); });
    connect(m_refresh, &QAction::triggered, this, &LCETexturePacksPage::load);
    connect(m_folder, &QAction::triggered, this, [this] {
        const auto folder = LCE::texturePacksFolder(m_gameDir);
        FS::ensureFolderPathExists(folder);
        DesktopServices::openPath(folder, true);
    });
    connect(m_search, &QLineEdit::textChanged, this, &LCETexturePacksPage::filter);
    connect(m_view, &QTreeWidget::itemSelectionChanged, this, &LCETexturePacksPage::updateState);
    connect(m_view, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item, int column) {
        const auto* changed = pack(item);
        if (column != 0 || !changed || changed->gameTextures)
            return;
        // Later, because it fills the list again while the item is still in use.
        QMetaObject::invokeMethod(
            this, [this, copy = *changed, on = item->checkState(0) == Qt::Checked] { setEnabledFor({ copy }, on); }, Qt::QueuedConnection);
    });
    connect(m_view, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        std::unique_ptr<QMenu> menu(m_bar->createContextMenu(this, tr("Context menu")));
        menu->exec(m_view->viewport()->mapToGlobal(pos));
    });
    connect(&m_watcher, &QFutureWatcherBase::finished, this, [this] {
        m_loading = false;
        m_packs = m_watcher.result();
        fill();
        if (m_reload)
            load();
    });
    connect(m_inst, &BaseInstance::runningStatusChanged, this, &LCETexturePacksPage::load);
    m_gameDir = m_inst->gameRoot();
    updateState();
}

LCETexturePacksPage::~LCETexturePacksPage()
{
    m_watcher.disconnect(this);
    m_watcher.waitForFinished();
}

QMenu* LCETexturePacksPage::createPopupMenu()
{
    auto* menu = QMainWindow::createPopupMenu();
    menu->removeAction(m_bar->toggleViewAction());
    return menu;
}

bool LCETexturePacksPage::eventFilter(QObject* obj, QEvent* ev)
{
    if (obj == m_view && ev->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(ev)->key() == Qt::Key_Delete && m_remove->isEnabled()) {
        removeSelected();
        return true;
    }
    if (obj == m_view->viewport() && (ev->type() == QEvent::DragEnter || ev->type() == QEvent::DragMove || ev->type() == QEvent::Drop)) {
        auto* drop = static_cast<QDropEvent*>(ev);
        if (!m_add->isEnabled() || !drop->mimeData()->hasUrls())
            return true;
        drop->acceptProposedAction();
        if (ev->type() == QEvent::Drop) {
            QStringList files;
            for (const auto& url : drop->mimeData()->urls()) {
                if (url.isLocalFile())
                    files << url.toLocalFile();
            }
            QMetaObject::invokeMethod(this, [this, files] { addFiles(files); }, Qt::QueuedConnection);
        }
        return true;
    }
    return QMainWindow::eventFilter(obj, ev);
}

void LCETexturePacksPage::openedImpl()
{
    load();
}

bool LCETexturePacksPage::locked() const
{
    return !m_inst || m_inst->isRunning();
}

void LCETexturePacksPage::load()
{
    if (!m_inst)
        return;
    if (m_loading) {
        m_reload = true;  // something may have changed after the packs were read
        return;
    }
    m_reload = false;
    m_loading = true;
    m_gameDir = m_inst->gameRoot();
    m_watcher.setFuture(QtConcurrent::run(&LCE::readTexturePacks, m_gameDir));
    updateState();
}

void LCETexturePacksPage::fill()
{
    QStringList selectedFolders;
    for (const auto& p : selected())
        selectedFolders << QFileInfo(p.folder).fileName();
    {
        const QSignalBlocker blocker(m_view);
        m_view->clear();
        for (int i = 0; i < m_packs.size(); i++) {
            const auto& p = m_packs[i];
            auto* item = new QTreeWidgetItem(m_view);
            item->setData(0, Qt::UserRole, i);
            item->setText(0, p.name);
            item->setIcon(0, p.icon.isNull() ? QIcon::fromTheme("resourcepacks")
                                             : QIcon(QPixmap::fromImage(p.icon.scaled(64, 64, Qt::KeepAspectRatio, Qt::FastTransformation))));
            item->setText(1, p.gameTextures ? tr("Game textures") : p.mashUp ? tr("Mash-up pack") : tr("Texture pack"));
            item->setText(2, StringUtils::humanReadableFileSize(p.size));
            item->setToolTip(0, QDir::toNativeSeparators(p.gameTextures ? m_gameDir : p.folder));
            if (!p.gameTextures) {
                item->setCheckState(0, p.enabled ? Qt::Checked : Qt::Unchecked);
                if (!p.enabled) {
                    for (int column = 0; column < 3; column++)
                        item->setForeground(column, palette().brush(QPalette::Disabled, QPalette::Text));
                }
            }
            item->setSelected(selectedFolders.contains(QFileInfo(p.folder).fileName()));
        }
    }
    filter();
    updateState();
}

void LCETexturePacksPage::filter()
{
    const auto text = m_search->text().trimmed();
    for (int i = 0; i < m_view->topLevelItemCount(); i++) {
        auto* item = m_view->topLevelItem(i);
        const bool match = item->text(0).contains(text, Qt::CaseInsensitive);
        item->setHidden(!match);
        if (!match)
            item->setSelected(false);
    }
}

const LCE::TexturePack* LCETexturePacksPage::pack(const QTreeWidgetItem* item) const
{
    const int index = item->data(0, Qt::UserRole).toInt();
    return index >= 0 && index < m_packs.size() ? &m_packs[index] : nullptr;
}

QList<LCE::TexturePack> LCETexturePacksPage::selected() const
{
    QList<LCE::TexturePack> out;
    for (auto* item : m_view->selectedItems()) {
        if (const auto* p = pack(item))
            out << *p;
    }
    return out;
}

void LCETexturePacksPage::updateState()
{
    const bool canEdit = !locked();
    const auto packs = selected();
    const auto any = [&](bool enabled) {
        return std::any_of(packs.begin(), packs.end(), [&](const LCE::TexturePack& p) { return !p.gameTextures && p.enabled == enabled; });
    };
    m_download->setEnabled(canEdit);
    m_add->setEnabled(canEdit);
    m_remove->setEnabled(canEdit && !packs.isEmpty());
    m_enable->setEnabled(canEdit && any(false));
    m_disable->setEnabled(canEdit && any(true));

    if (packs.size() == 1) {
        m_frame->setName(packs.first().name);
        m_frame->setDescription(packs.first().description);
        m_frame->setImage(QPixmap::fromImage(packs.first().icon));
    } else {
        m_frame->setName();
        m_frame->setDescription();
        m_frame->setImage();
    }

    QStringList hints;
    if (!canEdit)
        hints << tr("Close the game to change its texture packs.");
    if (m_loading && m_packs.isEmpty())
        hints << tr("Reading texture packs...");
    else if (m_packs.isEmpty())
        hints << tr("There are no texture packs yet. Use Download Packs to get some.");
    QMap<quint32, QStringList> byId;
    for (const auto& p : m_packs) {
        if (p.enabled && p.packId)
            byId[*p.packId] << p.name;
    }
    for (const auto& names : byId) {
        if (names.size() > 1)
            hints << tr("These packs use the same number, so the game may show only one of them. Disable the others: %1").arg(names.join(", "));
    }
    m_hint->setText(hints.join('\n'));
    m_hint->setVisible(!hints.isEmpty());
}

void LCETexturePacksPage::download()
{
    if (locked())
        return;
    LCEWorkshopContent content;
    content.title = tr("Download Texture Packs");
    content.category = "Texture";
    content.destinations = QStringList{ "{DLCDir}", "Common/res/TitleUpdate/res", "" };
    content.icon = "resourcepacks";
    content.installed = LCE::installedWorkshopTextures(m_gameDir);
    content.task = [gameDir = m_gameDir](const QList<QUrl>& parts, const QString& id, const QString& name) {
        return std::make_unique<LCETexturePackAddTask>(gameDir, parts, id, name);
    };
    LCEWorkshopDialog dialog(std::move(content), m_inst->editionId(), this);
    dialog.exec();
    load();
}

void LCETexturePacksPage::add()
{
    addFiles(QFileDialog::getOpenFileNames(this, tr("Add texture packs"), {}, tr("LCE and Java texture packs (*.zip *.rar *.7z)")));
}

void LCETexturePacksPage::addFiles(const QStringList& files)
{
    for (const auto& file : files) {
        if (locked())
            break;
        LCETexturePackAddTask task(m_gameDir, file);
        LCE::runWorldTask(this, tr("Add texture packs"), task);
    }
    load();
}

void LCETexturePacksPage::setEnabledFor(const QList<LCE::TexturePack>& packs, bool enabled)
{
    QStringList errors;
    for (const auto& p : packs) {
        const auto error = locked() ? tr("Close the game to change its texture packs.") : LCE::setTexturePackEnabled(m_gameDir, p, enabled);
        if (!error.isEmpty() && !errors.contains(error))
            errors << error;
    }
    if (!errors.isEmpty())
        QMessageBox::warning(this, tr("Texture Packs"), errors.join('\n'));
    load();
}

void LCETexturePacksPage::removeSelected()
{
    const auto packs = selected();
    if (packs.isEmpty())
        return;
    const auto text = packs.size() == 1 ? tr("Remove \"%1\"?").arg(packs.first().name) : tr("Remove the %1 selected packs?").arg(packs.size());
    const bool onlyGameTextures = std::all_of(packs.begin(), packs.end(), [](const LCE::TexturePack& p) { return p.gameTextures; });
    if (CustomMessageBox::selectable(this, tr("Confirm Removal"),
                                     text + "\n\n" +
                                         (onlyGameTextures ? tr("The textures of the game are put back.") : tr("It is moved to the Recycle Bin if there is one.")),
                                     QMessageBox::Warning, QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
            ->exec() != QMessageBox::Yes)
        return;
    if (locked())  // the game may have been started behind the question
        return;
    QStringList errors;
    for (const auto& p : packs) {
        if (const auto error = LCE::removeTexturePack(p); !error.isEmpty())
            errors << error;
    }
    if (!errors.isEmpty())
        QMessageBox::warning(this, tr("Remove Texture Packs"), errors.join('\n'));
    load();
}
