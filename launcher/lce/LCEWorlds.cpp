// SPDX-License-Identifier: GPL-3.0-only
#include "LCEWorlds.h"

#include <io/stream_reader.h>
#include <tag_primitive.h>
#include <tag_string.h>

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QNetworkReply>
#include <QSaveFile>
#include <QtConcurrentRun>
#include <QtEndian>
#include <algorithm>
#include <sstream>

#include "Application.h"
#include "FileSystem.h"
#include "MMCZip.h"
#include "lce/LCE.h"
#include "ui/dialogs/ProgressDialog.h"

namespace LCE {
namespace {
constexpr auto NameFile = "worldname.txt";
constexpr auto DefaultSave = "saveData.ms";
constexpr qint64 MaxUnpackedSize = 512 * 1024 * 1024;

QString saveFile(const QString& dir)
{
    const QDir d(dir);
    if (d.exists(DefaultSave))
        return d.filePath(DefaultSave);
    for (const auto& name : d.entryList({ "*.ms" }, QDir::Files, QDir::Name)) {
        if (!name.startsWith("._"))  // macOS puts these in zips
            return d.filePath(name);
    }
    return {};
}

/** The level.dat inside a save. See worldconverter/ConsoleSave.cpp for the format. */
QByteArray levelDat(const QString& file)
{
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    auto data = f.readAll();
    if (data.size() > 8 && data.startsWith(QByteArray(4, '\0'))) {
        const quint32 size = qFromLittleEndian<quint32>(data.constData() + 4);
        if (size > MaxUnpackedSize)
            return {};
        // qUncompress wants the size in front, in the other byte order
        qToBigEndian<quint32>(size, data.data() + 4);
        data = qUncompress(reinterpret_cast<const uchar*>(data.constData()) + 4, data.size() - 4);
    }
    constexpr qint64 entrySize = 144, nameSize = 128;
    if (data.size() < 12)
        return {};
    const qint64 table = qFromLittleEndian<quint32>(data.constData());
    const qint64 count = qFromLittleEndian<quint32>(data.constData() + 4);
    for (qint64 i = 0, at = table; i < count && at + entrySize <= data.size(); i++, at += entrySize) {
        QString name;
        for (qint64 c = 0; c < nameSize; c += 2) {
            const auto unit = qFromLittleEndian<quint16>(data.constData() + at + c);
            if (unit == 0)
                break;
            name += QChar(unit);
        }
        if (name != "level.dat")
            continue;
        const qint64 size = qFromLittleEndian<quint32>(data.constData() + at + nameSize);
        const qint64 start = qFromLittleEndian<quint32>(data.constData() + at + nameSize + 4);
        return start + size <= data.size() ? data.mid(start, size) : QByteArray();
    }
    return {};
}

template <typename Tag>
const Tag* find(const nbt::tag_compound& in, const char* name)
{
    return in.has_key(name) ? dynamic_cast<const Tag*>(&in.at(name).get()) : nullptr;
}

QString readName(const QString& dir)
{
    QFile f(QDir(dir).filePath(NameFile));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(f.read(1024)).simplified();
}

/** Names that games and converters use when the player did not choose one. */
bool isDefaultName(const QString& name)
{
    static const QStringList names{ "world", "New World", "saveData", "Converted World" };
    return name.isEmpty() || names.contains(name, Qt::CaseInsensitive);
}

World readWorld(const QString& dir)
{
    World world;
    world.folder = dir;
    world.file = saveFile(dir);
    if (world.file.isEmpty())
        return world;
    const QFileInfo info(world.file);
    world.size = info.size();
    world.lastPlayed = info.lastModified();
    world.icon.load(QDir(dir).filePath("thumbnails/thumbData.png"));

    QString levelName;
    const auto level = levelDat(world.file);
    if (!level.isEmpty()) {
        std::istringstream stream(std::string(level.constData(), level.size()));
        try {
            const auto root = nbt::io::read_compound(stream);
            if (const auto* data = root.second ? find<nbt::tag_compound>(*root.second, "Data") : nullptr) {
                world.readable = true;
                if (const auto* tag = find<nbt::tag_string>(*data, "LevelName"))
                    levelName = QString::fromStdString(tag->get()).simplified();
                if (const auto* tag = find<nbt::tag_long>(*data, "RandomSeed"))
                    world.seed = tag->get();
                if (const auto* tag = find<nbt::tag_int>(*data, "GameType"))
                    world.gameType = tag->get();
                if (const auto* tag = find<nbt::tag_int>(*data, "XZSize"))
                    world.chunks = tag->get();
            }
        } catch (const std::exception& e) {
            qWarning() << "LCE: could not read level.dat of" << dir << e.what();
        }
    }
    world.name = readName(dir);
    if (world.name.isEmpty() && info.completeBaseName().compare("saveData", Qt::CaseInsensitive) != 0)
        world.name = info.completeBaseName();
    if (world.name.isEmpty())
        world.name = isDefaultName(levelName) ? QFileInfo(dir).fileName() : levelName;
    return world;
}

QString workshopListPath(const QString& worldsDir)
{
    // Not in the folder of the world: some builds take the first file in it for the save.
    return QDir(QFileInfo(worldsDir).path()).filePath("multilce_workshop.json");
}

QJsonObject readWorkshopList(const QString& worldsDir)
{
    QFile f(workshopListPath(worldsDir));
    return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
}

/** Moves a world folder into the game. Returns its new path, or nothing if that failed. */
QString adopt(const QString& from, const WorldTarget& target, const QString& fallbackName)
{
    auto name = readWorld(from).name;
    if (isDefaultName(name) || name == QFileInfo(from).fileName()) {
        if (!fallbackName.isEmpty())
            name = fallbackName;
    }
    const auto dir = newWorldDir(target.worldsDir);
    if (!FS::ensureFolderPathExists(target.worldsDir) || !FS::move(from, dir))
        return {};
    const auto error = renameWorld(dir, name, target.nameFile);
    if (!error.isEmpty())
        qWarning() << "LCE: could not name" << dir << error;
    return dir;
}

/** A temporary folder on the same drive as the worlds, so that they can be moved instead of copied. */
std::unique_ptr<QTemporaryDir> makeTemp(const QString& worldsDir)
{
    const auto parent = QFileInfo(worldsDir).path();
    FS::ensureFolderPathExists(parent);
    return std::make_unique<QTemporaryDir>(QDir(parent).filePath("multilce-XXXXXX"));
}
}  // namespace

QList<World> readWorlds(const QString& worldsDir)
{
    QList<World> out;
    for (const auto& dir : QDir(worldsDir).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const auto world = readWorld(dir.absoluteFilePath());
        if (!world.file.isEmpty())
            out << world;
    }
    std::sort(out.begin(), out.end(), [](const World& a, const World& b) { return a.lastPlayed > b.lastPlayed; });
    return out;
}

bool usesWorldNameFile(const QString& exePath)
{
    return gameFeatures(exePath).worldNames;
}

QString renameWorld(const QString& worldDir, const QString& name, bool nameFile)
{
    const auto clean = name.simplified();
    if (clean.isEmpty())
        return QObject::tr("The name can't be empty.");
    const auto path = QDir(worldDir).filePath(NameFile);
    if (nameFile) {
        QSaveFile f(path);
        if (!f.open(QIODevice::WriteOnly) || f.write(clean.toUtf8()) < 0 || !f.commit())
            return QObject::tr("Could not write %1").arg(QDir::toNativeSeparators(path));
        return {};
    }
    // This build shows the name of the save file, and may take another file in the folder for the save.
    const auto file = saveFile(worldDir);
    if (file.isEmpty())
        return QObject::tr("There is no save in %1").arg(QDir::toNativeSeparators(worldDir));
    auto fileName = FS::RemoveInvalidFilenameChars(clean, '_').left(64);
    while (fileName.endsWith('.') || fileName.endsWith(' '))
        fileName.chop(1);
    const auto renamed = QDir(worldDir).filePath((fileName.isEmpty() ? "World" : fileName) + ".ms");
    if (renamed != file && !QFile::rename(file, renamed))
        return QObject::tr("Could not rename %1").arg(QDir::toNativeSeparators(file));
    QFile::remove(path);
    return {};
}

QString newWorldDir(const QString& worldsDir)
{
    auto time = QDateTime::currentDateTime();
    while (true) {
        const auto dir = QDir(worldsDir).filePath(time.toString("yyyyMMddHHmmss"));
        if (!QFileInfo::exists(dir))
            return dir;
        time = time.addSecs(1);
    }
}

QStringList installedWorkshopWorlds(const QString& worldsDir)
{
    QStringList out;
    const auto list = readWorkshopList(worldsDir);
    for (auto it = list.begin(); it != list.end(); ++it) {
        if (QFileInfo(QDir(worldsDir).filePath(it.key())).isDir())
            out << it.value().toString();
    }
    return out;
}

QString worldConverterPath()
{
    auto path = QDir(QCoreApplication::applicationDirPath()).filePath("multilce_worldconverter");
#ifdef Q_OS_WIN
    path += ".exe";
#endif
    return QFileInfo(path).isExecutable() ? path : QString();
}

bool runWorldTask(QWidget* parent, const QString& title, Task& task)
{
    ProgressDialog dialog(parent);
    dialog.showSkipButton(QObject::tr("Cancel"));
    dialog.execWithTask(&task);
    if (task.getState() == Task::State::Failed)
        QMessageBox::warning(parent, title, task.failReason());
    return task.wasSuccessful();
}
}  // namespace LCE

