// SPDX-License-Identifier: GPL-3.0-only
#include "LCETextures.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QtEndian>
#include <algorithm>

#include "FileSystem.h"
#include "MMCZip.h"
#include "StringUtils.h"
#include "lce/LCEJavaPack.h"

namespace LCE {
namespace {
constexpr auto PackFile = "TexturePack.pck";
constexpr auto ListFile = "multilce.json";

QString disabledFolder(const QString& gameDir)
{
    return FS::PathCombine(gameDir, "Windows64Media", "DLC_disabled");
}

/** Which Workshop package each folder came from. In Windows64Media because updates of the game keep that. */
QString workshopList(const QString& gameDir)
{
    return FS::PathCombine(gameDir, "Windows64Media", "multilce_texturepacks.json");
}

/** The default textures of the game that a package can replace, and where their originals are kept. */
QString gameTextures(const QString& gameDir)
{
    return FS::PathCombine(gameDir, "Common/res/TitleUpdate/res");
}

QString originalsFolder(const QString& gameDir)
{
    return FS::PathCombine(gameDir, "Windows64Media", "multilce_originals");
}

QJsonObject readJson(const QString& file)
{
    QFile f(file);
    return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
}

bool writeJson(const QString& file, const QJsonObject& json)
{
    QSaveFile f(file);
    return f.open(QIODevice::WriteOnly) && f.write(QJsonDocument(json).toJson()) >= 0 && f.commit();
}

/**
 * The archives of the game (.pck). All numbers are 32 bits, in the byte order of the console the file was made for:
 * version, the names of the properties, the size, type and name of each file, then the properties and data of each.
 */
struct Pck {
    enum Type : quint32 { Info = 4, TexturePackInfo = 5, Localisation = 6, GameRules = 7, GameRulesHeader = 10 };
    struct File {
        quint32 type = 0;
        QString name;
        QHash<QString, QString> properties;
        QByteArray data;
    };
    QList<File> files;

    static std::optional<Pck> read(const QByteArray& data)
    {
        for (const bool little : { true, false }) {
            if (auto pck = Reader{ data, little }.read())
                return pck;
        }
        return std::nullopt;
    }

   private:
    struct Reader {
        const QByteArray& data;
        bool little;
        qsizetype at = 0;
        bool ok = true;

