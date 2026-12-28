// SPDX-License-Identifier: GPL-3.0-only
#include "LCEJavaPack.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

#include "FileSystem.h"
#include "lce/LCEJavaTextures.h"

namespace LCE {
namespace {
constexpr int MaxTile = 64;       // of a block. The largest that LCE packs use.
constexpr int MaxImage = 16384;   // sides of a picture in a pack
constexpr int FirstNewLayout = 5;  // the pack format of Java 1.15, which has other chests
constexpr int FirstNewBat = 22;    // the one of Java 1.20.3

QString tr(const char* text)
{
    return QCoreApplication::translate("LCEJavaPack", text);
}

// ---------------------------------------------------------------------------
// Pictures. Those of Qt lose the color of pixels that can't be seen, which the game shows at the edges of blocks far away.
// ---------------------------------------------------------------------------
QImage readImage(const QString& file)
{
    QImageReader reader(file);
    const auto size = reader.size();
    if (size.isEmpty() || size.width() > MaxImage || size.height() > MaxImage)
        return {};
    return reader.read().convertToFormat(QImage::Format_ARGB32);
}

/** Half the size. Pixels that can't be seen only count for the color if all of them are like that. */
QImage half(const QImage& in)
{
    QImage out(std::max(1, in.width() / 2), std::max(1, in.height() / 2), QImage::Format_ARGB32);
    for (int y = 0; y < out.height(); y++) {
        auto* line = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < out.width(); x++) {
            int a = 0, r = 0, g = 0, b = 0, r0 = 0, g0 = 0, b0 = 0;
            for (int i = 0; i < 4; i++) {
                const auto p = in.pixel(std::min(x * 2 + (i & 1), in.width() - 1), std::min(y * 2 + (i >> 1), in.height() - 1));
                a += qAlpha(p);
                r += qRed(p) * qAlpha(p);
                g += qGreen(p) * qAlpha(p);
                b += qBlue(p) * qAlpha(p);
                r0 += qRed(p);
                g0 += qGreen(p);
                b0 += qBlue(p);
            }
            line[x] = a > 0 ? qRgba(r / a, g / a, b / a, a / 4) : qRgba(r0 / 4, g0 / 4, b0 / 4, 0);
        }
    }
    return out;
}

QImage resized(QImage in, int width, int height)
{
    if (in.isNull() || in.size() == QSize(width, height))
        return in;
    while (in.width() >= width * 2 && in.height() >= height * 2)
        in = half(in);
    if (in.size() == QSize(width, height))
        return in;
    QImage out(width, height, QImage::Format_ARGB32);
    for (int y = 0; y < height; y++) {
        auto* line = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < width; x++)
            line[x] = in.pixel(x * in.width() / width, y * in.height() / height);
    }
    return out;
}

void place(QImage& on, int x, int y, const QImage& in)
{
    for (int j = 0; j < in.height() && y + j < on.height(); j++) {
        auto* line = reinterpret_cast<QRgb*>(on.scanLine(y + j));
        for (int i = 0; i < in.width() && x + i < on.width(); i++)
            line[x + i] = in.pixel(i, j);
    }
}

QImage empty(int width, int height)
{
    QImage out(width, height, QImage::Format_ARGB32);
    out.fill(0);
    return out;
}

/** Adds what can be seen of the other. */
QImage over(QImage base, const QImage& other)
{
    const auto top = resized(other, base.width(), base.height());
    for (int y = 0; y < base.height(); y++) {
        auto* line = reinterpret_cast<QRgb*>(base.scanLine(y));
        for (int x = 0; x < base.width(); x++) {
            const auto p = top.pixel(x, y);
            const int a = qAlpha(p), under = qAlpha(line[x]) * (255 - a) / 255, all = a + under;
            if (a > 0) {
                line[x] = qRgba((qRed(p) * a + qRed(line[x]) * under) / all, (qGreen(p) * a + qGreen(line[x]) * under) / all,
                                (qBlue(p) * a + qBlue(line[x]) * under) / all, all);
            }
        }
    }
    return base;
}

QImage multiplied(QImage in, QRgb color)
{
    for (int y = 0; y < in.height(); y++) {
        auto* line = reinterpret_cast<QRgb*>(in.scanLine(y));
        for (int x = 0; x < in.width(); x++) {
            const auto p = line[x];
            line[x] = qRgba(qRed(p) * qRed(color) / 255, qGreen(p) * qGreen(color) / 255, qBlue(p) * qBlue(color) / 255, qAlpha(p));
        }
    }
    return in;
}

/** Water is gray since Java 1.13, and gets its color from the biome. In LCE the texture has the color. */
QImage colored(const QImage& water)
{
    qint64 color = 0, count = 0;
    for (int y = 0; y < water.height(); y++) {
        for (int x = 0; x < water.width(); x++) {
            const auto p = water.pixel(x, y);
            color += std::max({ qRed(p), qGreen(p), qBlue(p) }) - std::min({ qRed(p), qGreen(p), qBlue(p) });
            count++;
        }
    }
    return color > count * 12 ? water : multiplied(water, qRgb(0x3f, 0x76, 0xe4));
}

/** Leaves without holes, for the fast graphics. */
QImage withoutHoles(QImage in)
{
    qint64 r = 0, g = 0, b = 0, n = 0;
    for (int y = 0; y < in.height(); y++) {
        for (int x = 0; x < in.width(); x++) {
            if (const auto p = in.pixel(x, y); qAlpha(p) > 127) {
                r += qRed(p);
                g += qGreen(p);
                b += qBlue(p);
                n++;
            }
        }
    }
    const auto dark = n > 0 ? qRgb(int(r / n / 3), int(g / n / 3), int(b / n / 3)) : qRgb(0, 0, 0);
    for (int y = 0; y < in.height(); y++) {
        auto* line = reinterpret_cast<QRgb*>(in.scanLine(y));
        for (int x = 0; x < in.width(); x++)
            line[x] = qAlpha(line[x]) > 127 ? line[x] | 0xff000000 : dark;
    }
    return in;
}

QByteArray png(const QImage& image)
{
    QByteArray out;
    QBuffer buffer(&out);
    buffer.open(QIODevice::WriteOnly);
    image.convertToFormat(QImage::Format_RGBA8888).save(&buffer, "PNG");
    return out;
}

