# UnrealToolkit

The Unreal Engine game platform's message bridge for codewrx: a UE 5.9 plugin that lets a game packaged for the web (Wasm)
talk to the page that embeds it — the UnrealTemplate starter's React chrome and overlays — with the same message contract
the BabylonJS, three.js and Unity WebGL game platforms use.

- `Plugins/UnrealToolkit` — the plugin (runtime module `UnrealToolkit`).
- `TestProject` — a small C++ project with three test levels and an echo actor, used to test and package the bridge.

## What it does

- **One contract.** Every message is the toolkit EventBus envelope `{ source: "eventbus", message, data?, binary?,
  requestId?, replyTo? }` (`src/messaging/protocol.ts` in the web templates). Payloads are JSON values; bytes travel
  beside them as a transferred `ArrayBuffer`, never as text.
- **Fast and non-blocking.** Everything the game posts in one frame is serialized once to UTF-8 at the end of the frame
  and handed to the browser's main thread in one asynchronous call; the game thread never waits. Inbound messages go
  through a lock-free queue the game thread drains at the start of each frame, and only the subscribers of that message
  name are called.
- **Safe by default.** The game posts only to its parent page, with the origin pinned by the handshake. Messages whose
  `event.source` is not the parent, or whose origin is not allowed, are dropped before anything is copied into the game.
  The page can never call a Blueprint function by name — it can only post messages the game subscribed to.
- **Scenes without a reload.** The host posts `bridge:open-level` `{ level }`; the plugin opens it (only levels in the
  cooked map list) and posts `bridge:level-changed` `{ level }` after every map load. The bus and every subscription the
  game instance made survive the change.
- **Works in the editor.** Outside the web build a loopback runs: posts are logged, and
  `WebMessageBus.Inject <MessageName> <json>` delivers an inbound message, so Blueprints are testable in Play In Editor.

## Install the plugin

1. Copy `Plugins/UnrealToolkit` from this repository (https://github.com/codewrxai/UnrealToolkit) into your project's `Plugins/` folder (or point
   the `.uproject` at a folder that holds it with `"AdditionalPluginDirectories": ["<path>"]`, as `TestProject` does):

   ```bash
   git clone --depth 1 https://github.com/codewrxai/UnrealToolkit.git
   cp -R UnrealToolkit/Plugins/UnrealToolkit <YourProject>/Plugins/
   ```
2. Enable it in the `.uproject` (`{ "Name": "UnrealToolkit", "Enabled": true }`) and regenerate project files.
3. C++ modules that use it add `"UnrealToolkit"` to their dependencies.

## Blueprint nodes

Get the bus with **Get Game Instance Subsystem → Web Message Bus** (C++: `UWebMessageBus::Get(WorldContextObject)`).

| Node | Purpose |
|---|---|
| `Post Message (MessageName, Data)` | Post any value |
| `Post Text` / `Post Number` / `Post Boolean` | Post one typed value without building a JSON value |
| `Post Struct (MessageName, Struct)` | Post any Blueprint or C++ struct (wildcard pin) as a JSON object |
| `Post Bytes (MessageName, Data, Bytes)` | Post binary beside the data |
| `Subscribe (MessageName, Handler)` → `Web Message Subscription` / `Unsubscribe` | Per-name subscription |
| `Reply (Request, Data)` | Answer a request from the host (a message whose `Request Id` is set) |
| `Request Message` (latent: `On Reply`, `On Timeout`) | Ask the host and wait for the answer |
| `Is Host Connected` (pure), `On Host Connected` (event) | Handshake state |
| `Set Pointer Lock Wanted (bWanted)` | Let the page take or release the pointer, for in-game menus |

Values (`Web Message Value`): `Make Web Message Text / Number / Boolean / Array / Object`, `Parse Web Message JSON`, and
the pure readers `As Text`, `As Number`, `As Boolean`, `Is Null`, `Get Field`, `Get Element`, `Get Length`,
`To JSON String` and `To Struct` (wildcard pin). A received `Web Message` holds `Message Name`, `Data`, `Bytes`,
`Request Id` and `Reply To`.

**Web Message Listener** component: set `Message Name` and bind `On Message`. It subscribes on BeginPlay and unsubscribes on
EndPlay, so it re-subscribes by itself when a level change spawns its actor again.