        quint32 number()
        {
            if (!ok || data.size() - at < 4) {
                ok = false;
                return 0;
            }
            const auto* p = data.constData() + at;
            at += 4;
            return little ? qFromLittleEndian<quint32>(p) : qFromBigEndian<quint32>(p);
        }
        QString text()
        {
            const qsizetype length = number();
            if (!ok || length > (data.size() - at) / 2) {
                ok = false;
                return {};
            }
            QString out;
            for (qsizetype i = 0; i < length; i++, at += 2) {
                const auto* p = data.constData() + at;
                out += QChar(little ? qFromLittleEndian<quint16>(p) : qFromBigEndian<quint16>(p));
            }
            number();
            return out;
        }
        std::optional<Pck> read()
        {
            if (number() > 0xffff)  // the version, in the other byte order
                return std::nullopt;
            QHash<quint32, QString> names;
            for (quint32 i = number(); ok && i > 0; i--) {
                const auto id = number();
                names[id] = text();
            }
            if (names.values().contains("XMLVERSION"))
                number();
            Pck pck;
            QList<quint32> sizes;
            for (quint32 i = number(); ok && i > 0; i--) {
                File file;
                sizes << number();
                file.type = number();
                file.name = text();
                pck.files << file;
            }
            for (qsizetype i = 0; ok && i < pck.files.size(); i++) {
                for (quint32 j = number(); ok && j > 0; j--) {
                    const auto id = number();
                    pck.files[i].properties[names.value(id)] = text();
                }
                if (!ok || sizes[i] > data.size() - at)
                    return std::nullopt;
                pck.files[i].data = data.mid(at, sizes[i]);
                at += sizes[i];
            }
            return ok ? std::optional(pck) : std::nullopt;
        }
    };
};

/**
 * The English texts of a .loc file. The sizes in it are often wrong because packs are made from a template, so this looks for
 * the start of the language instead: its name is in the file twice, and the second one has the texts after it.
 */
QHash<QString, QString> readTexts(const QByteArray& data)
{
    const auto number = [&](qsizetype at) { return at + 4 <= data.size() ? qFromBigEndian<quint32>(data.constData() + at) : 0; };
    const auto text = [&](qsizetype& at) -> std::optional<QString> {
        if (at + 2 > data.size())
            return std::nullopt;
        const auto size = qFromBigEndian<quint16>(data.constData() + at);
        if (at + 2 + size > data.size())
            return std::nullopt;
        at += 2 + size;
        return QString::fromUtf8(data.constData() + at - size, size);
    };

    QStringList keys;  // newer files have them once, at the start, instead of with every text
    if (number(0) == 2 && data.size() > 9 && data[8] == 0) {
        qsizetype at = 13;
        for (quint32 i = std::min<quint32>(number(9), 1000); i > 0; i--)
            keys << text(at).value_or(QString());
    }
    for (const auto* language : { "en-EN", "en-GB", "en-US" }) {
        const auto name = QByteArray("\0\5", 2) + language;
        auto at = data.lastIndexOf(name);
        if (at < 0 || at == data.indexOf(name))
            continue;
        at += name.size();
        const auto count = std::min<quint32>(number(at), 1000);
        at += 4;
        QHash<QString, QString> out;
        for (quint32 i = 0; i < count; i++) {
            const auto key = keys.isEmpty() ? text(at) : keys.value(i);
            const auto value = text(at);
            if (!key || !value)
                break;
            out[*key] = value->simplified();
        }
        if (!out.isEmpty())
            return out;
    }
    return {};
}

qint64 folderSize(const QString& dir)
{
    qint64 size = 0;
    for (QDirIterator it(dir, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories); it.hasNext();) {
        it.next();
        size += it.fileInfo().size();
    }
    return size;
}

TexturePack readPack(const QString& dir, bool enabled)
{
    TexturePack pack;
    pack.folder = dir;
    pack.enabled = enabled;
    pack.name = QFileInfo(dir).fileName();
    pack.size = folderSize(dir);
    QFile f(QDir(dir).filePath(PackFile));
    const auto pck = f.open(QIODevice::ReadOnly) ? Pck::read(f.readAll()) : std::nullopt;
    if (!pck) {
        pack.description = QObject::tr("This pack could not be read. It may be damaged.");
        return pack;
    }
    for (const auto& file : pck->files) {
        if (file.type == Pck::Info && file.properties.contains("PACKID")) {
            bool ok = false;
            const auto id = file.properties["PACKID"].toUInt(&ok);
            if (ok)
                pack.packId = id;
        } else if (file.type == Pck::Localisation) {
            const auto texts = readTexts(file.data);
            if (const auto name = texts.value("IDS_DISPLAY_NAME"); !name.isEmpty())
                pack.name = name;
            pack.description = texts.value("IDS_TP_DESCRIPTION");
        } else if (file.type == Pck::GameRules || file.type == Pck::GameRulesHeader) {
            pack.mashUp = true;
        } else if (file.type == Pck::TexturePackInfo && pack.icon.isNull()) {
            const auto info = Pck::read(file.data);
            for (const auto& image : info ? info->files : QList<Pck::File>()) {
                if (image.name.compare("icon.png", Qt::CaseInsensitive) == 0)
                    pack.icon.loadFromData(image.data);
            }
        }
    }
    return pack;
}

QByteArray hashOf(const QString& file)
{
    QFile f(file);
    QCryptographicHash hash(QCryptographicHash::Sha1);
    return f.open(QIODevice::ReadOnly) && hash.addData(&f) ? hash.result().toHex() : QByteArray();
}

/** The textures in dir that are still in the game. An update of the game puts its own back. */
QStringList replacedFiles(const QString& gameDir, const QJsonObject& list)
{
    QStringList out;
    const auto files = list.value("files").toObject();
    for (auto it = files.begin(); it != files.end(); ++it) {
        if (hashOf(FS::PathCombine(gameTextures(gameDir), it.key())) == it.value().toString().toLatin1())
            out << it.key();
    }
    return out;
}

/** A number for a new pack that no other pack has. The same for the same name, so that the game keeps it selected. */
quint32 freePackId(const QString& gameDir, const QString& folder);

QStringList subfolders(const QString& dir)
{
    QStringList out;
    for (const auto& info : QDir(dir).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase))
        out << info.absoluteFilePath();
    return out;
}

/** Puts the textures of the game back that a package replaced. */
QString restoreGameTextures(const QString& originals)
{
    // <game>/Windows64Media/multilce_originals/<package>
    const auto gameDir = QDir::cleanPath(QDir(originals).filePath("../../.."));
    const auto list = readJson(QDir(originals).filePath(ListFile));
    for (const auto& name : replacedFiles(gameDir, list)) {
        const auto target = FS::PathCombine(gameTextures(gameDir), name);
        const auto original = FS::PathCombine(originals, "files", name);
        if (!QFile::remove(target) || (QFileInfo::exists(original) && !QFile::copy(original, target)))
            return QObject::tr("Could not put back %1").arg(QDir::toNativeSeparators(target));
    }
    return FS::deletePath(originals) ? QString() : QObject::tr("Could not delete %1").arg(QDir::toNativeSeparators(originals));
}

QString replaceGameTextures(const QString& gameDir, const QString& from, const QString& id, const QString& name)
{
    const auto textures = gameTextures(gameDir);
    if (!QFileInfo(textures).isDir())
        return QObject::tr("These textures don't work with this game: it has no folder %1.").arg(QDir::toNativeSeparators(textures));
    // Only one at a time: with two, the originals of the second would be the textures of the first.
    for (const auto& other : subfolders(originalsFolder(gameDir))) {
        if (const auto error = restoreGameTextures(other); !error.isEmpty())
            return error;
    }

    const auto originals = FS::PathCombine(originalsFolder(gameDir), id);
    QJsonObject files;
    QStringList names;
    for (QDirIterator it(from, QDir::Files, QDirIterator::Subdirectories); it.hasNext();) {
        const auto relative = QDir(from).relativeFilePath(it.next());
        const auto original = FS::PathCombine(originals, "files", relative);
        const auto target = FS::PathCombine(textures, relative);
        if (!FS::ensureFilePathExists(original) || (QFileInfo::exists(target) && !QFile::copy(target, original))) {
            FS::deletePath(originals);
            return QObject::tr("Could not keep a copy of %1").arg(QDir::toNativeSeparators(target));
        }
        files[relative] = QString::fromLatin1(hashOf(it.filePath()));
        names << relative;
    }
    // Written before anything is replaced, so that it can always be undone.
    if (!writeJson(FS::PathCombine(originals, ListFile), { { "name", name }, { "files", files } })) {
        FS::deletePath(originals);
        return QObject::tr("Could not write to %1").arg(QDir::toNativeSeparators(originals));
    }
    for (const auto& relative : names) {
        const auto target = FS::PathCombine(textures, relative);
        QFile::remove(target);
        if (!FS::ensureFilePathExists(target) || !QFile::copy(QDir(from).filePath(relative), target)) {
            // This one is not the new one, so put it back separately.
            QFile::remove(target);
            QFile::copy(FS::PathCombine(originals, "files", relative), target);
            restoreGameTextures(originals);
            return QObject::tr("Could not write %1").arg(QDir::toNativeSeparators(target));
        }
    }
    return {};
}
}  // namespace