// ---------------------------------------------------------------------------
// LCEAddTask
// ---------------------------------------------------------------------------
LCEAddTask::LCEAddTask(QString parentDir, QString file, QList<QUrl> parts, QString name)
    : m_name(std::move(name)), m_parentDir(std::move(parentDir)), m_file(std::move(file)), m_parts(std::move(parts))
{}

LCEAddTask::~LCEAddTask()
{
    m_watcher.waitForFinished();
}

void LCEAddTask::executeTask()
{
    FS::ensureFolderPathExists(m_parentDir);
    m_temp = std::make_unique<QTemporaryDir>(QDir(m_parentDir).filePath("multilce-XXXXXX"));
    if (!m_temp->isValid()) {
        emitFailed(tr("Could not write to %1").arg(QDir::toNativeSeparators(m_parentDir)));
        return;
    }
    connect(&m_watcher, &QFutureWatcher<Result>::finished, this, [this] {
        m_result = m_watcher.result();
        if (m_result.error.isEmpty())
            emitSucceeded();
        else
            emitFailed(m_result.error);
    });
    if (m_parts.isEmpty()) {
        install();
        return;
    }

    // The type of archive is read from its contents, so the name doesn't matter.
    m_file = m_temp->filePath("download.zip");
    m_download.setFileName(m_file);
    if (!m_download.open(QIODevice::WriteOnly)) {
        emitFailed(tr("Could not write %1").arg(QDir::toNativeSeparators(m_file)));
        return;
    }
    downloadNext();
}

