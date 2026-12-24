// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QHash>
#include <QMainWindow>
#include <QPointer>
#include <QTimer>

#include "lce/LCE.h"
#include "ui/pages/BasePage.h"

class LCEInstance;
class QAction;
class QLabel;
class QLineEdit;
class QSpinBox;
class QTreeWidget;
class WideBar;

/** Servers page of an LCE instance: edits the in-game server list (servers.db). Works like Prism's page for Java servers. */
class LCEServersPage : public QMainWindow, public BasePage {
    Q_OBJECT
   public:
    explicit LCEServersPage(LCEInstance* inst, QWidget* parent = nullptr);
    ~LCEServersPage() override;

    QString displayName() const override { return tr("Servers"); }
    QIcon icon() const override { return QIcon::fromTheme("server"); }
    QString id() const override { return "servers"; }
    bool apply() override;
    void openedImpl() override;
    void closedImpl() override;

   protected:
    QMenu* createPopupMenu() override;

   private:
    void load();
    void save();
    void changed();
    /** Instances that use the same servers.db (Todd Client shares one), this one included. */
    QList<LCEInstance*> sharingInstances() const;
    void runningChanged();

    /** Fills the list from m_servers and selects a row (-1 for none). */
    void fill(int select);
    void updateRow(int row);
    void updateState();
    QList<int> selectedRows() const;
    /** The row in the name/address fields, or -1. */
    int editedRow() const;

    void addressEdited(const QString& text);
    void add();
    void removeSelected();
    void move(int offset);
    void join();
    /** Tries to connect to the servers that have no status yet. */
    void checkServers();

    QPointer<LCEInstance> m_inst;
    QString m_dir;  // the folder m_servers was loaded from
    QList<LCE::Server> m_servers;
    QHash<QString, QString> m_status;  // by address
    LCE::GameFeatures m_features;
    bool m_loaded = false;
    bool m_locked = false;
    bool m_dirty = false;
    bool m_saveFailed = false;
    QTimer m_saveTimer;

    QTreeWidget* m_view;
    QLineEdit* m_name;
    QLineEdit* m_address;
    QSpinBox* m_port;
    QLabel* m_hint;
    WideBar* m_bar;
    QAction *m_add, *m_remove, *m_up, *m_down, *m_join, *m_refresh;
};
