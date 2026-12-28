<p align="center">
<img alt="MultiLCE" src="/program_info/io.github.goeroesmonk.MultiLCE.svg" width="128">
</p>

<h1 align="center">MultiLCE</h1>

<p align="center">
  A launcher for <b>Minecraft: Legacy Console Edition</b> (LCE) builds, based on Prism Launcher. Formerly called LCE Launcher.<br/>
  <br/>This is a <b>fork</b> of <a href="https://github.com/PrismLauncher/PrismLauncher">Prism Launcher</a> and is <b>not</b> endorsed by Prism Launcher or MultiMC.
</p>

## What it does

MultiLCE is built on Prism Launcher's interface but runs **only Legacy Console Edition**
(Java Edition support is removed). LCE support is modelled on the
[LCE Emerald Launcher](https://github.com/LCE-Hub/LCE-Emerald-Launcher):

- **LCE instances.** *Add Instance → Legacy Console Edition* lists the same editions as Emerald
  (neoLegacy, Cafeberry, Legacy Revelations, ReFourJ, Hellish Ends, Lost Legacy, Moon Edition, Todd Client) plus any custom
  zip URL. Pick a branch: *Stable* is the newest `v*` release, the other branches are the repo's release tags
  (works for GitHub, Gitea/Forgejo and GitLab release links).
- **Install and update like Emerald.** The build zip is downloaded (3 tries), game files are replaced while
  worlds, settings, `uid.dat`, `username.txt` and server lists are kept, and the server's `Last-Modified`
  header is stored in `update_timestamp.txt`. Updates are checked at startup and with
  *Help → Check for Game Updates*. Instances with a new build get a yellow badge and an **Update Game** button.
- **LCE accounts.** *Accounts → Add LCE* stores a username and UID. The UID is made from the username, so the same name
  always gets the same UID. You can also import the UID (and name) from **LCE Emerald Launcher**, or the
  `uid.dat` of an existing instance. New accounts start with your Emerald profile if one is found. No Microsoft account is needed. Before each launch `username.txt` and
  `uid.dat` are written, and the Kowhaifans Clubhouse server is added to `servers.db` (can be turned off).
- **Servers.** *Edit → Servers* adds, edits, sorts and removes the servers in the in-game list (`servers.db`), shows which
  ones answer, and joins one directly if the build supports it (`-ip` and `-port`).
- **Worlds.** *Edit → Worlds* lists the worlds of a game to rename, copy or delete, and adds worlds from zip or `.ms` files.
  *Download Worlds* gets worlds from the [LCE Workshop](https://github.com/LCE-Hub/LCE-Workshop). Xbox 360 worlds up to TU19 and
  PS3 worlds up to 1.12 are imported with everything in them; from newer console worlds and Java worlds the blocks, signs and what is
  in chests and other containers. Blocks that LCE doesn't have become a similar one, other items are left out.
- **Texture packs.** *Edit → Texture Packs* lists the texture and mash-up packs of a game to enable, disable or remove, adds
  LCE packs from a file, and downloads them from the [LCE Workshop](https://github.com/LCE-Hub/LCE-Workshop). Packs that
  replace the default textures of the game are undone when you remove them. Java resource packs (1.5 or later) are
  converted when you add them: blocks, items, mobs, armor, paintings and the sky, but not menus, sounds and models.
- **Backup and restore.** *Export* saves an instance with its worlds and settings in a zip. *Add Instance → Import* (or dropping
  the zip on the window) makes an instance from it again, on this PC or another one. `uid.dat` is left out unless you add it.
- **Controllers.** The launcher can be used with an Xbox, PlayStation or Switch controller, including typing with a keyboard on
  the screen. The tooltip of the setting (*Settings → General*) says what each button does.
- **Skins.** *Accounts → Manage Skins* (the same skin window as Prism) picks a skin, Classic/Slim model and an
  optional cape (PNG files in the `skins/capes` folder) for each LCE account. At launch it is packed into
  `Windows64Media/DLC/Custom Skins/Skin.pck`, in the same format Emerald uses, and shows up in-game under Custom Skins.
- **Downloads behind a browser check** (e.g. neoLegacy): the launcher opens the file in your own browser, you pass
  the check there, and it installs the zip from your Downloads folder as soon as it finishes, then moves the zip to
  the Recycle Bin.
- **Install from Zip.** Some hosts sit behind a browser check that blocks launchers. Download the zip in a
  browser and use *Install from Zip...* on the instance's Version page.
- **Wrapper command** (for example `wine` on Linux/macOS), extra launch arguments, and an optional shared game folder
  per instance.

## Installs next to Prism Launcher

It has its own name, icon, app ID (`io.github.goeroesmonk.MultiLCE`), binary (`multilce`) and data folder
(`%APPDATA%\MultiLCE` on Windows, `~/.local/share/MultiLCE` on Linux), so it never touches a Prism install.


## Building

Same as [Prism Launcher](https://prismlauncher.org/wiki/development/build-instructions/): Qt 6 (with Qt NetworkAuth),
CMake, a C++23 compiler and vcpkg or system libraries. On Windows with Visual Studio:

```
cmake --preset default -DCMAKE_PREFIX_PATH=<Qt>\6.8.3\msvc2022_64 -DENABLE_LTO=OFF
cmake --build build --config Release
```

The world converter (`worldconverter/`) downloads part of its source when configuring. Turn it off with
`-DLauncher_BUILD_WORLD_CONVERTER=OFF`.

## License

GPL-3.0, like Prism Launcher. See [LICENSE](LICENSE) and [COPYING.md](COPYING.md).
All Prism Launcher, PolyMC and MultiMC copyright notices are kept.