// ---------------------------------------------------------------------------
// The archives of the game, see Pck in LCETextures.cpp
// ---------------------------------------------------------------------------
class PckWriter {
   public:
    enum Type : quint32 { Texture = 2, Info = 4, TexturePackInfo = 5, Localisation = 6, Colors = 9 };
    using Properties = QList<std::pair<QString, QString>>;

    void add(Type type, const QString& name, const QByteArray& data, const Properties& properties = {})
    {
        m_files.append({ type, name, data, properties });
    }

    QByteArray data() const
    {
        QStringList names;
        for (const auto& file : m_files) {
            for (const auto& property : file.properties) {
                if (!names.contains(property.first))
                    names << property.first;
            }
        }
        QByteArray out;
        number(out, 3);
        number(out, quint32(names.size()));
        for (qsizetype i = 0; i < names.size(); i++) {
            number(out, quint32(i));
            text(out, names[i]);
        }
        number(out, quint32(m_files.size()));
        for (const auto& file : m_files) {
            number(out, quint32(file.data.size()));
            number(out, file.type);
            text(out, file.name);
        }
        for (const auto& file : m_files) {
            number(out, quint32(file.properties.size()));
            for (const auto& property : file.properties) {
                number(out, quint32(names.indexOf(property.first)));
                text(out, property.second);
            }
            out += file.data;
        }
        return out;
    }

   private:
    struct File {
        Type type;
        QString name;
        QByteArray data;
        Properties properties;
    };
    static void number(QByteArray& out, quint32 value)
    {
        char bytes[4];
        qToLittleEndian(value, bytes);
        out.append(bytes, 4);
    }
    static void text(QByteArray& out, const QString& value)
    {
        number(out, quint32(value.size()));
        for (const auto c : value) {
            char bytes[2];
            qToLittleEndian<quint16>(c.unicode(), bytes);
            out.append(bytes, 2);
        }
        number(out, 0);
    }
    QList<File> m_files;
};

void bigEndian(QByteArray& out, quint32 value, int bytes)
{
    for (int i = bytes - 1; i >= 0; i--)
        out.append(char(value >> (i * 8)));
}

void shortText(QByteArray& out, const QByteArray& text)
{
    bigEndian(out, quint32(text.size()), 2);
    out += text;
}

/** The name and description. Games look for their own language first, and then for en-EN. */
QByteArray texts(const QString& name, const QString& description)
{
    QByteArray language;
    bigEndian(language, 0, 4);
    shortText(language, "en-EN");
    bigEndian(language, 2, 4);
    shortText(language, "IDS_TP_DESCRIPTION");
    shortText(language, description.toUtf8());
    shortText(language, "IDS_DISPLAY_NAME");
    shortText(language, name.toUtf8());

    QByteArray out;
    bigEndian(out, 0, 4);
    bigEndian(out, 1, 4);
    shortText(out, "en-EN");
    bigEndian(out, quint32(language.size()), 4);
    return out + language;
}

// ---------------------------------------------------------------------------
// The Java pack
// ---------------------------------------------------------------------------
QString plainText(const QJsonValue& in)
{
    QString out;
    if (in.isString()) {
        out = in.toString();
    } else if (in.isArray()) {
        for (const auto& part : in.toArray())
            out += plainText(part);
    } else if (in.isObject()) {
        out = in["text"].toString() + plainText(in["extra"]);
    }
    static const QRegularExpression colors(QStringLiteral("\u00a7."));
    return out.remove(colors);
}

class JavaPack {
   public:
    explicit JavaPack(const QString& dir)
    {
        QFile f(QDir(dir).filePath("pack.mcmeta"));
        QJsonObject meta;
        if (f.open(QIODevice::ReadOnly))
            meta = QJsonDocument::fromJson(f.readAll()).object();
        const auto pack = meta["pack"].toObject();
        description = plainText(pack["description"]).simplified();
        format = pack["pack_format"].toInt();
        if (format == 0) {
            const auto min = pack["min_format"];
            format = min.isArray() ? min[0].toInt() : min.toInt();
        }
        QStringList dirs{ dir };
        for (const auto& overlay : meta["overlays"].toObject()["entries"].toArray()) {  // extra textures for some versions of Java
            const auto name = overlay.toObject()["directory"].toString();
            static const QRegularExpression safe("^[a-z0-9_-]+$");
            if (safe.match(name).hasMatch())
                dirs << QDir(dir).filePath(name);
        }
        for (const auto& d : dirs) {
            for (const auto* path : { "assets/minecraft/textures", "textures" }) {
                if (QFileInfo(QDir(d).filePath(path)).isDir())
                    m_roots << QDir(d).filePath(path);
            }
        }
        flattened = std::any_of(m_roots.begin(), m_roots.end(),
                                [](const QString& root) { return QFileInfo::exists(root + "/block") || QFileInfo::exists(root + "/item"); });
        newChests = format >= FirstNewLayout || !find("entity/chest/normal_left").isEmpty();
    }

    QString description;
    int format = 0;          // which version of Java it is for
    bool flattened = false;  // for Java 1.13 or later
    bool newChests = false;
    int used = 0;

    QString find(const QString& name) const
    {
        for (const auto& root : m_roots) {
            if (const auto file = QString("%1/%2.png").arg(root, name); QFileInfo(file).isFile())
                return file;
        }
        return {};
    }

    QImage image(const QStringList& names)
    {
        for (const auto& name : names) {
            const auto file = find(name);
            if (file.isEmpty())
                continue;
            if (const auto image = readImage(file); !image.isNull()) {
                used++;
                return image;
            }
        }
        return {};
    }

    struct Animation {
        QList<QImage> frames;
        QString times;  // as LCE has them: number*ticks,
    };
    Animation animation(const QStringList& names)
    {
        Animation out;
        for (const auto& name : names) {
            const auto file = find(name);
            const auto image = file.isEmpty() ? QImage() : readImage(file);
            if (image.isNull())
                continue;
            used++;
            QFile f(file + ".mcmeta");
            const auto json = f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object()["animation"].toObject() : QJsonObject();
            const int width = std::clamp(json["width"].toInt(image.width()), 1, image.width());
            const int height = std::clamp(json["height"].toInt(json.contains("width") ? image.height() : std::min(width, image.height())), 1, image.height());
            for (int y = 0; y + height <= image.height() && out.frames.size() < 256; y += height)
                out.frames << image.copy(0, y, width, height);
            const int ticks = std::max(1, json["frametime"].toInt(1));
            QStringList times;
            for (const QJsonValue frame : json["frames"].toArray()) {
                const int index = frame.isObject() ? frame["index"].toInt() : frame.toInt();
                if (index >= 0 && index < out.frames.size())
                    times << QString("%1*%2").arg(index).arg(std::max(1, frame.isObject() ? frame["time"].toInt(ticks) : ticks));
            }
            if (times.isEmpty()) {
                for (int i = 0; i < out.frames.size(); i++)
                    times << QString("%1*%2").arg(i).arg(ticks);
            }
            out.times = times.join(',') + ',';
            return out;
        }
        return out;
    }