void LCEAddTask::downloadNext()
{
    setStatus(m_parts.size() == 1 ? tr("Downloading %1").arg(m_name)
                                  : tr("Downloading %1 (part %2 of %3)").arg(m_name).arg(m_part + 1).arg(m_parts.size()));
    m_reply = APPLICATION->network()->get(LCE::makeRequest(m_parts[m_part]));
    connect(m_reply, &QNetworkReply::readyRead, this, [this] { m_download.write(m_reply->readAll()); });
    connect(m_reply, &QNetworkReply::downloadProgress, this, [this](qint64 got, qint64 total) { setProgress(got, std::max<qint64>(total, 0)); });
    connect(m_reply, &QNetworkReply::finished, this, [this] {
        m_reply->deleteLater();
        m_download.write(m_reply->readAll());
        m_download.flush();
        const bool written = m_download.error() == QFileDevice::NoError;
        if (!isRunning())
            return;
        if (m_reply->error() == QNetworkReply::ContentNotFoundError)
            emitFailed(tr("%1 is in the Workshop, but its file is missing there.").arg(m_name));
        else if (m_reply->error() != QNetworkReply::NoError)
            emitFailed(tr("Could not download %1: %2").arg(m_name, m_reply->errorString()));
        else if (!written)
            emitFailed(tr("Could not write %1").arg(QDir::toNativeSeparators(m_file)));
        else if (++m_part < m_parts.size())
            downloadNext();
        else
            install();
    });
}

