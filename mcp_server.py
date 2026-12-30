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