    /** Pictures that were one with every frame in it, and are separate since Java 1.9. */
    QList<QImage> dial(const QString& name, int count)
    {
        auto frames = animation({ "items/" + name }).frames;
        if (frames.size() == count)
            return frames;
        frames.clear();
        const auto path = (flattened ? "item/" : "items/") + name;
        for (int i = 0; i < count; i++) {
            const auto file = find(QString("%1_%2").arg(path).arg(i, 2, 10, QChar('0')));
            const auto image = file.isEmpty() ? QImage() : readImage(file);
            // The pack may leave out the ones that look the same as the one before.
            if (image.isNull() && frames.isEmpty())
                return {};
            frames << (image.isNull() ? frames.last() : image);
        }
        used++;
        return frames;
    }

    /** The texture for one place in terrain.png or items.png. */
    QImage tile(const char* names)
    {
        auto list = QString::fromLatin1(names).split('|');
        QString how;
        if (list.first().startsWith('!'))
            how = list.takeFirst();
        if (how == "!compass" || how == "!clock") {
            const auto frames = how == "!clock" ? dial("clock", 64) : dial("compass", 32);
            return frames.isEmpty() ? QImage() : frames[how == "!clock" ? 6 : 13];
        }
        if (how == "!opaque") {
            // The last one has no holes already. Only there if the pack is for Java 1.6 or earlier.
            if (const auto opaque = firstFrame({ list.takeLast() }); !opaque.isNull())
                return opaque;
            const auto leaves = firstFrame(list);
            return leaves.isNull() ? leaves : withoutHoles(leaves);
        }
        if (how == "!cross" || how == "!line") {
            const QString path = flattened ? "block/" : "blocks/";
            const auto line = firstFrame({ path + "redstone_dust_line0" });
            if (line.isNull())
                return firstFrame(list);
            const auto turned = line.transformed(QTransform().rotate(90)).convertToFormat(QImage::Format_ARGB32);
            if (how == "!line")
                return turned;
            const auto dot = firstFrame({ path + "redstone_dust_dot" });
            return dot.isNull() ? over(line, turned) : over(over(line, turned), dot);
        }
        auto image = firstFrame(list);
        if (image.isNull())
            return image;
        if (list.first().contains("/water_"))
            image = colored(image);
        if (how.startsWith("!flow")) {
            const int part = how.back().digitValue(), size = image.width() / 2;
            return size < 1 || image.height() < image.width() ? QImage() : image.copy((part % 2) * size, (part / 2) * size, size, size);
        }
        return image;
    }

    /** How large most blocks and items are, as LCE can have it. */
    int tileSize() const
    {
        QHash<int, int> sizes;
        for (const auto& root : m_roots) {
            for (const auto* folder : { "/blocks", "/block", "/items", "/item" }) {
                for (QDirIterator it(root + folder, { "*.png" }, QDir::Files); it.hasNext();)
                    sizes[QImageReader(it.next()).size().width()]++;
            }
        }
        int size = 16, most = 0;
        for (auto it = sizes.begin(); it != sizes.end(); ++it) {
            if (it.value() > most) {
                most = it.value();
                size = it.key();
            }
        }
        return size > 32 ? MaxTile : size > 16 ? 32 : 16;
    }

   private:
    QImage firstFrame(const QStringList& names)
    {
        const auto frames = animation(names).frames;
        return frames.isEmpty() ? QImage() : frames.first();
    }

    QStringList m_roots;
};

// ---------------------------------------------------------------------------
// Everything that is not a block or an item
// ---------------------------------------------------------------------------
enum Only { Always, OldLayout, OldBat };  // the shape is different since Java 1.13, or since 1.20.3

struct Picture {
    const char* file;  // in res/
    int width;
    int height;
    const char* names;  // in the folder textures of Java
    Only only = Always;
};

