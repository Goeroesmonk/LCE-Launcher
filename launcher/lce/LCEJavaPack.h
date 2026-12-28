// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QString>

namespace LCE {

/** The folder in dir, or one below it, that a Java resource pack (since Java 1.5) starts in. Empty if there is none. */
QString findJavaPack(const QString& dir);

/**
 * Makes an LCE texture pack out of a Java resource pack: blocks, items, mobs, armor, paintings, the sky and the colors of biomes.
 * What the pack doesn't have, or LCE has another shape for, keeps the texture of the game.
 *
 * java is the folder with the unpacked pack, gameTextures the game's own folder with terrain.png, originals where textures of the
 * game that were replaced are kept (may be empty), and to the folder to make. Empty on success, otherwise what went wrong.
 */
QString convertJavaPack(const QString& java,
                        const QString& gameTextures,
                        const QString& originals,
                        const QString& name,
                        quint32 packId,
                        const QString& to);

}  // namespace LCE
