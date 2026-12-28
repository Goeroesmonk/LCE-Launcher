// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QFutureWatcher>
#include <QList>
#include <QMainWindow>
#include <QPointer>
#include <QStringList>

#include "lce/LCEWorlds.h"
#include "ui/pages/BasePage.h"

class LCEInstance;
class QAction;
class QLabel;
class QTreeWidget;
class WideBar;

/** Worlds page of an LCE instance: the worlds in Windows64/GameHDD. Works like Prism's page for Java worlds. */
class LCEWorldsPage : public QMainWindow, public BasePage {
    Q_OBJECT
   public:
    explicit LCEWorldsPage(LCEInstance* inst, QWidget* parent = nullptr);
    ~LCEWorldsPage() override;

    QString displayName() const override { return tr("Worlds"); }
    QIcon icon() const override { return QIcon::fromTheme("worlds"); }
    QString id() const override { return "worlds"; }
    void openedImpl() override;

   protected:
    QMenu* createPopupMenu() override;
    bool eventFilter(QObject* obj, QEvent* ev) override;

   private:
    void load();
    void fill();
    void updateState();
    /** Whether a game that uses this folder is running (Todd Client shares one between its instances). */
    bool locked() const;
    QList<int> selectedRows() const;
    /** The only selected row, or -1. */
    int currentRow() const;
    LCE::WorldTarget target() const;

    void add();
    void addFiles(const QStringList& files);
    void download();
    void importWorld(LCEWorldConvertTask::Type type);
    /** Asks for the size and converts a Java world. */
    void importJava(const QString& folder);
    void convert(LCEWorldConvertTask::Type type, const QString& source, int chunks);
    void rename();
    void copy();
    void removeSelected();
    void copySeed();

    QPointer<LCEInstance> m_inst;
    QString m_dir;
    QList<LCE::World> m_worlds;
    QFutureWatcher<QList<LCE::World>> m_watcher;
    bool m_loading = false;
    bool m_reload = false;

    QTreeWidget* m_view;
    QLabel* m_hint;
    WideBar* m_bar;
    QAction *m_add, *m_download, *m_java, *m_xbox, *m_ps3, *m_rename, *m_copy, *m_remove, *m_seed, *m_refresh, *m_folder;
};