bool LCEAddTask::abort()
{
    if (!canAbort())
        return false;
    emitAborted();
    if (m_reply)
        m_reply->abort();
    return true;
}

void LCEAddTask::install()
{
    m_download.close();
    setStatus(tr("Adding %1...").arg(m_name));
    setProgress(0, 0);
    m_watcher.setFuture(QtConcurrent::run(work(m_file, m_temp->path())));
}

// ---------------------------------------------------------------------------
// LCEWorldAddTask
// ---------------------------------------------------------------------------
LCEWorldAddTask::LCEWorldAddTask(LCE::WorldTarget target, QString file, QString name)
    : LCEAddTask(QFileInfo(target.worldsDir).path(), std::move(file), {}, std::move(name)), m_target(std::move(target))
{}

LCEWorldAddTask::LCEWorldAddTask(LCE::WorldTarget target, QList<QUrl> parts, QString workshopId, QString name)
    : LCEAddTask(QFileInfo(target.worldsDir).path(), {}, std::move(parts), std::move(name))
    , m_target(std::move(target))
    , m_workshopId(std::move(workshopId))
{}

std::function<LCEAddTask::Result()> LCEWorldAddTask::work(const QString& file, const QString& temp)
{
    return [target = m_target, file, temp, name = m_name, id = m_workshopId] { return add(target, file, temp, name, id); };
}

