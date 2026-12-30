# PyBridgeMod

A UE4SS C++ mod that exposes a local TCP/JSON bridge on `127.0.0.1:9000` so external Python scripts can drive UE4SS reflection calls safely on the game thread.

## Files
- `dllmain.cpp` — UE4SS mod entry point, ImGui status tab (**Py Bridge**), game-thread request queue, and command handlers
- `TcpBridge.hpp` / `TcpBridge.cpp` — Winsock2 line-delimited JSON TCP server
- `JsonMini.hpp` — minimal JSON parser/serializer
- `ue4ss_bridge.py` — Python client (`UE4SSBridge`)
- `example_template.py` — runnable starter script showing all commands
- `mcp_server.py` — zero-dependency MCP stdio server wrapping all bridge commands
- `build.bat` / `build.ps1` — builds and installs the DLL to UE4SS `Mods/PyBridgeMod/dlls/main.dll`
- `push_github.bat` / `push_github.ps1` — syncs updated source files to GitHub (`sewn-404/PyBridgeMod`)

## Build & Install
Requires Visual Studio with MSVC x64 tools and `RE-UE4SS` next to `PyBridgeMod` (or set `UE4SS_SOURCE`).

Pass the path to your game's `UE4SS.dll` (or set the `UE4SS_DLL` environment variable):
```bat
build.bat "C:\Path\To\Game\Binaries\Win64\ue4ss\UE4SS.dll"
```

Output:
```
<GAME_DIR>\Binaries\Win64\ue4ss\Mods\PyBridgeMod\dlls\main.dll
```
An `enabled.txt` file is created automatically.

## Quick Start
1. Launch SAOFB with UE4SS and load into a map (the **Py Bridge** tab shows `listening on 127.0.0.1:9000`).
2. Run the template script:
   ```powershell
   python example_template.py
   ```

## Protocol
Each request is a single newline-terminated JSON object:
```json
{"cmd": "<command>", "args": { ... }}
```
Each response is:
```json
{"ok": true, "data": ...}
```
or on error:
```json
{"ok": false, "error": "..."}
```

## Available Commands
| Command | Args | Returns |
| :--- | :--- | :--- |
| `ping` | *(none)* | `"pong"` |
| `find_object` | `path` | `{ "handle": "0x...", "full_name": "..." }` |
| `find_first_of` | `class_name` | `{ "handle": "0x...", "full_name": "..." }` |
| `find_all_of` | `class_name` | list of `{ "handle": "0x...", "full_name": "..." }` |
| `get_property` | `object`, `name` | scalar value |
| `set_property` | `object`, `name`, `value` | `null` |
| `call_function` | `object`, `function`, `params` (dict) | dict of post-call parameter values + `ReturnValue` |
| `get_datatable_row` | `table`, `row_name` | dict of row struct fields |
| `get_datatable_rows` | `table` | dict mapping row names to row field dicts |
| `construct_object` | `class_path`, `outer` *(optional)* | `{ "handle": "0x...", "full_name": "..." }` |
| `spawn_actor` | `class_path`, `location` *(optional `{X,Y,Z}`)*, `rotation` *(optional `{Pitch,Yaw,Roll}`)*, `world` *(optional)* | `{ "handle": "0x...", "full_name": "..." }` |
| `register_hook` | `function` *(exact name, substring, or `"*"`)* | active filter count |
| `unregister_hook` | `function` *(filter or `"*"` to clear all)* | remaining filter count |
| `poll_events` | `clear` *(bool, default `true`)* | list of `{ "seq", "function", "object", "object_name" }` |
| `get_module_base` | `module` *(optional, empty = game EXE)* | `"0x..."` base address |
| `read_memory` | `address`, `size` *(1..4096)* | uppercase hex string (`"48 89 ..."`) |
| `write_memory` | `address`, `hex_bytes` | bytes written |

## Supported Property Types
- `bool` (`FBoolProperty`)
- `uint8` (`FByteProperty`)
- `int32` (`FIntProperty`)
- `float` (`FFloatProperty`)
- `double` (`FDoubleProperty`)
- `FString` (`FStrProperty`)
- `FName` (`FNameProperty`)
- `UObject*` (`FObjectProperty`, encoded as `"0x..."` handle strings)
- `FStructProperty` (recursive JSON object — e.g., `FVector`, `FRotator`, or any reflected struct)
- `TArray` (`FArrayProperty` — read and write as JSON array)
- `TMap` (`FMapProperty` — read as list of `{"key": ..., "value": ...}` entries)

## Python Example
```python
from ue4ss_bridge import UE4SSBridge

bridge = UE4SSBridge()
bridge.connect()
try:
    print(bridge.ping())
    pc = bridge.find_first_of("PlayerController")
    print(pc["full_name"], pc["handle"])
finally:
    bridge.close()
```

## MCP Server
`mcp_server.py` is a zero-dependency stdio MCP server wrapping all `PyBridgeMod` commands (`ue4ss_ping`, `ue4ss_find_object`, `ue4ss_find_first_of`, `ue4ss_find_all_of`, `ue4ss_get_property`, `ue4ss_set_property`, `ue4ss_call_function`, `ue4ss_get_datatable_row`, `ue4ss_get_datatable_rows`, `ue4ss_construct_object`, `ue4ss_spawn_actor`, `ue4ss_register_hook`, `ue4ss_unregister_hook`, `ue4ss_poll_events`, `ue4ss_get_module_base`, `ue4ss_read_memory`, `ue4ss_write_memory`).

Add it to your MCP client config:
```json
{
  "mcpServers": {
    "saofb-pybridge": {
      "command": "python",
      "args": ["<PATH_TO_PYBRIDGEMOD>\\mcp_server.py"]
    }
  }
}
```

## Syncing to GitHub
Run `push_github.bat` to upload all source files in this folder to `https://github.com/sewn-404/PyBridgeMod` (skips `build/` and compiled binaries automatically).

## Notes & Limitations
- **Handles are raw `UObject*` pointers:** use them immediately within a short `find -> get/set/call` flow. Do not cache them across map loads or garbage collection.
- **Game-thread execution:** requests are queued by the TCP thread and drained by an `AActor::Tick` pre-callback, so the game must be ticking in a loaded map to process commands.
- **Hook event buffer:** `poll_events` reads from a 500-entry ring buffer populated by `ProcessEvent` post-callbacks.