constexpr Picture Pictures[] = {
    { "armor/chain_1.png", 64, 32, "models/armor/chainmail_layer_1|entity/equipment/humanoid/chainmail" },
    { "armor/chain_2.png", 64, 32, "models/armor/chainmail_layer_2|entity/equipment/humanoid_leggings/chainmail" },
    { "armor/cloth_1.png", 64, 32, "models/armor/leather_layer_1|entity/equipment/humanoid/leather" },
    { "armor/cloth_1_b.png", 64, 32, "models/armor/leather_layer_1_overlay|entity/equipment/humanoid/leather_overlay" },
    { "armor/cloth_2.png", 64, 32, "models/armor/leather_layer_2|entity/equipment/humanoid_leggings/leather" },
    { "armor/cloth_2_b.png", 64, 32, "models/armor/leather_layer_2_overlay|entity/equipment/humanoid_leggings/leather_overlay" },
    { "armor/diamond_1.png", 64, 32, "models/armor/diamond_layer_1|entity/equipment/humanoid/diamond" },
    { "armor/diamond_2.png", 64, 32, "models/armor/diamond_layer_2|entity/equipment/humanoid_leggings/diamond" },
    { "armor/gold_1.png", 64, 32, "models/armor/gold_layer_1|entity/equipment/humanoid/gold" },
    { "armor/gold_2.png", 64, 32, "models/armor/gold_layer_2|entity/equipment/humanoid_leggings/gold" },
    { "armor/iron_1.png", 64, 32, "models/armor/iron_layer_1|entity/equipment/humanoid/iron" },
    { "armor/iron_2.png", 64, 32, "models/armor/iron_layer_2|entity/equipment/humanoid_leggings/iron" },
    { "armor/power.png", 64, 32, "entity/creeper/creeper_armor" },
    { "environment/clouds.png", 256, 256, "environment/clouds" },
    { "environment/rain.png", 64, 256, "environment/rain" },
    { "environment/snow.png", 64, 256, "environment/snow" },
    { "item/armor_stand.png", 64, 64, "entity/armorstand/wood" },
    { "item/arrows.png", 32, 32, "entity/arrow|entity/projectiles/arrow" },
    { "item/boat.png", 64, 32, "entity/boat" },
    { "item/book.png", 64, 32, "entity/enchanting_table_book" },
    { "item/cart.png", 64, 32, "entity/minecart" },
    { "item/lead_knot.png", 32, 32, "entity/lead_knot" },
    { "item/sign.png", 64, 32, "entity/sign|entity/signs/oak" },
    { "misc/beacon_beam.png", 16, 16, "entity/beacon_beam" },
    { "misc/explosion.png", 128, 128, "entity/explosion" },
    { "misc/foliagecolor.png", 256, 256, "colormap/foliage" },
    { "misc/footprint.png", 8, 8, "particle/footprint" },
    { "misc/grasscolor.png", 256, 256, "colormap/grass" },
    { "misc/mapbg.png", 64, 64, "map/map_background" },
    { "misc/particlefield.png", 256, 256, "entity/end_portal" },
    { "misc/pumpkinblur.png", 256, 256, "misc/pumpkinblur" },
    { "misc/shadow.png", 64, 64, "misc/shadow" },
    { "misc/tunnel.png", 128, 128, "environment/end_sky" },
    { "misc/water.png", 16, 16, "misc/underwater" },
    { "mob/armor_stand.png", 64, 64, "entity/armorstand/wood" },
    { "mob/bat.png", 64, 64, "entity/bat", OldBat },
    { "mob/cat_black.png", 64, 32, "entity/cat/black" },
    { "mob/cat_red.png", 64, 32, "entity/cat/red" },
    { "mob/cat_siamese.png", 64, 32, "entity/cat/siamese" },
    { "mob/cavespider.png", 64, 32, "entity/spider/cave_spider" },
    { "mob/chicken.png", 64, 32, "entity/chicken|entity/chicken/temperate_chicken" },
    { "mob/cow.png", 64, 32, "entity/cow/cow|entity/cow/temperate_cow" },
    { "mob/creeper.png", 64, 32, "entity/creeper/creeper" },
    { "mob/enderdragon/ender.png", 256, 256, "entity/enderdragon/dragon" },
    { "mob/enderdragon/ender_eyes.png", 256, 256, "entity/enderdragon/dragon_eyes" },
    { "mob/enderman.png", 64, 32, "entity/enderman/enderman" },
    { "mob/enderman_eyes.png", 64, 32, "entity/enderman/enderman_eyes" },
    { "mob/fire.png", 64, 32, "entity/blaze" },
    { "mob/ghast.png", 64, 32, "entity/ghast/ghast" },
    { "mob/ghast_fire.png", 64, 32, "entity/ghast/ghast_shooting" },
    { "mob/horse/armor/horse_armor_diamond.png", 128, 128, "entity/horse/armor/horse_armor_diamond", OldLayout },
    { "mob/horse/armor/horse_armor_gold.png", 128, 128, "entity/horse/armor/horse_armor_gold", OldLayout },
    { "mob/horse/armor/horse_armor_iron.png", 128, 128, "entity/horse/armor/horse_armor_iron", OldLayout },
    { "mob/horse/donkey.png", 128, 128, "entity/horse/donkey", OldLayout },
    { "mob/horse/horse_black.png", 128, 128, "entity/horse/horse_black", OldLayout },
    { "mob/horse/horse_brown.png", 128, 128, "entity/horse/horse_brown", OldLayout },
    { "mob/horse/horse_chestnut.png", 128, 128, "entity/horse/horse_chestnut", OldLayout },
    { "mob/horse/horse_creamy.png", 128, 128, "entity/horse/horse_creamy", OldLayout },
    { "mob/horse/horse_darkbrown.png", 128, 128, "entity/horse/horse_darkbrown", OldLayout },
    { "mob/horse/horse_gray.png", 128, 128, "entity/horse/horse_gray", OldLayout },
    { "mob/horse/horse_markings_blackdots.png", 128, 128, "entity/horse/horse_markings_blackdots", OldLayout },
    { "mob/horse/horse_markings_white.png", 128, 128, "entity/horse/horse_markings_white", OldLayout },
    { "mob/horse/horse_markings_whitedots.png", 128, 128, "entity/horse/horse_markings_whitedots", OldLayout },
    { "mob/horse/horse_markings_whitefield.png", 128, 128, "entity/horse/horse_markings_whitefield", OldLayout },
    { "mob/horse/horse_skeleton.png", 128, 128, "entity/horse/horse_skeleton", OldLayout },
    { "mob/horse/horse_white.png", 128, 128, "entity/horse/horse_white", OldLayout },
    { "mob/horse/horse_zombie.png", 128, 128, "entity/horse/horse_zombie", OldLayout },
    { "mob/horse/mule.png", 128, 128, "entity/horse/mule", OldLayout },
    { "mob/lava.png", 64, 32, "entity/slime/magmacube" },
    { "mob/ozelot.png", 64, 32, "entity/cat/ocelot" },
    { "mob/pig.png", 64, 32, "entity/pig/pig|entity/pig/temperate_pig" },
    { "mob/pigzombie.png", 64, 32, "entity/zombie_pigman", OldLayout },
    { "mob/redcow.png", 64, 32, "entity/cow/mooshroom|entity/cow/red_mooshroom" },
    { "mob/saddle.png", 64, 32, "entity/pig/pig_saddle|entity/equipment/pig_saddle/saddle" },
    { "mob/sheep.png", 64, 32, "entity/sheep/sheep" },
    { "mob/sheep_fur.png", 64, 32, "entity/sheep/sheep_fur|entity/sheep/sheep_wool" },
    { "mob/silverfish.png", 64, 32, "entity/silverfish" },
    { "mob/skeleton.png", 64, 32, "entity/skeleton/skeleton" },
    { "mob/skeleton_wither.png", 64, 32, "entity/skeleton/wither_skeleton" },
    { "mob/slime.png", 64, 32, "entity/slime/slime" },
    { "mob/snowman.png", 64, 64, "entity/snowman|entity/snow_golem" },
    { "mob/spider.png", 64, 32, "entity/spider/spider" },
    { "mob/spider_eyes.png", 64, 32, "entity/spider_eyes" },
    { "mob/squid.png", 64, 32, "entity/squid|entity/squid/squid" },
    { "mob/villager_golem.png", 128, 128, "entity/iron_golem|entity/iron_golem/iron_golem" },
    { "mob/witch.png", 64, 128, "entity/witch" },
    { "mob/wither/wither.png", 64, 64, "entity/wither/wither" },
    { "mob/wither/wither_armor.png", 64, 64, "entity/wither/wither_armor" },
    { "mob/wither/wither_invulnerable.png", 64, 64, "entity/wither/wither_invulnerable" },
    { "mob/wolf.png", 64, 32, "entity/wolf/wolf" },
    { "mob/wolf_angry.png", 64, 32, "entity/wolf/wolf_angry" },
    { "mob/wolf_collar.png", 64, 32, "entity/wolf/wolf_collar" },
    { "mob/wolf_tame.png", 64, 32, "entity/wolf/wolf_tame" },
    { "mob/zombie.png", 64, 32, "entity/zombie/zombie" },
    { "mob/zombie_villager.png", 64, 64, "entity/zombie/zombie_villager|entity/zombie_villager/zombie_villager" },
    { "particles.png", 128, 128, "particle/particles" },
    { "terrain/sun.png", 32, 32, "environment/sun|environment/celestial/sun" },
};

