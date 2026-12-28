// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QFutureWatcher>
#include <QList>
#include <QMainWindow>
#include <QPointer>

#include "lce/LCETextures.h"
#include "ui/pages/BasePage.h"

class InfoFrame;
class LCEInstance;
class QAction;
class QLabel;
class QLineEdit;
class QTreeWidget;
class QTreeWidgetItem;
class WideBar;

/** Texture packs page of an LCE instance. Works like Prism's page for Java texture packs. */
class LCETexturePacksPage : public QMainWindow, public BasePage {
    Q_OBJECT
   public:
    explicit LCETexturePacksPage(LCEInstance* inst, QWidget* parent = nullptr);
    ~LCETexturePacksPage() override;

    QString displayName() const override { return tr("Texture Packs"); }
    QIcon icon() const override { return QIcon::fromTheme("resourcepacks"); }
    QString id() const override { return "texturepacks"; }
    void openedImpl() override;

   protected:
    QMenu* createPopupMenu() override;
    bool eventFilter(QObject* obj, QEvent* ev) override;

   private:
    void load();
    void fill();
    void filter();
    void updateState();
    bool locked() const;
    /** The selected packs, or the one of the item. */
    QList<LCE::TexturePack> selected() const;
    const LCE::TexturePack* pack(const QTreeWidgetItem* item) const;

    void download();
    void add();
    void addFiles(const QStringList& files);
    void setEnabledFor(const QList<LCE::TexturePack>& packs, bool enabled);
    void removeSelected();

    QPointer<LCEInstance> m_inst;
    QString m_gameDir;
    QList<LCE::TexturePack> m_packs;
    QFutureWatcher<QList<LCE::TexturePack>> m_watcher;
    bool m_loading = false;
    bool m_reload = false;

    QTreeWidget* m_view;
    QLineEdit* m_search;
    InfoFrame* m_frame;
    QLabel* m_hint;
    WideBar* m_bar;
    QAction *m_download, *m_add, *m_remove, *m_enable, *m_disable, *m_refresh, *m_folder;
};
