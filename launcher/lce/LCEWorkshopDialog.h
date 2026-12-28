// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QDialog>
#include <QHash>
#include <QStringList>
#include <QUrl>
#include <functional>
#include <memory>

#include "lce/LCEWorlds.h"

class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QTextBrowser;

/** What a page wants from the Workshop. */
struct LCEWorkshopContent {
    QString title;
    QString category;
    QStringList destinations;  // the places in the game that the page can fill; packages with others are not shown
    QString icon;
    QStringList installed;
    /** Makes the task that downloads the parts of an archive and installs it. */
    std::function<std::unique_ptr<LCEAddTask>(const QList<QUrl>& parts, const QString& id, const QString& name)> task;
};

/** Downloads worlds or texture packs from the LCE Workshop (https://github.com/LCE-Hub/LCE-Workshop), the one LCE Emerald Launcher uses. */
class LCEWorkshopDialog : public QDialog {
    Q_OBJECT
   public:
    LCEWorkshopDialog(LCEWorkshopContent content, QString editionId, QWidget* parent = nullptr);

   private:
    struct Package {
        QString id, name, author, description, version;
        QStringList editions;  // that it works with, empty for all
        QUrl picture;
        QList<QList<QUrl>> archives;  // each in one or more parts
    };
    void loadList();
    void parseList(const QByteArray& json);
    void fill();
    void filter();
    void loadPictures();
    void showSelected();
    void download();
    bool fits(const Package& package) const;
    const Package* selected() const;

    LCEWorkshopContent m_content;
    QString m_editionId;
    QList<Package> m_packages;
    QHash<QString, QPixmap> m_pictures;  // by package

    QLineEdit* m_search;
    QListWidget* m_list;
    QTextBrowser* m_details;
    QLabel* m_picture;
    QLabel* m_status;
    QPushButton* m_retry;
    QPushButton* m_download;
};