/** In the shape that LCE has, up to four times as large. Null if Java has another shape. */
QImage shaped(QImage image, int width, int height)
{
    if (image.isNull())
        return {};
    // Zombies, pigs and some others have an extra layer in the lower half, which LCE doesn't have.
    if (image.width() * height == image.height() * width / 2 && height * 2 == width)
        image = image.copy(0, 0, image.width(), image.height() / 2);
    if (image.width() * height != image.height() * width)
        return {};
    int scale = 1;
    while (scale < 4 && width * scale < image.width() && width * scale < 1024)
        scale *= 2;
    return resized(image, width * scale, height * scale);
}

QStringList split(const char* names)
{
    return QString::fromLatin1(names).split('|');
}

/** The sides of a box on a texture. */
struct Box {
    int x, y, width, height, depth;
    QRect top() const { return { x + depth, y, width, depth }; }
    QRect bottom() const { return { x + depth + width, y, width, depth }; }
    QRect left() const { return { x, y + depth, depth, height }; }
    QRect front() const { return { x + depth, y + depth, width, height }; }
    QRect right() const { return { x + depth + width, y + depth, depth, height }; }
    QRect back() const { return { x + depth + width + depth, y + depth, width, height }; }
};

/**
 * Since Java 1.15 chests are upside down on their texture, with the front at the back, and large ones are two halves. This puts
 * them back. Without a second half it is a small chest.
 */
QImage oldChest(const QImage& chest, const QImage& other = {})
{
    if (chest.isNull() || chest.width() != chest.height() || chest.width() < 64)
        return {};
    const bool large = !other.isNull();
    const int scale = std::clamp(chest.width() / 64, 1, 4);
    auto out = empty((large ? 128 : 64) * scale, 64 * scale);
    const auto copy = [&](const QImage& from, QRect source, QPoint to, bool mirror) {
        const QRect scaled(source.topLeft() * scale, source.size() * scale);
        place(out, to.x() * scale, to.y() * scale, from.copy(scaled).mirrored(mirror, true).convertToFormat(QImage::Format_ARGB32));
    };
    const auto left = resized(chest, 64 * scale, 64 * scale);
    if (!large) {
        for (const auto& box : { Box{ 0, 0, 14, 5, 14 }, Box{ 0, 19, 14, 10, 14 }, Box{ 0, 0, 2, 4, 1 } }) {
            copy(left, box.bottom(), box.top().topLeft(), false);
            copy(left, box.top(), box.bottom().topLeft(), false);
            copy(left, box.left(), box.left().topLeft(), true);
            copy(left, box.right(), box.right().topLeft(), true);
            copy(left, box.back(), box.front().topLeft(), true);
            copy(left, box.front(), box.back().topLeft(), true);
        }
        return out;
    }
    const auto right = resized(other, 64 * scale, 64 * scale);
    const std::pair<Box, Box> boxes[] = { { { 0, 0, 15, 5, 14 }, { 0, 0, 30, 5, 14 } },
                                          { { 0, 19, 15, 10, 14 }, { 0, 19, 30, 10, 14 } },
                                          { { 0, 0, 1, 4, 1 }, { 0, 0, 2, 4, 1 } } };
    for (const auto& [box, whole] : boxes) {
        const QPoint next(box.width, 0);
        copy(right, box.bottom(), whole.top().topLeft(), false);
        copy(left, box.bottom(), whole.top().topLeft() + next, false);
        copy(right, box.top(), whole.bottom().topLeft(), false);
        copy(left, box.top(), whole.bottom().topLeft() + next, false);
        copy(right, box.left(), whole.left().topLeft(), true);
        copy(left, box.right(), whole.right().topLeft(), true);
        copy(right, box.back(), whole.front().topLeft(), true);
        copy(left, box.back(), whole.front().topLeft() + next, true);
        copy(left, box.front(), whole.back().topLeft(), true);
        copy(right, box.front(), whole.back().topLeft() + next, true);
    }
    return out;
}

void addChests(JavaPack& java, PckWriter& out)
{
    const auto add = [&](const char* file, const QImage& image) {
        if (!image.isNull())
            out.add(PckWriter::Texture, QString("res/item/") + file, png(image));
    };
    const std::tuple<const char*, const char*, const char*> chests[] = { { "normal", "chest.png", "largechest.png" },
                                                                         { "trapped", "trapped.png", "trapped_double.png" },
                                                                         { "christmas", "christmas.png", "christmas_double.png" },
                                                                         { "ender", "enderchest.png", nullptr } };
    for (const auto& [name, small, large] : chests) {
        const auto path = QString("entity/chest/") + name;
        const auto image = java.image({ path });
        add(small, java.newChests ? oldChest(image) : shaped(image, 64, 64));
        if (!large)
            continue;
        if (java.newChests) {
            const auto left = java.image({ path + "_left" }), right = java.image({ path + "_right" });
            if (!left.isNull() && !right.isNull())
                add(large, oldChest(left, right));
        } else {
            add(large, shaped(java.image({ path + "_double" }), 128, 64));
        }
    }
}

