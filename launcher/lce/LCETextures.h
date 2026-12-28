// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QImage>
#include <QList>
#include <QString>
#include <QStringList>
#include <optional>

#include "lce/LCEWorlds.h"

namespace LCE {

/** A texture or mash-up pack in Windows64Media/DLC, or textures that were put over those of the game. */
struct TexturePack {
    QString folder;  // full path; for replaced game textures, where the originals are kept
    QString name;
    QString description;
    QImage icon;
    std::optional<quint32> packId;  // the game tells packs apart by this number
    qint64 size = 0;
    bool enabled = true;
    bool mashUp = false;        // also has a world, skins or music
    bool gameTextures = false;  // replaces the default textures of the game
};

/** Every pack of a game, disabled ones too. Reads all of them, so don't call it on the GUI thread. */
QList<TexturePack> readTexturePacks(const QString& gameDir);

QString texturePacksFolder(const QString& gameDir);

/** Moves a pack in or out of the folder that the game looks in. Empty on success, otherwise what went wrong. */
QString setTexturePackEnabled(const QString& gameDir, const TexturePack& pack, bool enabled);

/** Deletes a pack, or puts the textures of the game back. Empty on success, otherwise what went wrong. */
QString removeTexturePack(const TexturePack& pack);

/** Workshop packages with textures that are in this game. */
QStringList installedWorkshopTextures(const QString& gameDir);

}  // namespace LCE

/** Adds texture packs to a game: from an archive or folder on this PC, or from links to the parts of an archive. */
class LCETexturePackAddTask : public LCEAddTask {
    Q_OBJECT
   public:
    LCETexturePackAddTask(QString gameDir, QString file);
    LCETexturePackAddTask(QString gameDir, QList<QUrl> parts, QString workshopId, QString name);

   protected:
    std::function<Result()> work(const QString& file, const QString& temp) override;

   private:
    QString m_gameDir;
    QString m_workshopId;
};
