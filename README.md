# NavKitSDKMod

NavKitSDKMod is a mod that sends the loaded scene to [NavKit](https://github.com/glacier-modding/NavKit). It is built for three games, each with its own mod SDK:

| Game | Mod SDK | Release zip |
|------|---------|-------------|
| HITMAN 3 | [ZHMModSDK](https://github.com/OrfeasZ/ZHMModSDK) | `NavKitSDKMod-Release.zip` |
| 007 First Light | [ZKntSDK](https://github.com/OrfeasZ/ZKntSDK) | `NavKitSDKMod-FirstLight.zip` |
| Hitman: Absolution | [HitmanAbsolutionSDK](https://github.com/pavledev/HitmanAbsolutionSDK) | `NavKitSDKMod-Absolution.zip` |

NavKit uses the scene to build navmeshes (NAVP), AI reasoning grids (AIRG), crowd maps, maps and scatter data. For HITMAN 3 and 007 First Light, which share most of their engine, the mod sends the meshes of the scene with their collision, materials, rooms and the template (TEMP and TBLU) each is made from, which NavKit's Glacier brick export names them by, and the pathfinding boxes and seed points, gates, rooms, AI areas, volumes, crowds, map space configs, UI controls, scatters and voxel spaces.

Hitman: Absolution's engine is older, so its build has a scene export of its own. It sends the scene's geometry entities (the runtime resource IDs of their PRIMs, which NavKit reads the PRIMs from the game's install by, their names, rooms and world transforms), its rooms with their volumes, its gates, its lights, its crowds with the volumes that shape them, and its pathfinding boxes: those that include or exclude collision, and the regions with their masks (ERegionMask), which SetPathRegionCost entities change the path cost of, in the same format, of the sections of the mission that are loaded. Which meshes have collision is read from their static physics aspects; when none is found, it sends all of them. Absolution has no pathfinding seed points, so the mod sends the place where 47 started the mission as the scene's seed point, and NavKit keeps the parts of the navmesh he can walk to from there. The other sections are empty.

## Installation Instructions

### HITMAN 3

1. Download the latest version of [ZHMModSDK](https://github.com/OrfeasZ/ZHMModSDK) and install it.
2. Download `NavKitSDKMod-Release.zip` from the [release](https://github.com/glacier-modding/NavKitSDKMod/releases) that your NavKit version names (NavKit tells you when it needs a newer one), and copy `NavKitSDKMod.dll` from it it to the ZHMModSDK `mods` folder (e.g. `C:\Games\HITMAN 3\Retail\mods`).
3. Run the game and once in the main menu, press the `~` key (`^` on QWERTZ layouts) and enable `NavKitSDKMod` from the menu at the top of the screen (you may need to restart your game afterwards).
4. Load a mission, then use **Extract from game** in NavKit.

The Editor mod is not needed. Both mods can be enabled at once.

### 007 First Light and Hitman: Absolution

Install the game's mod SDK, then copy `NavKitSDKMod.dll` from the game's release zip to that SDK's `mods` folder and enable it in the SDK's menu. NavKit tells the games apart by the `game` the mod reports.

The Absolution build learns the names of the scene's entities as their blueprints load, so enable it before loading the mission. Entities of blueprints loaded before it are named by their index.

To start a story mission without going through the menu, set `auto_load_scene` in the `[general]` section of the mod's settings file, `mods\NavKitSDKMod.ini` in the game's folder, to the mission's scene, such as `assembly:/scenes/l01/l01_main.entity`. The mod starts it from its first checkpoint once the main menu is up.

## Protocol

The mod runs a WebSocket server on `ws://127.0.0.1:62858` (62858 is a phoneword for NAVKT). Messages are JSON objects with a `type`:

| Message | Reply |
|---------|-------|
| `{"type":"hello","identifier":"NavKit"}` | `{"type":"welcome","version":"v1.0.0","game":"HM3"}` |
| `{"type":"sendNavKitScene","onlyCollidable":true}` | `Rebuilding tree.`, then the scene JSON in parts, then `Done sending entities.` |
| `{"type":"rebuildEntityTree"}` | `{"type":"entityTreeRebuilt"}` |
| `{"type":"getHitmanEntity"}` | `{"type":"hitmanEntity","entity":{...}}`, or an `error` when no mission is running |
| `{"type":"getMissionParts"}` | `{"type":"missionParts","scene":"assembly:/...","currentPart":0,"started":true,"parts":[...]}`; Hitman: Absolution only |
| `{"type":"startMissionPart","part":1}` | None, or an `error`; Hitman: Absolution only |

`game` is `HM3` (HITMAN 3), `KNT` (007 First Light) or `HMA` (Hitman: Absolution). The scene JSON has the same `game`. The mod also sends `sceneLoading` and `sceneClearing` events to every connected client. With `onlyCollidable` set to `false`, the scene also has the meshes without collision. With `markCollision` set to `true`, it has them whatever `onlyCollidable` says, and, as Hitman: Absolution has no ALOCs, each mesh of its scenes says whether it has collision (`hasCollision`); one that the game doesn't draw has `visible` set to `false`. With `onlyCollidable` set to `false`, or `markCollision` to `true`, the scenes of HITMAN 3 and 007 First Light have `decorations`: the visible meshes that the game leaves out of the navmesh, such as lamps, and First Light's meshes that break into pieces, such as glass walls. Its `lights` are the scene's `ZLightEntity`s, each with its world `transform` and all its `properties`, which NavKit lights the scene with. Its `terrains` are 007 First Light's `ZTerrainEntity`s, the landscapes that are no meshes, each with its world `transform`, the TDAT that lists the resources with its heights (`terrainData`), its size in chunks (`chunksX` and `chunksY`), and the metres between its points as drawn and for collision (`pointDistance` and `collisionPointDistance`).

Hitman: Absolution loads a mission in parts, each around one of its checkpoints. `getMissionParts` lists them, each with its `part` number and `name`, the `sections` of the mission that it loads, and, as `seedPoints`, points spread over it that 47 can stand at. `startMissionPart` starts the running mission over at one of them. It has loaded, and `parts` is there, once `getMissionParts` has `started` set to `true` and the part as `currentPart`; starting another one before that is an error. In an Absolution scene each mesh has its place in the scene's entity tree (`treeIndex`), which is the same whichever part is loaded, so that a mesh of two parts can be told to be one. Absolution stops while another window is in front, so the mod keeps it running while a client is connected and until the mission of `auto_load_scene` has started.

## Building

### 1. Clone this repository locally with all submodules.

You can either use `git clone --recurse-submodules` or run `git submodule update --init --recursive` after cloning.

### 2. Install Visual Studio (any edition).

Make sure you install the C++ and game development workloads.

### 3. Open the project in your IDE of choice.

See instructions for [Visual Studio](https://github.com/OrfeasZ/ZHMModSDK/wiki/Setting-up-Visual-Studio-for-development) or [CLion](https://github.com/OrfeasZ/ZHMModSDK/wiki/Setting-up-CLion-for-development).

To build against a local copy of ZHMModSDK, set `ZHMMODSDK_DIR` in your `CMakeUserPresets.json`, as described in [Developing a mod with a local version of the SDK](https://github.com/OrfeasZ/ZHMModSDK/wiki/Developing-a-mod-with-a-local-version-of-the-SDK).

### 4. Pick the game.

The `NAVKIT_GAME` CMake option picks the game: `HM3` (the default), `KNT` or `HMA`. Each game has presets:

| Game | Presets | SDK |
|------|---------|-----|
| HITMAN 3 | `x64-Debug`, `x64-Release` | Downloaded by CMake. |
| 007 First Light | `x64-Debug-FirstLight`, `x64-Release-FirstLight` | Only its headers are used. CMake downloads [ZKntSDK](https://github.com/OrfeasZ/ZKntSDK) at the commit `ZKNTSDK_COMMIT` in `CMakeLists.txt`. Set `ZKNTSDK_DIR` to use a local checkout instead. |
| Hitman: Absolution | `x86-Debug-Absolution`, `x86-Release-Absolution` | Builds against the SDK's development package, `DevPkg-HitmanAbsolutionSDK`, with its headers and import library. CMake downloads it from the [HitmanAbsolutionSDK](https://github.com/pavledev/HitmanAbsolutionSDK) release `HMASDK_VER` names in `CMakeLists.txt`. To build against a local copy instead, set `HMASDK_DIR` to an extracted `DevPkg-HitmanAbsolutionSDK`. |

Hitman: Absolution is 32-bit, so build its presets from an x86 Visual Studio developer prompt. Set `GAME_INSTALL_PATH` to the game's folder to install the mod to its `mods` folder.

## Commits and releases

This repository uses [conventional commits](https://www.conventionalcommits.org/), the same as NavKit. Start each commit subject with a type, such as `feat: Add X`, `fix: Y` or `chore: Z`.

When a `feat:` or `fix:` commit is pushed to `master`, the release workflow works out the next version from the commits since the last release (`feat!:` for a breaking change, `feat:` for a minor version, `fix:` for a patch), updates the version in `CMakeLists.txt` with a `chore: release vX.Y.Z` commit, and publishes a GitHub release with `NavKitSDKMod-Release.zip` and `NavKitSDKMod-Debug.zip` for HITMAN 3, `NavKitSDKMod-FirstLight.zip` and `NavKitSDKMod-Absolution.zip`. The mod reports its version in the `welcome` message.

NavKit pins the NavKitSDKMod version it works with. After releasing a version of the mod that NavKit needs, update the pinned version in NavKit as well.

### Commit message hook

To check commit subjects locally, run this from the project root:

```bat
git config core.hooksPath scripts
```

Git then runs `scripts/commit-msg` for every commit, and refuses a subject that is not a conventional commit.