/** The clothes are a separate picture since Java 1.14. */
void addVillagers(JavaPack& java, PckWriter& out)
{
    const std::pair<const char*, const char*> villagers[] = { { "villager", "" },          { "farmer", "farmer" }, { "librarian", "librarian" },
                                                              { "priest", "cleric" },      { "smith", "armorer" }, { "butcher", "butcher" } };
    const bool separate = !java.find("entity/villager/type/plains").isEmpty() || !java.find("entity/villager/profession/farmer").isEmpty();
    for (const auto& [name, profession] : villagers) {
        auto image = separate ? java.image({ "entity/villager/villager" }) : java.image({ QString("entity/villager/") + name });
        if (separate && !image.isNull()) {
            const auto clothes = java.image({ "entity/villager/type/plains" });
            const auto work = *profession ? java.image({ QString("entity/villager/profession/") + profession }) : QImage();
            if (clothes.isNull() || (*profession && work.isNull()))
                continue;  // it would have no clothes
            image = over(image, clothes);
            if (!work.isNull())
                image = over(image, work);
        }
        if (image = shaped(image, 64, 64); !image.isNull())
            out.add(PckWriter::Texture, QString("res/mob/villager/%1.png").arg(name), png(image));
    }
}

/** All paintings are in one picture, like in Java before 1.14. */
void addPaintings(JavaPack& java, const QImage& game, PckWriter& out)
{
    if (const auto all = shaped(java.image({ "painting/paintings_kristoffer_zetterstrand" }), 256, 256); !all.isNull()) {
        out.add(PckWriter::Texture, "res/art/kz.png", png(all));
        return;
    }
    struct Painting {
        const char* name;
        int x, y, width, height;
    };
    static constexpr Painting paintings[] = {
        { "kebab", 0, 0, 1, 1 },     { "aztec", 1, 0, 1, 1 },       { "alban", 2, 0, 1, 1 },    { "aztec2", 3, 0, 1, 1 },
        { "bomb", 4, 0, 1, 1 },      { "plant", 5, 0, 1, 1 },       { "wasteland", 6, 0, 1, 1 }, { "pool", 0, 2, 2, 1 },
        { "courbet", 2, 2, 2, 1 },   { "sea", 4, 2, 2, 1 },         { "sunset", 6, 2, 2, 1 },   { "creebet", 8, 2, 2, 1 },
        { "wanderer", 0, 4, 1, 2 },  { "graham", 1, 4, 1, 2 },      { "skeleton", 12, 4, 4, 3 }, { "fighters", 0, 6, 4, 2 },
        { "donkey_kong", 12, 7, 4, 3 }, { "match", 0, 8, 2, 2 },    { "bust", 2, 8, 2, 2 },     { "stage", 4, 8, 2, 2 },
        { "void", 6, 8, 2, 2 },      { "skull_and_roses", 8, 8, 2, 2 }, { "wither", 10, 8, 2, 2 }, { "pointer", 0, 12, 4, 4 },
        { "pigscene", 4, 12, 4, 4 }, { "burning_skull", 8, 12, 4, 4 },
    };
    QList<std::pair<const Painting*, QImage>> found;
    int scale = 1;
    for (const auto& painting : paintings) {
        if (const auto image = java.image({ QString("painting/") + painting.name }); !image.isNull()) {
            found.append({ &painting, image });
            while (scale < 4 && scale * 16 * painting.width < image.width())
                scale *= 2;
        }
    }
    if (found.isEmpty() || game.isNull())
        return;
    auto all = resized(game, 256 * scale, 256 * scale);
    const int size = 16 * scale;
    for (const auto& [painting, image] : found)
        place(all, painting->x * size, painting->y * size, resized(image, painting->width * size, painting->height * size));
    if (const auto back = java.image({ "painting/back" }); !back.isNull()) {
        for (int i = 0; i < 16; i++)
            place(all, (12 + i % 4) * size, i / 4 * size, resized(back, size, size));
    }
    out.add(PckWriter::Texture, "res/art/kz.png", png(all));
}

void addMoon(JavaPack& java, PckWriter& out)
{
    auto phases = shaped(java.image({ "environment/moon_phases" }), 128, 64);
    if (phases.isNull()) {
        const char* names[] = { "full_moon", "waning_gibbous",  "third_quarter", "waning_crescent",
                                "new_moon",  "waxing_crescent", "first_quarter", "waxing_gibbous" };
        for (int i = 0; i < 8; i++) {
            const auto phase = shaped(java.image({ QString("environment/celestial/moon/") + names[i] }), 32, 32);
            if (phase.isNull())
                return;
            if (i == 0)
                phases = empty(phase.width() * 4, phase.height() * 2);
            const int size = phases.width() / 4;
            place(phases, i % 4 * size, i / 4 * size, resized(phase, size, size));
        }
    }
    out.add(PckWriter::Texture, "res/terrain/moon_phases.png", png(phases));
    out.add(PckWriter::Texture, "res/terrain/moon.png", png(phases.copy(0, 0, phases.width() / 4, phases.height() / 2)));
}

// ---------------------------------------------------------------------------
// The colors of grass and leaves
// ---------------------------------------------------------------------------
using ColorTable = QList<std::pair<QByteArray, quint32>>;

ColorTable readColors(const QString& folder)
{
    ColorTable out;
    if (QFile f(QDir(folder).filePath("colours.col")); f.open(QIODevice::ReadOnly)) {
        const auto data = f.readAll();
        qsizetype at = 8;
        for (auto i = data.size() < 8 ? 0 : qFromBigEndian<quint32>(data.constData() + 4); i > 0; i--) {
            const qsizetype size = at + 2 <= data.size() ? qFromBigEndian<quint16>(data.constData() + at) : 0;
            if (size == 0 || at + 2 + size + 4 > data.size())
                return {};
            out.append({ data.mid(at + 2, size), qFromBigEndian<quint32>(data.constData() + at + 2 + size) });
            at += 2 + size + 4;
        }
    } else if (QFile x(QDir(folder).filePath("colours.xml")); x.open(QIODevice::ReadOnly)) {
        static const QRegularExpression entry("<colour\\s+name=\"(\\w+)\"\\s+value=\"([0-9a-fA-F]+)\"");
        for (auto it = entry.globalMatch(QString::fromUtf8(x.readAll())); it.hasNext();) {
            const auto match = it.next();
            out.append({ match.captured(1).toLatin1(), match.captured(2).toUInt(nullptr, 16) });
        }
    }
    return out;
}

