"""Minimal zero-dependency MCP (Model Context Protocol) stdio server for PyBridgeMod.

Wraps UE4SSBridge (127.0.0.1:9000) so MCP clients (Antigravity, Claude Desktop,
Cursor, etc.) can call SAOFB reflection commands directly.

Example MCP config entry:
{
  "mcpServers": {
    "saofb-pybridge": {
      "command": "python",
      "args": ["G:\\\\SAOFB_ModMenu\\\\None_Ue_Project_stuff\\\\Dll_mods\\\\PyBridgeMod\\\\mcp_server.py"]
    }
  }
}
"""

import json
import sys
import traceback

from ue4ss_bridge import UE4SSBridge

PROTOCOL_VERSION = "2024-11-05"

TOOLS = [
    {
        "name": "ue4ss_ping",
        "description": "Check whether PyBridgeMod is reachable on 127.0.0.1:9000.",
        "inputSchema": {"type": "object", "properties": {}, "additionalProperties": False},
    },
    {
        "name": "ue4ss_find_object",
        "description": "Find a UObject by its full Unreal path (e.g. /Script/VOS_Product.Default__VGBlueprintLibrary).",
        "inputSchema": {
            "type": "object",
            "properties": {"path": {"type": "string", "description": "Full Unreal object path."}},
            "required": ["path"],
            "additionalProperties": False,
        },
    },
    {
        "name": "ue4ss_find_first_of",
        "description": "Find the first live UObject instance of a class by short name (e.g. PlayerController).",
        "inputSchema": {
            "type": "object",
            "properties": {"class_name": {"type": "string", "description": "Short Unreal class name."}},
            "required": ["class_name"],
            "additionalProperties": False,
        },
    },
    {
        "name": "ue4ss_find_all_of",
        "description": "Find all live UObject instances of a class by short name.",
        "inputSchema": {
            "type": "object",
            "properties": {"class_name": {"type": "string", "description": "Short Unreal class name."}},
            "required": ["class_name"],
            "additionalProperties": False,
        },
    },
    {
        "name": "ue4ss_get_property",
        "description": "Read a scalar property (bool, int32, float, double, FString, FName, UObject*) on a UObject handle.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "object": {"type": "string", "description": "Handle returned by find_object/find_first_of/find_all_of."},
                "name": {"type": "string", "description": "Property name."},
            },
            "required": ["object", "name"],
            "additionalProperties": False,
        },
    },
    {
        "name": "ue4ss_set_property",
        "description": "Write a scalar property (bool, int32, float, double, FString, FName, UObject*) on a UObject handle.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "object": {"type": "string", "description": "Handle returned by find_object/find_first_of/find_all_of."},
                "name": {"type": "string", "description": "Property name."},
                "value": {"description": "New value matching the property type."},
            },
            "required": ["object", "name", "value"],
            "additionalProperties": False,
        },
    },
    {
        "name": "ue4ss_call_function",
        "description": "Call a UFunction via ProcessEvent on a UObject handle and return post-call params + ReturnValue.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "object": {"type": "string", "description": "Target UObject handle."},
                "function": {"type": "string", "description": "UFunction name."},
                "params": {"type": "object", "description": "Optional dictionary of input parameters.", "default": {}},
            },
            "required": ["object", "function"],
            "additionalProperties": False,
        },
    },
    {
        "name": "ue4ss_get_datatable_row",
        "description": "Read a single row from a UDataTable handle by row name.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "table": {"type": "string", "description": "UDataTable handle."},
                "row_name": {"type": "string", "description": "Row FName."},
            },
            "required": ["table", "row_name"],
            "additionalProperties": False,
        },
    },
    {
        "name": "ue4ss_get_datatable_rows",
        "description": "Read all rows from a UDataTable handle as a dict keyed by row name.",
        "inputSchema": {
            "type": "object",
            "properties": {"table": {"type": "string", "description": "UDataTable handle."}},
            "required": ["table"],
            "additionalProperties": False,
        },
    },
    {
        "name": "ue4ss_construct_object",
        "description": "Construct a UObject from a UClass path via StaticConstructObject.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "class_path": {"type": "string", "description": "Full UClass path."},
                "outer": {"type": "string", "description": "Optional Outer handle (defaults to GameInstance).", "default": ""},
            },
            "required": ["class_path"],
            "additionalProperties": False,
        },
    },
    {
        "name": "ue4ss_spawn_actor",
        "description": "Spawn an AActor in UWorld from a UClass path.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "class_path": {"type": "string", "description": "Full Actor UClass path."},
                "location": {"type": "object", "description": "Optional {X, Y, Z}."},
                "rotation": {"type": "object", "description": "Optional {Pitch, Yaw, Roll}."},
                "world": {"type": "string", "description": "Optional UWorld handle.", "default": ""},
            },
            "required": ["class_path"],
            "additionalProperties": False,
        },
    },
    {
        "name": "ue4ss_register_hook",
        "description": "Subscribe to ProcessEvent calls matching a function name, substring, or '*' for all.",
        "inputSchema": {
            "type": "object",
            "properties": {"function": {"type": "string", "description": "Function name, substring, or '*'."}},
            "required": ["function"],
            "additionalProperties": False,
        },
    },
    {
        "name": "ue4ss_unregister_hook",
        "description": "Remove a ProcessEvent hook filter (or '*' to clear all).",
        "inputSchema": {
            "type": "object",
            "properties": {"function": {"type": "string", "description": "Filter to remove, or '*'.", "default": "*"}},
            "additionalProperties": False,
        },
    },
    {
        "name": "ue4ss_poll_events",
        "description": "Fetch recorded ProcessEvent hook events from the ring buffer.",
        "inputSchema": {
            "type": "object",
            "properties": {"clear": {"type": "boolean", "description": "Clear buffer after reading.", "default": True}},
            "additionalProperties": False,
        },
    },
    {
        "name": "ue4ss_get_module_base",
        "description": "Get the base address of the game EXE (or a named DLL) in memory.",
        "inputSchema": {
            "type": "object",
            "properties": {"module": {"type": "string", "description": "Optional module name (empty = main EXE).", "default": ""}},
            "additionalProperties": False,
        },
    },
    {
        "name": "ue4ss_read_memory",
        "description": "Read raw bytes (1..4096) from a process memory address.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "address": {"type": "string", "description": "Hex address (e.g. 0x14040063F)."},
                "size": {"type": "integer", "description": "Byte count (1..4096)."},
            },
            "required": ["address", "size"],
            "additionalProperties": False,
        },
    },
    {
        "name": "ue4ss_write_memory",
        "description": "Write raw hex bytes to a process memory address using VirtualProtect + FlushInstructionCache.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "address": {"type": "string", "description": "Hex address (e.g. 0x14040063F)."},
                "hex_bytes": {"type": "string", "description": "Hex bytes (e.g. '90 01 00 00')."},
            },
            "required": ["address", "hex_bytes"],
            "additionalProperties": False,
        },
    },
]


