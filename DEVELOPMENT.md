# Developing Racing Rivals

## Requirements

- Visual Studio 2022 with **Desktop development with C++**, CMake, and a Windows 10 or 11 SDK.
- An installation of Wreckfest 2 for the compatibility tests. Packaging requires it.

## Build and test

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1
powershell -ExecutionPolicy Bypass -File .\scripts\package.ps1
```

`build.ps1` configures CMake in `build\`, builds the Release configuration and runs the tests. `package.ps1` does the same and writes `dist\RacingRivals-<version>.zip`.

You can also open the folder in Visual Studio or CLion as a CMake project, or open `build\RacingRivals.sln`.

The plugin is `build\bin\Release\RacingRivals.asi`. The integration tests use `RacingRivalsTest.asi`, which is built from the same sources with `RACINGRIVALS_TEST_BUILD` defined. That build adds the `RacingRivals_Test*` exports and is never packaged. `tests/other_mod.cpp` is a stand-in mod that the settings and rendering tests load beside Racing Rivals. They check that both mods get their own Settings tab, that their rendering hooks work together in any load order, and that their startup notices stack.

The rendering tests write screenshots of each display state to `build\render-test\`.

### Game location

CMake looks for the game in the default Steam folder. If Wreckfest 2 is installed elsewhere, set the path to its folder:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DWRECKFEST_GAME_DIR="D:/Games/Wreckfest 2"
```

Without the game files, the tests that need them are skipped.

## Source layout

| File | Purpose |
| --- | --- |
| `src/plugin.cpp` | Plugin startup, game hooks, controls, the rival panel, menu, result cards and startup notice |
| `src/core.cpp`, `src/core.h` | Rival selection, damage tracking, completion and failure |
| `src/game.cpp`, `src/game.h` | Reading race data from the game and choosing the game's rival markers |
| `src/platform.cpp` | Configuration, saved rivals and logging |
| `src/renderer.cpp` | Direct3D 12 rendering hooks and input handling |
| `src/settings_page.cpp` | The rows of the RACING RIVALS tab in the game's Settings |
| `src/version.rc.in` | Version information embedded in the plugin |
| `config/RacingRivals.ini` | Default settings included in the download. Keep them in step with `Config` in `src/core.h` |
| `scripts/` | Build, packaging and installation scripts |
| `tests/` | Automated tests and the stand-in mod |
| `third_party/` | Bundled libraries and their licenses |

## Working alongside other mods

These files are shared interfaces. Other mods that include the same files work alongside Racing Rivals, so keep their layouts and names unchanged.

| File | Purpose |
| --- | --- |
| `src/mod_settings_api.h` | The interface a mod exports to get its own category tab in the game's Settings |
| `src/settings_host/` | The host that adds those tabs. One host runs per game process and serves every mod |
| `src/mod_keys.h` | Key binding values and names |
| `src/mod_notice_layout.h` | Placement of each mod's startup notice |
| `src/mod_hook_lock.h` | A lock held while installing hooks on functions that several mods hook |

## Hit detection

Offline and when hosting, hits come from the game's collision events. A hit counts when the attacking car's momentum is at least 2.5 and the victim takes damage.

Online clients do not receive collision events, and the server only sends them scoring events for hits they deal. On a client, Racing Rivals reads the contacts of each car and pairs them with the health lost around that time. Wrecks come from the game's wreck feed.

The racing mode is identified by the name of the game mode file, because every racing mode has the same id.

## Game updates

Racing Rivals uses addresses for Steam build 27480312. After a game update, check these files:

- `src/game.h` and `src/game.cpp`
- `src/settings_host/game_host.cpp`
- The build number in the unsupported build messages in `src/plugin.cpp`, and in `README.md`

## Screenshots

Put screenshots for `README.md` in `docs/images/` and link them with their full address, so they also work in the copy of `README.md` inside the download:

```markdown
![Description of the screenshot](https://raw.githubusercontent.com/lIMonkieIl/wreckfest-2-racing-rivals/main/docs/images/in-race.jpg)
```

## Releasing

1. Change the version in `project(RacingRivals VERSION ...)` in `CMakeLists.txt`, and in `README.md` and `INSTALL.txt`.
2. Run `scripts\package.ps1`.
3. Merge `dev` into `main` and tag the release as `v<version>`.