QString texturePacksFolder(const QString& gameDir)
{
    return FS::PathCombine(gameDir, "Windows64Media", "DLC");
}

QList<TexturePack> readTexturePacks(const QString& gameDir)
{
    QList<TexturePack> out;
    for (const bool enabled : { true, false }) {
        // Skin packs are in the same folder, but don't have this file.
        for (const auto& dir : subfolders(enabled ? texturePacksFolder(gameDir) : disabledFolder(gameDir))) {
            if (QFileInfo::exists(QDir(dir).filePath(PackFile)))
                out << readPack(dir, enabled);
        }
    }
    // Many packs are made from another one, and still have its name inside.
    QHash<QString, int> names;
    for (const auto& pack : out)
        names[pack.name]++;
    for (auto& pack : out) {
        if (names[pack.name] > 1)
            pack.name = QString("%1 (%2)").arg(pack.name, QFileInfo(pack.folder).fileName());
    }
    for (const auto& dir : subfolders(originalsFolder(gameDir))) {
        const auto list = readJson(QDir(dir).filePath(ListFile));
        const auto files = replacedFiles(gameDir, list);
        if (files.isEmpty())
            continue;
        TexturePack pack;
        pack.folder = dir;
        pack.name = list.value("name").toString();
        pack.description = QObject::tr("Replaces the default textures of the game. Removing it puts them back. Only one pack like this can be used at a time.");
        pack.gameTextures = true;
        for (const auto& file : files)
            pack.size += QFileInfo(FS::PathCombine(gameTextures(gameDir), file)).size();
        out << pack;
    }
    std::sort(out.begin(), out.end(),
              [](const TexturePack& a, const TexturePack& b) { return StringUtils::naturalCompare(a.name, b.name, Qt::CaseInsensitive) < 0; });
    return out;
}