/** Java picks the color from a picture with the temperature and rain of the biome. LCE has a list with the results. */
void addColors(JavaPack& java, const QString& folder, PckWriter& out)
{
    static const QHash<QByteArray, std::pair<double, double>> biomes = {
        { "Common", { 0.5, 1 } },         { "Ocean", { 0.5, 0.5 } },           { "Plains", { 0.8, 0.4 } },
        { "Desert", { 1, 0 } },           { "ExtremeHills", { 0.2, 0.3 } },    { "Forest", { 0.7, 0.8 } },
        { "Taiga", { 0.05, 0.8 } },       { "River", { 0.5, 0.5 } },           { "Hell", { 1, 0 } },
        { "Sky", { 0.5, 0.5 } },          { "FrozenOcean", { 0, 0.5 } },       { "FrozenRiver", { 0, 0.5 } },
        { "IcePlains", { 0, 0.5 } },      { "IceMountains", { 0, 0.5 } },      { "MushroomIsland", { 0.9, 1 } },
        { "Beach", { 0.8, 0.4 } },        { "MushroomIslandShore", { 0.9, 1 } }, { "DesertHills", { 1, 0 } },
        { "ForestHills", { 0.7, 0.8 } },  { "TaigaHills", { 0.05, 0.8 } },     { "ExtremeHillsEdge", { 0.2, 0.3 } },
        { "Jungle", { 1, 0.9 } },         { "JungleHills", { 1, 0.9 } },       { "Savanna", { 1, 0 } },
    };
    auto table = readColors(folder);
    if (table.isEmpty())
        return;
    const auto grass = resized(java.image({ "colormap/grass" }), 256, 256), leaves = resized(java.image({ "colormap/foliage" }), 256, 256);
    for (auto& [name, color] : table) {
        const auto split = name.indexOf('_');
        const auto& map = name.startsWith("Grass_") ? grass : leaves;
        const auto biome = biomes.constFind(name.mid(split + 1));
        if (map.isNull() || biome == biomes.constEnd() || (!name.startsWith("Grass_") && !name.startsWith("Foliage_")))
            continue;
        const auto [heat, rain] = *biome;
        color = map.pixel(int((1 - heat) * 255), int((1 - rain * heat) * 255)) & 0xffffff;
    }
    QByteArray data;
    bigEndian(data, 0, 4);
    bigEndian(data, quint32(table.size()), 4);
    for (const auto& [name, color] : table) {
        shortText(data, name);
        bigEndian(data, color, 4);
    }
    out.add(PckWriter::Colors, "colours.col", data);
}

// ---------------------------------------------------------------------------
// Blocks and items
// ---------------------------------------------------------------------------
/** For games that make blocks smaller themselves this changes nothing, the others need these files. */
void addWithSmaller(PckWriter& out, const QString& name, const QImage& image, int levels, const PckWriter::Properties& properties = {})
{
    out.add(PckWriter::Texture, name + ".png", png(image), properties);
    auto smaller = image;
    for (int level = 2; level < 2 + levels; level++) {
        smaller = half(smaller);
        out.add(PckWriter::Texture, QString("%1MipMapLevel%2.png").arg(name).arg(level), png(smaller));
    }
}

template <std::size_t Count>
void fill(QImage& atlas, int size, JavaPack& java, const JavaTexture (&textures)[Count])
{
    for (const auto& texture : textures) {
        if ((texture.row + 1) * size > atlas.height())
            continue;
        if (const auto tile = java.tile(texture.names); !tile.isNull())
            place(atlas, texture.column * size, texture.row * size, resized(tile, size, size));
    }
}

QImage strip(const QList<QImage>& frames, int size)
{
    auto out = empty(size, size * int(frames.size()));
    for (qsizetype i = 0; i < frames.size(); i++)
        place(out, 0, int(i) * size, resized(frames[i], size, size));
    return out;
}

void addAnimations(JavaPack& java, const QString& folder, int size, PckWriter& out)
{
    struct Moving {
        const char* name;
        const char* names;
        int tiles = 1;
    };
    static constexpr Moving blocks[] = {
        { "fire_0", "blocks/fire_layer_0|blocks/fire_0|block/fire_0" },
        { "fire_1", "blocks/fire_layer_1|blocks/fire_1|block/fire_1" },
        { "lava", "blocks/lava_still|blocks/lava|block/lava_still" },
        { "lava_flow", "blocks/lava_flow|block/lava_flow", 2 },
        { "water", "blocks/water_still|blocks/water|block/water_still" },
        { "water_flow", "blocks/water_flow|block/water_flow", 2 },
        { "portal", "blocks/portal|block/nether_portal" },
        { "prismarine", "blocks/prismarine_rough|block/prismarine" },
        { "sea_lantern", "blocks/sea_lantern|block/sea_lantern" },
        { "magma", "blocks/magma|block/magma" },
    };
    for (const auto& block : blocks) {
        const auto file = QDir(folder).filePath(QString("textures/blocks/") + block.name);
        if (!QFileInfo::exists(file + ".png"))
            continue;  // this game doesn't have it
        const int width = size * block.tiles;
        auto moving = java.animation(split(block.names));
        if (moving.frames.isEmpty()) {
            if (size == 16)
                continue;
            // The one of the game is too small for the other blocks of this pack.
            const auto image = readImage(file + ".png");
            for (int y = 0; !image.isNull() && y + image.width() <= image.height(); y += image.width())
                moving.frames << image.copy(0, y, image.width(), image.width());
            if (QFile times(file + ".txt"); times.open(QIODevice::ReadOnly))
                moving.times = QString::fromLatin1(times.readAll()).split(QRegularExpression("[\\s,]+"), Qt::SkipEmptyParts).join(',');
            if (moving.frames.isEmpty())
                continue;
        } else if (QString(block.name).startsWith("water")) {
            for (auto& frame : moving.frames)
                frame = colored(frame);
        }
        addWithSmaller(out, QString("res/textures/blocks/") + block.name, strip(moving.frames, width), 2, { { "ANIM", moving.times } });
    }
    for (const auto& [name, count] : { std::pair("clock", 64), std::pair("compass", 32) }) {
        auto frames = java.dial(name, count);
        if (frames.isEmpty() && size > 16) {
            const auto image = readImage(QDir(folder).filePath(QString("textures/items/%1.png").arg(name)));
            for (int y = 0; !image.isNull() && y + image.width() <= image.height(); y += image.width())
                frames << image.copy(0, y, image.width(), image.width());
        }
        if (!frames.isEmpty())
            addWithSmaller(out, QString("res/textures/items/") + name, strip(frames, size), size > 16 ? 1 : 0, { { "ANIM", "" } });
    }
}

