# NavKitSDKMod

NavKitSDKMod is a [ZHMModSDK](https://github.com/OrfeasZ/ZHMModSDK) mod for HITMAN 3 that sends the loaded scene to [NavKit](https://github.com/glacier-modding/NavKit).

NavKit uses the scene to build navmeshes (NAVP), AI reasoning grids (AIRG), crowd maps, maps and scatter data. The mod sends the meshes of the scene with their collision, materials and rooms, and the pathfinding boxes and seed points, gates, rooms, AI areas, volumes, crowds, map space configs, UI controls, scatters and voxel spaces.

## Installation Instructions

1. Download the latest version of [ZHMModSDK](https://github.com/OrfeasZ/ZHMModSDK) and install it.
2. Download `NavKitSDKMod-Release.zip` from the [release](https://github.com/glacier-modding/NavKitSDKMod/releases) that your NavKit version names (NavKit tells you when it needs a newer one), and copy `NavKitSDKMod.dll` from it it to the ZHMModSDK `mods` folder (e.g. `C:\Games\HITMAN 3\Retail\mods`).
3. Run the game and once in the main menu, press the `~` key (`^` on QWERTZ layouts) and enable `NavKitSDKMod` from the menu at the top of the screen (you may need to restart your game afterwards).
4. Load a mission, then use **Extract from game** in NavKit.

The Editor mod is not needed. Both mods can be enabled at once.

## Protocol

The mod runs a WebSocket server on `ws://127.0.0.1:62858` (62858 is a phoneword for NAVKT). Messages are JSON objects with a `type`:

| Message | Reply |
|---------|-------|
| `{"type":"hello","identifier":"NavKit"}` | `{"type":"welcome","version":"v1.0.0"}` |
| `{"type":"sendNavKitScene","onlyCollidable":true}` | `Rebuilding tree.`, then the scene JSON in parts, then `Done sending entities.` |
| `{"type":"rebuildEntityTree"}` | `{"type":"entityTreeRebuilt"}` |
| `{"type":"getHitmanEntity"}` | `{"type":"hitmanEntity","entity":{...}}`, or an `error` when no mission is running |

The mod also sends `sceneLoading` and `sceneClearing` events to every connected client. With `onlyCollidable` set to `false`, the scene also has the meshes without collision.

## Building

### 1. Clone this repository locally with all submodules.

You can either use `git clone --recurse-submodules` or run `git submodule update --init --recursive` after cloning.

### 2. Install Visual Studio (any edition).

Make sure you install the C++ and game development workloads.

### 3. Open the project in your IDE of choice.

See instructions for [Visual Studio](https://github.com/OrfeasZ/ZHMModSDK/wiki/Setting-up-Visual-Studio-for-development) or [CLion](https://github.com/OrfeasZ/ZHMModSDK/wiki/Setting-up-CLion-for-development).

To build against a local copy of ZHMModSDK, set `ZHMMODSDK_DIR` in your `CMakeUserPresets.json`, as described in [Developing a mod with a local version of the SDK](https://github.com/OrfeasZ/ZHMModSDK/wiki/Developing-a-mod-with-a-local-version-of-the-SDK).

## Commits and releases

This repository uses [conventional commits](https://www.conventionalcommits.org/), the same as NavKit. Start each commit subject with a type, such as `feat: Add X`, `fix: Y` or `chore: Z`.

When a `feat:` or `fix:` commit is pushed to `master`, the release workflow works out the next version from the commits since the last release (`feat!:` for a breaking change, `feat:` for a minor version, `fix:` for a patch), updates the version in `CMakeLists.txt` with a `chore: release vX.Y.Z` commit, and publishes a GitHub release with `NavKitSDKMod-Release.zip` and `NavKitSDKMod-Debug.zip`. The mod reports its version in the `welcome` message.

NavKit pins the NavKitSDKMod version it works with. After releasing a version of the mod that NavKit needs, update the pinned version in NavKit as well.

### Commit message hook

To check commit subjects locally, run this from the project root:

```bat
git config core.hooksPath scripts
```

Git then runs `scripts/commit-msg` for every commit, and refuses a subject that is not a conventional commit.