C++ extras: `SubscribeNative`, `PostStructValue<TStruct>`, `SendRequest` / `CancelRequest`.

## Settings

**Project Settings → Plugins → Web Message Bus** (`DefaultGame.ini`, `[/Script/UnrealToolkit.WebMessageBusSettings]`):

| Setting | Default | Meaning |
|---|---|---|
| `AllowedOrigins` | empty | Origins of the pages allowed to embed the game, e.g. `+AllowedOrigins="http://localhost:5173"`. Empty: only the game page's own origin. `*` allows any page and is refused in Shipping builds. An origin is `scheme://host[:port]`, no path. |
| `RequestTimeoutSeconds` | 5 | How long `Request Message` waits before `On Timeout` |
| `bForwardLoadEvents` | true | Forward the page's `ue-progress` as `OnLoadProgress { progress: 0..100 }`, `ue-ready` as `OnLoadComplete`, and `ue-exit` / `ue-error` as `bridge:exit { code, message }` |
| `bHandleOpenLevelRequests` | true | Open levels on `bridge:open-level` and post `bridge:level-changed` |

## Bridge messages

| Message | Direction | Data |
|---|---|---|
| `bridge:ready` | game → host | `{ protocol: 1 }`, once, when the page shim is listening |
| `bridge:hello` | host → game | `{ protocol: 1 }`; pins the host's origin, then queued posts flush |
| `OnLoadProgress` / `OnLoadComplete` | game → host | `{ progress }` / none |
| `bridge:exit` | game → host | `{ code, message }` |
| `bridge:pointer-lock` | host → game | `{ wanted }`; the shim gates the page hook `Module.ueWebPage` with it: `wanted` reads "the game wants the mouse captured and the host allows it", and `false` releases the lock without the engine treating it as Escape |
| `bridge:open-level` | host → game | `{ level }`, e.g. `"/Game/Maps/Lvl_Test02"`; a request (`requestId`) is answered with `{ level, accepted }` |
| `bridge:level-changed` | game → host | `{ level }`, after every map load |
| `debug:stats` (request) | host → game | Development builds only: answered with `{ frameTimeMilliseconds, drawCalls, primitivesDrawn }` |

## Multi-scene games

A scene URL on this game platform is the export's `index.html` plus the start level: `…/index.html?args=/Game/Maps/Lvl_Test03`.
Within one export the host changes level without reloading the frame by posting `bridge:open-level`.

1. List every level the game may open in `MapsToCook` (`DefaultGame.ini`, `[/Script/UnrealEd.ProjectPackagingSettings]`).
   The bridge refuses any level that is not listed (or not packaged).
2. To download levels on demand, split them into chunks with Primary Asset Labels and `bGenerateChunks=True`: chunk 0 is
   the start-up download, higher chunks are "late" on the Wasm platform (downloaded after the game is ready).
   `TestProject/Scripts/build_test_levels.py` shows the setup.

## The editor loopback

In Play In Editor, `-game` runs and desktop builds, the bridge runs as a loopback host: posts are written to the log
(`LogUnrealToolkit: Posted …`), the handshake is answered at once, and inbound messages come from the console:

```
WebMessageBus.Inject test:echo {"value":1}
WebMessageBus.Inject bridge:open-level {"level":"/Game/Maps/Lvl_Test02"}
```

On a command line, `-ExecCmds` turns single quotes into double quotes:
`-ExecCmds="WebMessageBus.Inject test:echo {'value':1}"`.

## The intro shell (optional)

`Plugins/UnrealToolkit/Resources/Wasm/shell/unreal-toolkit-shell.js` registers with the Wasm page's intro-shell slot,
hides the page's own loader, draws nothing and posts the page's download and start-up progress to the host as
`OnLoadProgress`, so the host's splash is the only splash. The bridge shim takes over from the engine's own events once
the game starts. When the page lifts its own cover (the shell's `handoff`, after ready, the pipeline hold and the first
drawn frame) the shell dispatches `unreal-toolkit:cover-lifting`, and the shim posts `OnLoadComplete` then rather than
at `ue-ready`, so the host's splash lifts onto the drawn game, never onto the page's cover. Without the shell,
`OnLoadComplete` follows `ue-ready`. To use it, copy it to `<Project>/Build/Wasm/Template/shell/` and set in
`Platforms/Wasm/Config/WasmEngine.ini`:

```ini
[/Script/WasmTargetPlatform.WasmTargetSettings]
IntroShellScript=shell/unreal-toolkit-shell.js
```

## Building levels headless

`Tools/build-level.sh` builds or edits a level from a JSON scene file in a headless editor (no window, no GPU, about
15 seconds): meshes, colour materials, sun, sky light, fog, point and spot lights, camera, player start and any actor
class, in `replace` or `edit` mode, and lists the level in `MapsToCook`. `Tools/build_level.py` documents the scene file.

```
sh UnrealToolkit/Tools/build-level.sh <abs>/scene.json [<abs>/<Project>.uproject]   # default: the test project
```

Then package and open `index.html?args=/Game/<path-to-level>`. The project's editor modules must be compiled first.

## Packaging for the web

The engine's Wasm platform (`Engine/Platforms/Wasm/Docs/GettingStarted.md`) packages a C++ project. Two scripts hold
the commands for the test project (emscripten 6.0.10 at `~/emsdk`; check it with
`Engine/Build/BatchFiles/RunUAT.sh Turnkey -command=VerifySdk -platform=Wasm`):

```
sh UnrealToolkit/Tools/package-wasm.sh              # Development BuildCookRun into UnrealToolkit/Export/Wasm (about 4 minutes cold)
sh UnrealToolkit/Tools/package-wasm.sh -skipcook    # code or config change only: rebuild and restage, no cook
sh UnrealToolkit/Tools/serve-export.sh              # the export's own serve.py on http://localhost:8900 (COOP, COEP, CORP)
```

`package-wasm.sh` runs `RunUAT.sh BuildCookRun -platform=Wasm -clientconfig=Development -build -cook -stage -pak -iostore
-package -archive -archivedirectory=UnrealToolkit/Export/Wasm` (the engine puts `serve.py` and the play launchers in
`UnrealToolkit/Export`, beside the `Wasm` folder). `serve-export.sh` also writes one JSON line per response to
`UnrealToolkit/Export/serve-log.jsonl`, which the live bridge test reads. UnrealTemplate plays the export with
`npx vite --mode testproject` (its `.env.testproject` lists the three test levels on port 8900); the page origins that
embed it must be in `AllowedOrigins` (the test project allows `http://localhost:5312` and `http://localhost:5322`).

An embedding page must be cross-origin isolated too, give the iframe `allow="cross-origin-isolated"`, and the game's
files need `Cross-Origin-Resource-Policy: cross-origin` (`Docs/Deploy.md`).

## The test project

- Levels: `/Game/Maps/Lvl_Test01` (start-up: a floor, a sun, the echo actor and one cube mesh placed 225 times as
  separate actors), `/Game/Maps/Lvl_Test02` (sunset, a ring of spheres) and `/Game/Maps/Lvl_Test03` (blue light and fog,
  a cone tower). Chunk 0 is level 1 and what it shares; chunks 1 and 2 are levels 2 and 3.
- `AWebMessageEchoActor` (in every level): `test:echo` is posted back with the same data and bytes (a request is answered
  with `Reply` instead); `demo:ping` is answered with `{ pong: true }`; `test:burst { count }` posts `count` messages
  named `test:burst-item` `{ index, count }` in one frame.

Build and test it headless (from the workspace root, with `UE=/Volumes/External/UnrealEngine/UE_5.9`):

```
$UE/Engine/Build/BatchFiles/Mac/Build.sh TestProjectEditor Mac Development -Project=$PWD/UnrealToolkit/TestProject/TestProject.uproject -WaitMutex
$UE/Engine/Binaries/Mac/UnrealEditor-Cmd $PWD/UnrealToolkit/TestProject/TestProject.uproject -run=pythonscript \
    -script=$PWD/UnrealToolkit/TestProject/Scripts/build_test_levels.py -EnablePlugins=PythonScriptPlugin,EditorScriptingUtilities -unattended -nosplash -nullrhi
$UE/Engine/Binaries/Mac/UnrealEditor-Cmd $PWD/UnrealToolkit/TestProject/TestProject.uproject \
    -ExecCmds="Automation RunTests UnrealToolkit; Quit" -nullrhi -unattended -nosplash -ReportExportPath=<folder>
```
