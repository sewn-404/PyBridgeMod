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
Run `build.bat` (requires Visual Studio with MSVC x64 tools and `RE-UE4SS` next to `PyBridgeMod`).

Output:
```
E:\SteamLibrary\steamapps\common\SWORD ART ONLINE FATAL BULLET\SAOFB\Binaries\Win64\ue4ss\Mods\PyBridgeMod\dlls\main.dll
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

## Supported Property Types
- `bool` (`FBoolProperty`)
- `int32` (`FIntProperty`)
- `float` (`FFloatProperty`)
- `double` (`FDoubleProperty`)
- `FString` (`FStrProperty`)
- `FName` (`FNameProperty`)
- `UObject*` (`FObjectProperty`, encoded as `"0x..."` handle strings)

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
`mcp_server.py` is a zero-dependency stdio MCP server wrapping all `PyBridgeMod` commands (`ue4ss_ping`, `ue4ss_find_object`, `ue4ss_find_first_of`, `ue4ss_find_all_of`, `ue4ss_get_property`, `ue4ss_set_property`, `ue4ss_call_function`).

Add it to your MCP client config:
```json
{
  "mcpServers": {
    "saofb-pybridge": {
      "command": "python",
      "args": ["G:\\SAOFB_ModMenu\\None_Ue_Project_stuff\\Dll_mods\\PyBridgeMod\\mcp_server.py"]
    }
  }
}
```

## Syncing to GitHub
Run `push_github.bat` to upload all source files in this folder to `https://github.com/sewn-404/PyBridgeMod` (skips `build/` and compiled binaries automatically).

## Notes & Limitations
- **Handles are raw `UObject*` pointers:** use them immediately within a short `find -> get/set/call` flow. Do not cache them across map loads or garbage collection.
- **Game-thread execution:** requests are queued by the TCP thread and drained by an `AActor::Tick` pre-callback, so the game must be ticking in a loaded map to process commands.
- **Not yet exposed:** hooks/event streaming, structs/containers (`FVector`, `TArray`, `TMap`, `UDataTable`), `spawn_actor`/`construct_object`, and raw memory patching.
