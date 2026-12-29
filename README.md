# Racing Rivals for Wreckfest 2

Version 1.0.1

Racing Rivals is an unofficial in-game plugin. It marks rival drivers during normal races, both online and offline. You can choose your own rivals, and the mod also picks rivals automatically from the drivers you fight with. Rivals are shown with the game's own rival markers above their cars and on the minimap, and a rival panel tracks each one.

![Racing Rivals during a race, showing the rival panel and a rival marker above a car](https://raw.githubusercontent.com/lIMonkieIl/wreckfest-2-racing-rivals/main/docs/images/in-race.jpg)

This is an unofficial modification. It is not made, endorsed or supported by THQ Nordic.

Racing Rivals only changes what you see. It does not change the game's rival assignments, scores, rewards, or other players' displays.

**Online races are enabled by default.** To disable the mod in online races, set **Enable online** to No in **Settings → RACING RIVALS**. The plugin still loads into the game; uninstall it to remove it completely. In every mode, the mod hides its display whenever the game reports limited visibility.

The publisher's [modding policy](https://modding.wreckfestgame.com/modding_policy.html) restricts reverse engineering and changes to the game program, and prohibits unfair advantages in multiplayer.

## Compatibility

- Windows, 64-bit Wreckfest 2, Steam build **27480312**.
- Direct3D 12. Vulkan and VR are not supported. In split-screen, the mod follows one local player.
- On an unsupported game build, the mod shows a failure notice at the main menu, remains inactive, and writes the reason to `RacingRivals.log`.
- No telemetry setup is needed.
- Works on its own or alongside other compatible mods. Each compatible mod has its own Settings tab and startup notice.

## Install

Download Racing Rivals from Nexus Mods or the [GitHub releases page](https://github.com/lIMonkieIl/wreckfest-2-racing-rivals/releases). [INSTALL.txt](INSTALL.txt) has complete instructions for installing, updating and uninstalling.

1. Close Wreckfest 2 and extract the ZIP to a separate folder.
2. Open the game folder containing `Wreckfest2.exe`. In Steam, right-click Wreckfest 2 and select **Manage > Browse local files**.
3. Copy the `RacingRivals` folder from the extracted `Copy into game folder\plugins` folder into the game's `plugins` folder. Create `plugins` if it does not exist.
4. If the game folder does not already contain `version.dll`, copy `version.dll` from `Copy into game folder` beside `Wreckfest2.exe`. This is Ultimate ASI Loader, which loads the plugin. If `version.dll` already exists, keep it if it is a compatible Ultimate ASI Loader. Do not overwrite a different DLL.
5. Set the game's graphics API to Direct3D 12.
6. Start the game from Steam.

Optionally, double-click **Install Racing Rivals.bat** in the extracted folder to copy the files for you. The script preserves existing settings and saved rivals when updating.

Settings, saved rivals and logs are stored in `Wreckfest 2\plugins\RacingRivals\`. The mod does not appear in the game's official Mods screen.

## Controls and settings

Open the game's **Settings** and choose the **RACING RIVALS** tab. Changes apply immediately and are written to `plugins\RacingRivals\RacingRivals.ini` when you leave. The first option, **Enabled**, turns the whole mod on or off. The tab remains available while the mod is off.

<p>
  <img src="https://raw.githubusercontent.com/lIMonkieIl/wreckfest-2-racing-rivals/main/docs/images/settings-rivals.jpg" alt="RACING RIVALS settings for rivals and the display" width="49%">
  <img src="https://raw.githubusercontent.com/lIMonkieIl/wreckfest-2-racing-rivals/main/docs/images/settings-display.jpg" alt="RACING RIVALS settings for the rival panel and racing modes" width="49%">
  <img src="https://raw.githubusercontent.com/lIMonkieIl/wreckfest-2-racing-rivals/main/docs/images/settings-controls.jpg" alt="RACING RIVALS keyboard shortcut settings" width="49%">
</p>

Press **Ctrl+Shift+V** to open the Racing Rivals menu. Its tabs are **Drivers** for choosing rivals from the current race and **Saved and automatic** for managing your saved rivals and the automatic rivals of this race. While the menu is open, you can drag the rival panel to move it.

If the RACING RIVALS tab cannot be added, the Ctrl+Shift+V menu shows a **Settings** tab instead. In that case, change keyboard shortcuts in `RacingRivals.ini`.

At the main menu, Racing Rivals briefly shows **Racing Rivals Successfully loaded** in the top-right corner. Notices from other compatible mods stack there. **Startup mod notice** can be **Always**, **Failures only**, or **Off**. While the mod is disabled, only a failure is shown.

If the game is installed under Program Files and saving fails, close the game and edit `plugins\RacingRivals\RacingRivals.ini` with administrator permissions.

All keyboard shortcuts below except Esc can be changed under **Controls** in **Settings → RACING RIVALS**. Select a shortcut and press the new key, with Ctrl, Shift, or Alt if you like. Esc cancels. **UNBIND** clears the selected shortcut and **RESET TO DEFAULTS** restores them all. If you reuse a shortcut, it is removed from the action that had it. Controller buttons are not supported. In `RacingRivals.ini`, write shortcuts such as `Ctrl+Shift+V`, `Alt+Q`, `F8`, or `None` under `[Controls]`.

| Control | Action |
| --- | --- |
| Ctrl+Shift+V | Open or close the Racing Rivals menu |
| Esc | Close the Racing Rivals menu |
| Ctrl+Shift+B | Show or hide the rival panel |
| Ctrl+Shift+G | Turn automatic rivals on or off |
| Ctrl+Shift+J | Save the driver directly ahead as a manual rival |
| Ctrl+Shift+K | Save the driver directly behind as a manual rival |
| Ctrl+Shift+P | Show or hide rival results |

### Manual rivals

Press **Ctrl+Shift+V** and click **Add rival** beside a driver on the **Drivers** tab. On the **Saved and automatic** tab, you can enter a driver's name and click **Add by name**, or remove saved rivals, including those who are not in the current race. **Ctrl+Shift+J** and **Ctrl+Shift+K** add the driver directly ahead of or behind you.

Manual rivals are saved to `plugins\RacingRivals\ManualRivals.txt` and are marked again in later races and after restarting the game. Drivers are recognised by name, ignoring differences between uppercase and lowercase English letters. If two drivers in a race have the same name, only the first one is marked. If a player changes their name, remove the old name and add the new one.

### Automatic rivals

By default, Racing Rivals automatically marks the drivers who have hit you the hardest. **Choose rivals from** can select **Drivers who hit me**, **Drivers I hit**, or **Both**. Automatic rivals reset every race.

- **Minimum hits** sets how many hits are needed before a driver can become an automatic rival.
- **Replacement delay** sets how long an automatic rival is kept before another driver can replace it.
- **Ignore teammates** keeps drivers on your team from being chosen.
- **Dismiss** on the **Saved and automatic** tab removes an automatic rival for the rest of the race.

**Manual rival limit** and **Automatic rival limit** can each be set from 0 to 5. Set a limit to 0 to turn that type of rival off.

### Completing and failing rivals

An automatic rival is completed once you take 20% of its health after it was selected, or when you wreck it. If that rival deals the same amount of damage to you first, or wrecks you, the rival fails. The rival panel shows your progress in both directions.

Completed and failed rivals free their slot and are not picked again that race. Change the amount with **Completion damage**, or set it to Off to turn completion and failure off. Manual rivals are never completed or failed.

### Display

Rivals use the game's own rival markers above cars and on the minimap. The rival panel, popups, menu and result cards are drawn by the mod in the style of the game's interface. The panel appears at the start of a supported race and shows each rival's position, health and distance.

To move the panel, open the menu with **Ctrl+Shift+V** and drag it. Its position is saved. You can also adjust **Panel horizontal**, **Panel vertical** and **Size** in **Settings → RACING RIVALS**, or use **Panel position** to reset it. The display is hidden during replays.

### Rival results

After a race, a card for each rival shows its finishing position, damage dealt, damage received and wrecks. Completed and failed automatic rivals are included.

![A rival result card beside the game's reward cards after a race](https://raw.githubusercontent.com/lIMonkieIl/wreckfest-2-racing-rivals/main/docs/images/rival-results.jpg)

On the offline rewards screen, the cards appear beside the game's reward cards and disappear when you continue. When there is no rewards screen, such as in online races, the cards appear where the rival panel is once you finish or the race ends.

Offline and when hosting, damage is the game's own collision damage as a percentage of full health. When joining someone else's online server, damage is estimated from the health lost around each hit and is marked with `~`.

### Racing modes

Racing Rivals works in Banger race, Folk race, Suicide race, Waypoint race, Gauntlet and Time trial. Each mode can be turned off under **Racing modes** in **Settings → RACING RIVALS**. Derby and deathmatch modes are left unchanged.

### Configuration reference

| Setting | Default | Meaning |
| --- | --- | --- |
| `[General] Enabled` | `1` | Turn Racing Rivals on or off |
| `[General] EnableOnline` | `1` | Set to `0` to disable rivals online |
| `[Rivals] ManualLimit` | `2` | Number of manual rivals, from `0` to `5` |
| `[Rivals] AutomaticLimit` | `1` | Number of automatic rivals, from `0` to `5` |
| `[Rivals] EnableAutomatic` | `1` | Choose automatic rivals |
| `[Rivals] AutomaticSource` | `Received` | `Received`, `Dealt`, or `Combined` |
| `[Rivals] MinimumHits` | `1` | Hits needed before a driver can become an automatic rival, from `1` to `20` |
| `[Rivals] HoldSeconds` | `10` | Seconds an automatic rival is kept before it can be replaced, from `0` to `120` |
| `[Rivals] IgnoreTeammates` | `1` | Never choose teammates as automatic rivals |
| `[Rivals] CompletionDamage` | `20` | Damage percentage that completes or fails an automatic rival; `0` turns this off |
| `[Display] NativeMarkers` | `1` | Show the game's rival markers above cars |
| `[Display] MinimapMarkers` | `1` | Show rivals on the minimap |
| `[Display] ShowPanel` | `1` | Show the rival panel |
| `[Display] ShowPopups` | `1` | Show rival popups |
| `[Display] ShowSummary` | `1` | Show rival results after a race |
| `[Display] StartupNotice` | `Always` | `Always`, `FailuresOnly`, or `Off` |
| `[Display] PanelX` | `0.02` | Horizontal panel position as a fraction of the screen width |
| `[Display] PanelY` | `0.30` | Vertical panel position as a fraction of the screen height |
| `[Display] Scale` | `1.00` | Size of the mod's display, from `0.6` to `2` |
| `[Modes] Banger` and the other modes | `1` | Set a mode to `0` to disable rivals in it |

## Update

Close the game, download the new ZIP from Nexus Mods or GitHub, and extract it. Racing Rivals does not update itself. You can run **Install Racing Rivals.bat** from the new download, or update manually. For a manual update, replace only `plugins\RacingRivals\RacingRivals.asi`, keeping your existing `RacingRivals.ini` and `ManualRivals.txt`. New settings use their defaults when they are absent from an existing configuration. Changing settings in game adds the new settings to your file.

## Uninstall

Close the game. Back up `plugins\RacingRivals\RacingRivals.ini` and `ManualRivals.txt` if you want to keep your settings and saved rivals, then delete `Wreckfest 2\plugins\RacingRivals`. Delete the `plugins` folder only if it is empty.

Delete `version.dll` only if you installed it for this mod and no other mod uses it. Delete any fallback logs in `%LOCALAPPDATA%\RacingRivals`.

## Troubleshooting

`RacingRivals.log` is written to `Wreckfest 2\plugins\RacingRivals\RacingRivals.log`. If that folder is not writable, the log is in `%LOCALAPPDATA%\RacingRivals\RacingRivals.log`. The previous session's log is saved as `RacingRivals.previous.log`. The log stays on your computer and records startup information, detected races, selected rivals and errors.

- **No log:** check that `version.dll` is beside `Wreckfest2.exe` and that `RacingRivals.asi` is in `plugins\RacingRivals\`. An older Ultimate ASI Loader may need to be replaced with the included version to load plugins from subfolders.
- **Nothing appears during a race:** check that the game uses Direct3D 12, that the race mode is enabled, and read `RacingRivals.log`. Derby and deathmatch modes are not supported.
- **No RACING RIVALS tab in Settings:** press Ctrl+Shift+V and use the **Settings** tab. Check `RacingRivals.log` for the reason.
- **Racing Rivals Failed to load:** read the reason on the notice and in `RacingRivals.log`.
- **Unsupported game build:** the game has changed and the plugin needs an update.

## Source code

Racing Rivals is open source under the [MIT license](https://github.com/lIMonkieIl/wreckfest-2-racing-rivals/blob/main/LICENSE). See [DEVELOPMENT.md](https://github.com/lIMonkieIl/wreckfest-2-racing-rivals/blob/main/DEVELOPMENT.md) to build it from source.

## Third-party software

- [Dear ImGui](https://github.com/ocornut/imgui), MIT license. Its fallback font, ProggyClean, is also under the MIT license.
- [MinHook](https://github.com/TsudaKageyu/minhook), BSD 2-Clause license.
- [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader), MIT license.