namespace {
quint32 freePackId(const QString& gameDir, const QString& folder)
{
    QList<quint32> taken;
    for (const auto& pack : readTexturePacks(gameDir)) {
        if (pack.packId && QFileInfo(pack.folder).fileName().compare(folder, Qt::CaseInsensitive) != 0)
            taken << *pack.packId;
    }
    const auto hash = QCryptographicHash::hash(folder.toUtf8(), QCryptographicHash::Sha1);
    quint32 id = 100000 + qFromBigEndian<quint32>(hash.constData()) % 900000;
    while (taken.contains(id))
        id++;
    return id;
}
}  // namespace

QString setTexturePackEnabled(const QString& gameDir, const TexturePack& pack, bool enabled)
{
    if (pack.gameTextures || pack.enabled == enabled)
        return {};
    const auto parent = enabled ? texturePacksFolder(gameDir) : disabledFolder(gameDir);
    const auto target = QDir(parent).filePath(QFileInfo(pack.folder).fileName());
    if (QFileInfo::exists(target)) {
        // An update of the game can bring back a pack that was disabled. When disabling, the one in use is the newest.
        if (enabled)
            return QObject::tr("There is already a pack in %1").arg(QDir::toNativeSeparators(target));
        if (!FS::deletePath(target))
            return QObject::tr("Could not delete %1").arg(QDir::toNativeSeparators(target));
    }
    if (!FS::ensureFolderPathExists(parent) || !QDir().rename(pack.folder, target))
        return QObject::tr("Could not move %1").arg(QDir::toNativeSeparators(pack.folder));
    return {};
}

QString removeTexturePack(const TexturePack& pack)
{
    if (pack.gameTextures)
        return restoreGameTextures(pack.folder);
    return FS::trash(pack.folder) || FS::deletePath(pack.folder) ? QString()
                                                                 : QObject::tr("Could not delete %1").arg(QDir::toNativeSeparators(pack.folder));
}

QStringList installedWorkshopTextures(const QString& gameDir)
{
    QStringList out;
    const auto list = readJson(workshopList(gameDir));
    for (auto it = list.begin(); it != list.end(); ++it) {
        for (const auto& parent : { texturePacksFolder(gameDir), disabledFolder(gameDir) }) {
            if (QFileInfo::exists(FS::PathCombine(parent, it.key(), PackFile)))
                out << it.value().toString();
        }
    }
    for (const auto& dir : subfolders(originalsFolder(gameDir))) {
        if (!replacedFiles(gameDir, readJson(QDir(dir).filePath(ListFile))).isEmpty())
            out << QFileInfo(dir).fileName();
    }
    return out;
}
}  // namespace LCE

// ---------------------------------------------------------------------------
// LCETexturePackAddTask
// ---------------------------------------------------------------------------
LCETexturePackAddTask::LCETexturePackAddTask(QString gameDir, QString file)
    : LCEAddTask(FS::PathCombine(gameDir, "Windows64Media"), file, {}, QFileInfo(file).completeBaseName()), m_gameDir(std::move(gameDir))
{}