LCEAddTask::Result LCEWorldAddTask::add(const LCE::WorldTarget& target,
                                             const QString& file,
                                             const QString& temp,
                                             const QString& name,
                                             const QString& workshopId)
{
    Result result;
    const auto unpacked = QDir(temp).filePath("unpacked");
    if (file.endsWith(".ms", Qt::CaseInsensitive)) {
        // The rest of the world folder, if the file is in one: its name and its picture
        const auto world = QDir(unpacked).filePath("world");
        const QDir source(QFileInfo(file).path());
        if (!QDir().mkpath(QDir(world).filePath("thumbnails")) || !QFile::copy(file, QDir(world).filePath(QFileInfo(file).fileName()))) {
            result.error = tr("Could not copy %1").arg(QDir::toNativeSeparators(file));
            return result;
        }
        for (const auto* extra : { "worldname.txt", "thumbnails/thumbData.png" })
            QFile::copy(source.filePath(extra), QDir(world).filePath(extra));
    } else if (!MMCZip::extractDir(file, unpacked)) {
        result.error = tr("%1 could not be unpacked. It may be damaged, or not a zip file.").arg(QFileInfo(file).fileName());
        return result;
    }

    QStringList worlds;
    QString java;
    QStringList dirs{ unpacked };
    for (QDirIterator it(unpacked, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories); it.hasNext();)
        dirs << it.next();
    for (const auto& dir : dirs) {
        if (dir.contains("/__MACOSX"))
            continue;
        if (!LCE::saveFile(dir).isEmpty())
            worlds << dir;
        else if (java.isEmpty() && QFileInfo::exists(QDir(dir).filePath("level.dat")))
            java = dir;
    }
    if (worlds.isEmpty()) {
        if (java.isEmpty())
            result.error = tr("There is no Minecraft world in %1.").arg(QFileInfo(file).fileName());
        result.javaWorld = java;
        return result;
    }

    auto workshop = LCE::readWorkshopList(target.worldsDir);
    for (const auto& dir : worlds) {
        const auto added = LCE::adopt(dir, target, worlds.size() == 1 ? name : QString());
        if (added.isEmpty()) {
            result.error = tr("The world could not be moved to %1").arg(QDir::toNativeSeparators(target.worldsDir));
            break;
        }
        result.added++;
        if (!workshopId.isEmpty())
            workshop[QFileInfo(added).fileName()] = workshopId;
    }
    if (!workshopId.isEmpty() && result.added > 0) {
        QSaveFile f(LCE::workshopListPath(target.worldsDir));
        if (f.open(QIODevice::WriteOnly)) {
            f.write(QJsonDocument(workshop).toJson());
            f.commit();
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// LCEWorldConvertTask
// ---------------------------------------------------------------------------
LCEWorldConvertTask::LCEWorldConvertTask(LCE::WorldTarget target, Type type, QString source, int chunks)
    : m_target(std::move(target)), m_type(type), m_source(std::move(source)), m_chunks(chunks)
{}

LCEWorldConvertTask::~LCEWorldConvertTask()
{
    m_process.disconnect(this);
    if (m_process.state() != QProcess::NotRunning) {
        m_process.kill();
        m_process.waitForFinished();
    }
}

void LCEWorldConvertTask::executeTask()
{
    setStatus(tr("Converting the world..."));
    m_temp = LCE::makeTemp(m_target.worldsDir);
    if (!m_temp->isValid()) {
        emitFailed(tr("Could not write to %1").arg(QDir::toNativeSeparators(QFileInfo(m_target.worldsDir).path())));
        return;
    }
    connect(&m_process, &QProcess::readyReadStandardOutput, this, &LCEWorldConvertTask::readOutput);
    connect(&m_process, &QProcess::finished, this, &LCEWorldConvertTask::finished);
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            emitFailed(tr("The world converter could not be started: %1").arg(m_process.errorString()));
    });
    const QString type = m_type == Type::Java ? "java" : m_type == Type::Xbox360 ? "xbox360" : "ps3";
    m_process.start(LCE::worldConverterPath(), { type, QString::number(m_chunks), QDir::toNativeSeparators(m_source),
                                                 QDir::toNativeSeparators(m_temp->filePath("world")) });
}

void LCEWorldConvertTask::readOutput()
{
    while (m_process.canReadLine()) {
        const auto line = QString::fromUtf8(m_process.readLine()).trimmed();
        const auto word = line.section(' ', 0, 0), rest = line.section(' ', 1);
        if (word == "PROGRESS")
            setProgress(rest.toInt(), 100);
        else if (word == "FAILED_CHUNKS")
            m_damaged = rest.toInt();
        else if (word == "VIA_JAVA")
            m_blocksOnly = true;
        else if (word == "ITEMS") {  // kept, removed, too high or low, and chests that were never opened
            m_removedItems = rest.section(' ', 1, 1).toInt();
            m_outsideItems = rest.section(' ', 2, 2).toInt();
            m_unopenedChests = rest.section(' ', 3, 3).toInt();
        }
        else if (word == "ERROR")
            m_error = rest;
    }
}

void LCEWorldConvertTask::finished(int exitCode, QProcess::ExitStatus status)
{
    if (m_aborted) {
        emitAborted();
        return;
    }
    readOutput();
    if (status != QProcess::NormalExit || exitCode != 0) {
        emitFailed(tr("This world could not be converted: %1").arg(m_error.isEmpty() ? tr("the converter stopped, so the world may be damaged") : m_error));
        return;
    }
    const auto name = m_type == Type::Xbox360 ? QFileInfo(m_source).completeBaseName() : QFileInfo(m_source).fileName();
    if (LCE::adopt(m_temp->filePath("world"), m_target, name).isEmpty()) {
        emitFailed(tr("The world could not be moved to %1").arg(QDir::toNativeSeparators(m_target.worldsDir)));
        return;
    }
    emitSucceeded();
}

bool LCEWorldConvertTask::abort()
{
    m_aborted = true;
    m_process.kill();
    return true;
}