/** Blocks next to each other, for the pictures in the menu of the game. */
QImage preview(const QImage& terrain, int size, int width, int height, int columns)
{
    static constexpr std::pair<int, int> blocks[] = { { 0, 3 }, { 0, 1 }, { 1, 0 }, { 0, 4 }, { 1, 4 }, { 3, 2 }, { 0, 7 }, { 7, 7 }, { 2, 3 },
                                                      { 1, 2 }, { 3, 6 }, { 1, 8 }, { 2, 0 }, { 3, 12 }, { 2, 12 }, { 0, 8 }, { 6, 7 }, { 3, 3 } };
    auto out = empty(width, height);
    out.fill(qRgb(0, 0, 0));
    const int block = (width + columns - 1) / columns;
    for (int i = 0; i < int(std::size(blocks)); i++) {
        const auto [row, column] = blocks[i];
        place(out, i % columns * block, i / columns * block, resized(terrain.copy(column * size, row * size, size, size), block, block));
    }
    return out;
}

bool writeFile(const QString& file, const QByteArray& data)
{
    QFile f(file);
    return FS::ensureFilePathExists(file) && f.open(QIODevice::WriteOnly) && f.write(data) == data.size();
}
}  // namespace

QString findJavaPack(const QString& dir)
{
    QStringList found;
    QStringList dirs{ dir };
    for (QDirIterator it(dir, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories); it.hasNext();)
        dirs << it.next();
    for (const auto& d : dirs) {
        const QDir folder(d);
        if (folder.exists("assets/minecraft/textures") || folder.exists("pack.mcmeta") || folder.exists("textures/blocks") ||
            folder.exists("textures/items"))
            found << d;
    }
    // Folders inside a pack can look like one too.
    const auto shortest = std::min_element(found.begin(), found.end(), [](const QString& a, const QString& b) { return a.size() < b.size(); });
    return shortest == found.end() ? QString() : *shortest;
}

QString convertJavaPack(const QString& from,
                        const QString& gameTextures,
                        const QString& originals,
                        const QString& name,
                        quint32 packId,
                        const QString& to)
{
    const auto gameImage = [&](const char* file) {
        const auto original = originals.isEmpty() ? QImage() : readImage(QDir(originals).filePath(file));
        return original.isNull() ? readImage(QDir(gameTextures).filePath(file)) : original;
    };
    const auto gameTerrain = gameImage("terrain.png"), gameItems = gameImage("items.png");
    const int unit = gameTerrain.width() / 16;
    if (unit < 16 || gameTerrain.height() < unit * 16 || gameItems.width() < 256 || gameItems.height() != gameItems.width())
        return tr("Java packs can't be converted for this game, because its own textures were not found.");

    JavaPack java(from);
    const int size = java.tileSize();
    // Games with the blocks of newer updates have andesite here. Others have nothing there.
    bool newer = gameTerrain.height() >= unit * 17;
    if (newer) {
        const auto andesite = gameTerrain.copy(3 * unit, 16 * unit, unit, unit);
        newer = qAlpha(andesite.pixel(unit / 2, unit / 2)) > 0;
    }
    auto terrain = resized(gameTerrain, 16 * size, gameTerrain.height() / unit * size);
    auto items = resized(gameItems, 16 * size, 16 * size);
    fill(terrain, size, java, TerrainTextures);
    fill(items, size, java, ItemTextures);
    if (!newer) {
        // Put back what this game has in other places, and then change those.
        const auto restore = [size](QImage& atlas, const QImage& game, const JavaTexture& texture) {
            const int old = game.width() / 16;
            if ((texture.row + 1) * old <= game.height())
                place(atlas, texture.column * size, texture.row * size,
                      resized(game.copy(texture.column * old, texture.row * old, old, old), size, size));
        };
        for (const auto& texture : OlderTerrainTextures)
            restore(terrain, gameTerrain, texture);
        for (const auto& texture : OlderItemTextures)
            restore(items, gameItems, texture);
        fill(terrain, size, java, OlderTerrainTextures);
        fill(items, size, java, OlderItemTextures);
    }

    PckWriter data;
    data.add(PckWriter::Info, "0", {});
    addWithSmaller(data, "res/terrain", terrain, 2);
    addWithSmaller(data, "res/items", items, size > 16 ? 1 : 0);
    addAnimations(java, gameTextures, size, data);
    for (const auto& picture : Pictures) {
        if ((picture.only != Always && java.flattened && picture.only == OldLayout) || (picture.only == OldBat && java.format >= FirstNewBat))
            continue;
        if (const auto image = shaped(java.image(split(picture.names)), picture.width, picture.height); !image.isNull())
            data.add(PckWriter::Texture, QString("res/") + picture.file, png(image));
    }
    addChests(java, data);
    addVillagers(java, data);
    addPaintings(java, gameImage("art/kz.png"), data);
    addMoon(java, data);
    addColors(java, gameTextures, data);
    if (java.used == 0)
        return tr("%1 has no textures that LCE can use.").arg(name);

    const QString kind = size > 16 ? "x32" : "x16";
    auto icon = readImage(QDir(from).filePath("pack.png"));
    if (icon.isNull())
        icon = terrain.copy(3 * size, 0, size, size);
    PckWriter info;
    info.add(PckWriter::Texture, "icon.png", png(resized(icon, 64, 64)));
    info.add(PckWriter::Texture, "banner.png", png(preview(terrain, size, 420, 95, 9)));
    info.add(PckWriter::Texture, "comparison.png", png(preview(terrain, size, 290, 144, 6)));

    static const QRegularExpression colors(QStringLiteral("\u00a7."));
    const auto shown = QString(name).remove(colors).simplified().left(60);
    PckWriter pack;
    pack.add(PckWriter::Info, "0", {}, { { "PACKID", QString::number(packId) }, { "PACKVERSION", "0" } });
    pack.add(PckWriter::Localisation, "languages.loc", texts(shown, java.description.isEmpty() ? tr("Made from a Java resource pack.") : java.description.left(200)));
    pack.add(PckWriter::TexturePackInfo, QString("%1/%1Info.pck").arg(kind), info.data(),
             { { "PACKID", "0" }, { "DISPLAYNAME", " " }, { "DATAPATH", kind + "Data.pck" } });
    if (!writeFile(FS::PathCombine(to, "Data", kind + "Data.pck"), data.data()) || !writeFile(FS::PathCombine(to, "TexturePack.pck"), pack.data()))
        return tr("Could not write to %1").arg(QDir::toNativeSeparators(to));
    return {};
}
}  // namespace LCE
