// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QDateTime>
#include <QFile>
#include <QFutureWatcher>
#include <QImage>
#include <QPointer>
#include <QProcess>
#include <QString>
#include <QTemporaryDir>
#include <QUrl>
#include <functional>
#include <memory>
#include <optional>

#include "tasks/Task.h"

class QNetworkReply;

namespace LCE {

/** A saved world: a folder in Windows64/GameHDD with one .ms file. */
struct World {
    QString folder;  // full path
    QString file;    // the .ms file
    QString name;
    QImage icon;
    QDateTime lastPlayed;
    qint64 size = 0;
    bool readable = false;  // the fields below are only known then
    std::optional<qint64> seed;
    std::optional<int> gameType;
    int chunks = 0;  // along each side, 0 if unknown
};

/** The worlds in a GameHDD folder, last played first. Reads every save, so don't call it on the GUI thread. */
QList<World> readWorlds(const QString& worldsDir);

/** Whether this build of the game shows the name in worldname.txt; others show the name of the .ms file. */
bool usesWorldNameFile(const QString& exePath);

/** Changes the name shown in the game. Empty on success, otherwise what went wrong. */
QString renameWorld(const QString& worldDir, const QString& name, bool nameFile);

/** The full path of a folder that does not exist yet, named like the game does (the date and time). */
QString newWorldDir(const QString& worldsDir);

/** Workshop worlds in this GameHDD folder that are still there. */
QStringList installedWorkshopWorlds(const QString& worldsDir);

/** Where worlds are put and how this game names them. */
struct WorldTarget {
    QString worldsDir;
    bool nameFile = true;
};

/** Whether this copy of MultiLCE came with the program that converts Java and console worlds. */
QString worldConverterPath();

/** Runs a task with a progress window. Shows the reason and returns false if it fails. */
bool runWorldTask(QWidget* parent, const QString& title, Task& task);

}  // namespace LCE

/** Adds something to a game: from a file on this PC, or from links to the parts of an archive that are downloaded first. */
class LCEAddTask : public Task {
    Q_OBJECT
   public:
    ~LCEAddTask() override;

    bool canAbort() const override { return !m_watcher.isRunning(); }
    int added() const { return m_result.added; }

   public slots:
    bool abort() override;

   protected:
    struct Result {
        QString error;
        QString javaWorld;
        int added = 0;
    };
    /** A temporary folder is made next to what is added, on the same drive, so that it can be moved instead of copied. */
    LCEAddTask(QString parentDir, QString file, QList<QUrl> parts, QString name);
    void executeTask() override;
    /** The function that installs file. It runs on another thread, so it can't use this task. */
    virtual std::function<Result()> work(const QString& file, const QString& temp) = 0;

    QString m_name;
    Result m_result;

   private:
    void downloadNext();
    void install();

    QString m_parentDir;
    QString m_file;
    QList<QUrl> m_parts;
    qsizetype m_part = 0;
    std::unique_ptr<QTemporaryDir> m_temp;
    QFile m_download;
    QPointer<QNetworkReply> m_reply;
    QFutureWatcher<Result> m_watcher;
};

/** Adds worlds to a game: from a zip or a .ms file on this PC, or from a link to a zip. */
class LCEWorldAddTask : public LCEAddTask {
    Q_OBJECT
   public:
    /** name is used for worlds that don't have one of their own. */
    LCEWorldAddTask(LCE::WorldTarget target, QString file, QString name = {});
    LCEWorldAddTask(LCE::WorldTarget target, QList<QUrl> parts, QString workshopId, QString name);

    /** If the zip has a Java world instead: the folder it was unpacked in, which exists as long as this task. */
    QString javaWorld() const { return m_result.javaWorld; }

   protected:
    std::function<Result()> work(const QString& file, const QString& temp) override;

   private:
    static Result add(const LCE::WorldTarget& target, const QString& file, const QString& temp, const QString& name, const QString& workshopId);

    LCE::WorldTarget m_target;
    QString m_workshopId;
};

/** Converts a world from another edition with multilce_worldconverter and adds it to a game. */
class LCEWorldConvertTask : public Task {
    Q_OBJECT
   public:
    enum class Type { Java, Xbox360, Ps3 };
    /** chunks is the size of the new world, see worldconverter/main.cpp. */
    LCEWorldConvertTask(LCE::WorldTarget target, Type type, QString source, int chunks);
    ~LCEWorldConvertTask() override;

    bool canAbort() const override { return true; }
    int damagedChunks() const { return m_damaged; }
    /** Stacks of items in chests that LCE has nothing for. */
    int removedItems() const { return m_removedItems; }
    /** Stacks of items in chests above or below the LCE world. */
    int outsideItems() const { return m_outsideItems; }
    /** Chests that Java only fills when a player opens them, so they are empty now. */
    int unopenedChests() const { return m_unopenedChests; }
    /** The console world was too new to keep everything in it. */
    bool blocksOnly() const { return m_blocksOnly; }

   public slots:
    bool abort() override;

   protected:
    void executeTask() override;

   private:
    void readOutput();
    void finished(int exitCode, QProcess::ExitStatus status);

    LCE::WorldTarget m_target;
    Type m_type;
    QString m_source;
    int m_chunks;
    std::unique_ptr<QTemporaryDir> m_temp;
    QProcess m_process;
    QString m_error;
    int m_damaged = 0;
    int m_removedItems = 0;
    int m_outsideItems = 0;
    int m_unopenedChests = 0;
    bool m_blocksOnly = false;
    bool m_aborted = false;
};