LCETexturePackAddTask::LCETexturePackAddTask(QString gameDir, QList<QUrl> parts, QString workshopId, QString name)
    : LCEAddTask(FS::PathCombine(gameDir, "Windows64Media"), {}, std::move(parts), std::move(name))
    , m_gameDir(std::move(gameDir))
    , m_workshopId(std::move(workshopId))
{}

std::function<LCEAddTask::Result()> LCETexturePackAddTask::work(const QString& file, const QString& temp)
{
    return [gameDir = m_gameDir, workshopId = m_workshopId, name = m_name, file, temp]() -> Result {
        Result result;
        const auto shownName = QFileInfo(file).fileName();
        const auto unpacked = QDir(temp).filePath("unpacked");
        if (QFileInfo(file).isDir() ? !FS::copy(file, QDir(unpacked).filePath(shownName))() : !MMCZip::extractDir(file, unpacked)) {
            result.error = tr("%1 could not be unpacked. It may be damaged, or not a zip file.").arg(shownName);
            return result;
        }
        QStringList packs, loose;
        bool tooOld = false;
        QStringList dirs{ unpacked };
        for (QDirIterator it(unpacked, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories); it.hasNext();)
            dirs << it.next();
        for (const auto& dir : dirs) {
            const QDir d(dir);
            if (dir.contains("/__MACOSX"))
                continue;
            tooOld = tooOld || d.exists("pack.txt");
            if (d.exists(LCE::PackFile))
                packs << dir;
            else if (d.exists("terrain.png"))
                loose << dir;
        }
        if (const auto java = packs.isEmpty() ? LCE::findJavaPack(unpacked) : QString(); !java.isEmpty()) {
            auto folder = FS::RemoveInvalidFilenameChars(name, '_').remove(QRegularExpression(QStringLiteral("\u00a7."))).trimmed();
            if (folder.isEmpty())
                folder = "Java pack";
            const auto originals = LCE::subfolders(LCE::originalsFolder(gameDir));
            const auto converted = QDir(temp).filePath("converted/" + folder);
            result.error = LCE::convertJavaPack(java, LCE::gameTextures(gameDir), originals.isEmpty() ? QString() : originals.first() + "/files",
                                                name, LCE::freePackId(gameDir, folder), converted);
            if (!result.error.isEmpty())
                return result;
            packs << converted;
        }
        if (packs.isEmpty() && (tooOld || loose.size() != 1)) {
            result.error = tooOld ? tr("%1 is a Java pack from before Java 1.5. Only newer ones can be converted.").arg(shownName)
                                  : tr("There is no LCE or Java texture pack in %1.").arg(shownName);
            return result;
        }
        if (packs.isEmpty()) {
            const auto id = workshopId.isEmpty() ? FS::RemoveInvalidFilenameChars(name, '_') : workshopId;
            result.error = LCE::replaceGameTextures(gameDir, loose.first(), id, name);
            result.added = result.error.isEmpty();
            return result;
        }

        auto workshop = LCE::readJson(LCE::workshopList(gameDir));
        for (const auto& pack : packs) {
            // The name of the folder in the archive, so that adding a pack again replaces it.
            const auto folder = pack == unpacked ? FS::RemoveInvalidFilenameChars(name, '_') : QFileInfo(pack).fileName();
            const auto target = FS::PathCombine(LCE::texturePacksFolder(gameDir), folder);
            const auto disabled = FS::PathCombine(LCE::disabledFolder(gameDir), folder);
            const auto old = QDir(temp).filePath("old");
            FS::deletePath(old);
            const bool replaces = QFileInfo::exists(target);
            if (!FS::ensureFolderPathExists(LCE::texturePacksFolder(gameDir)) || (replaces && !QDir().rename(target, old)) ||
                !QDir().rename(pack, target)) {
                if (replaces && !QFileInfo::exists(target))
                    QDir().rename(old, target);
                result.error = tr("The pack could not be moved to %1").arg(QDir::toNativeSeparators(target));
                break;
            }
            if (QFileInfo::exists(disabled))
                FS::deletePath(disabled);
            result.added++;
            if (workshopId.isEmpty())
                workshop.remove(folder);
            else
                workshop[folder] = workshopId;
        }
        if (result.added > 0)
            LCE::writeJson(LCE::workshopList(gameDir), workshop);
        return result;
    };
}