def _run_bridge_tool(name, args):
    bridge = UE4SSBridge(host="127.0.0.1", port=9000, timeout=5.0)
    bridge.connect()
    try:
        if name == "ue4ss_ping":
            return bridge.ping()
        if name == "ue4ss_find_object":
            return bridge.find_object(args["path"])
        if name == "ue4ss_find_first_of":
            return bridge.find_first_of(args["class_name"])
        if name == "ue4ss_find_all_of":
            return bridge.find_all_of(args["class_name"])
        if name == "ue4ss_get_property":
            return bridge.get_property(args["object"], args["name"])
        if name == "ue4ss_set_property":
            return bridge.set_property(args["object"], args["name"], args["value"])
        if name == "ue4ss_call_function":
            return bridge.call_function(args["object"], args["function"], **(args.get("params") or {}))
        if name == "ue4ss_get_datatable_row":
            return bridge.get_datatable_row(args["table"], args["row_name"])
        if name == "ue4ss_get_datatable_rows":
            return bridge.get_datatable_rows(args["table"])
        if name == "ue4ss_construct_object":
            return bridge.construct_object(args["class_path"], args.get("outer", ""))
        if name == "ue4ss_spawn_actor":
            return bridge.spawn_actor(
                args["class_path"],
                args.get("location"),
                args.get("rotation"),
                args.get("world", ""),
            )
        if name == "ue4ss_register_hook":
            return bridge.register_hook(args["function"])
        if name == "ue4ss_unregister_hook":
            return bridge.unregister_hook(args.get("function", "*"))
        if name == "ue4ss_poll_events":
            return bridge.poll_events(args.get("clear", True))
        if name == "ue4ss_get_module_base":
            return bridge.get_module_base(args.get("module", ""))
        if name == "ue4ss_read_memory":
            return bridge.read_memory(args["address"], args["size"])
        if name == "ue4ss_write_memory":
            return bridge.write_memory(args["address"], args["hex_bytes"])
        raise ValueError(f"Unknown tool: {name}")
    finally:
        bridge.close()


def _send(msg):
    sys.stdout.write(json.dumps(msg) + "\n")
    sys.stdout.flush()


def _handle_request(req):
    method = req.get("method")
    req_id = req.get("id")
    params = req.get("params") or {}

    if method == "initialize":
        _send(
            {
                "jsonrpc": "2.0",
                "id": req_id,
                "result": {
                    "protocolVersion": PROTOCOL_VERSION,
                    "capabilities": {"tools": {}},
                    "serverInfo": {"name": "saofb-pybridge", "version": "1.0.0"},
                },
            }
        )
        return

    if method == "notifications/initialized":
        return

    if method == "ping":
        _send({"jsonrpc": "2.0", "id": req_id, "result": {}})
        return

    if method == "tools/list":
        _send({"jsonrpc": "2.0", "id": req_id, "result": {"tools": TOOLS}})
        return

    if method == "tools/call":
        tool_name = params.get("name")
        tool_args = params.get("arguments") or {}
        try:
            data = _run_bridge_tool(tool_name, tool_args)
            _send(
                {
                    "jsonrpc": "2.0",
                    "id": req_id,
                    "result": {
                        "content": [{"type": "text", "text": json.dumps(data, indent=2)}],
                        "isError": False,
                    },
                }
            )
        except Exception as exc:
            _send(
                {
                    "jsonrpc": "2.0",
                    "id": req_id,
                    "result": {
                        "content": [{"type": "text", "text": f"{exc}"}],
                        "isError": True,
                    },
                }
            )
        return

    if req_id is not None:
        _send(
            {
                "jsonrpc": "2.0",
                "id": req_id,
                "error": {"code": -32601, "message": f"Method not found: {method}"},
            }
        )


def main():
    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            req = json.loads(line)
        except json.JSONDecodeError as exc:
            _send({"jsonrpc": "2.0", "id": None, "error": {"code": -32700, "message": str(exc)}})
            continue
        try:
            _handle_request(req)
        except Exception:
            traceback.print_exc(file=sys.stderr)


if __name__ == "__main__":
    main()
