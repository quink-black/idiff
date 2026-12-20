"""MCP server exposing the idiff GUI as tools to AI agents.

Bridge from the Model Context Protocol (stdio JSON-RPC over MCP) to the
in-process JSON-RPC 2.0 server every running `idiff` instance hosts on
/tmp/idiff-<pid>.sock.

Discovery model
---------------
Multiple idiff windows are the common case (open / close / re-open
many times in a session).  Each tool call therefore:

  1. Globs /tmp/idiff-*.sock and probes each via app.identity.
  2. If exactly one instance is alive, talks to it.
  3. If zero or more-than-one are alive, returns a structured error
     so the agent can surface the situation to the user and ask which
     PID to target.

The user can pin a specific pid with the IDIFF_PID environment
variable (or per-call by setting it before the agent starts).  Pinning
silences the multi-instance prompt.

Tool surface (mirrors idiff RPC, with friendlier names)
-------------------------------------------------------
  list_instances             -- show every live idiff window
  get_state                  -- snapshot of the active instance (entries, view, ...)
  load_images                -- load files into the GUI library
  duplicate_image            -- duplicate an entry at a frame offset
  set_reference              -- pin one entry as the comparison "A"
  remove_image               -- delete an entry from the library
  set_selection              -- replace the selection
  set_view_mode              -- split | overlay | difference | reveal, optional divider settings
  set_reveal                 -- radius / gain / smooth / palette for the reveal view
  set_group_mode             -- none | by_name | by_folder image-list grouping
  set_group_by_name          -- older boolean form of set_group_mode
  screenshot                 -- compose what the viewport currently shows to a file
  get_actions / set_actions / run_action
                             -- the actions panel's buttons
  list_comparisons           -- enumerate file/config comparisons in the library
  set_comparison_reference   -- record a per-comparison reference path
  metrics_compare            -- PSNR / SSIM / MSE against the reference
  pixel_sample               -- pixel values at a native coordinate
  ... and the view, selection, timeline and loader tools listed below.

Entries are addressed by index or path.  tools/idiffctl offers the same
operations as a command-line client and is the lighter choice for agents
that can run shell commands.
"""
from __future__ import annotations

import asyncio
import json
import logging
import os
import sys
from typing import Any, Optional

# idiff_client lives next to idiffctl, the primary command-line client.
sys.path.insert(0, os.path.join(os.path.dirname(os.path.realpath(__file__)),
                                os.pardir, "idiffctl"))

from idiff_client import (
    IdiffClient,
    IdiffConnectionError,
    IdiffRpcError,
    Instance,
    discover_instances,
    select_instance,
)

from mcp.server import Server
from mcp.server.stdio import stdio_server
from mcp.types import TextContent, Tool

logging.basicConfig(
    level=logging.INFO,
    format="%(asctime)s %(levelname)s %(name)s: %(message)s",
    stream=sys.stderr,
)
log = logging.getLogger("idiff-mcp")

app = Server("idiff")


# ---------------------------------------------------------------------
# Helpers

def _pin_pid() -> Optional[int]:
    """Read IDIFF_PID; return None if unset / not an integer."""
    raw = os.environ.get("IDIFF_PID")
    if not raw:
        return None
    try:
        return int(raw)
    except ValueError:
        log.warning("IDIFF_PID=%r is not an integer; ignoring", raw)
        return None


def _format_instances(instances: list[Instance]) -> str:
    if not instances:
        return "(none running)"
    lines = []
    for i in instances:
        lines.append(f"  - pid={i.pid:<6} label={i.label:<14} socket={i.socket_path}")
    return "\n".join(lines)


def _ambiguous_error(instances: list[Instance], pinned: Optional[int]) -> str:
    """Build the error text shown to the agent when the target is
    ambiguous.  Stays terse so agents can quote it back to the user
    without adding their own framing."""
    if not instances:
        return (
            "No idiff instance is running.\n"
            "Start idiff (and load any files) before invoking idiff MCP "
            "tools."
        )
    if pinned is not None:
        return (
            f"IDIFF_PID={pinned} but no live idiff instance has that pid.\n"
            f"Live instances:\n{_format_instances(instances)}\n"
            f"Either start an idiff with that pid, or unset IDIFF_PID and "
            f"ask the user which instance to target."
        )
    # Multiple alive, no pin.
    return (
        f"Multiple idiff instances are running. "
        f"Ask the user which one to target, then either:\n"
        f"  - export IDIFF_PID=<pid> before launching, or\n"
        f"  - restart the agent with IDIFF_PID set.\n"
        f"Live instances:\n{_format_instances(instances)}"
    )


class ToolError(Exception):
    """A tool call that failed.  The MCP SDK turns any exception raised
    by the call_tool handler into a result with isError=True, so the
    agent can tell a failed call from a successful one."""


def _resolve() -> Instance:
    """Pick the target instance; raise ToolError when it is ambiguous."""
    pinned = _pin_pid()
    instance, all_live = select_instance(pinned)
    if instance is None:
        raise ToolError(_ambiguous_error(all_live, pinned))
    return instance


def _call(instance: Instance, method: str, params: Optional[dict] = None):
    """Round-trip the underlying RPC, mapping failures to readable text."""
    try:
        with IdiffClient(instance.socket_path) as c:
            return c.call(method, params)
    except IdiffConnectionError as ex:
        raise ToolError(
            f"could not reach {instance}: {ex}") from ex
    except IdiffRpcError as ex:
        # Pass the structured error through so the agent sees the
        # specific code (-32602 InvalidParams etc.) and the message
        # the server attached.
        raise ToolError(f"{ex} (instance: {instance})") from ex


def _ok(value: Any) -> list[TextContent]:
    text = json.dumps(value, separators=(",", ":"), ensure_ascii=False)
    return [TextContent(type="text", text=text)]


# ---------------------------------------------------------------------
# Tool listing

_OVERLAY_OPTIONS = {
    "slider": {"type": "number", "minimum": 0.0, "maximum": 1.0},
    "orientation": {"type": "string", "enum": ["vertical", "horizontal", "free"]},
    "angle": {"type": "number", "description": "Clockwise degrees from vertical"},
    "swapped": {"type": "boolean"},
}

# An entry is named by `index` or by `path`; idiff rejects a call that
# gives both or neither.
_ENTRY_PROPS = {
    "index": {"type": "integer", "minimum": 0,
              "description": "Entry index from get_state"},
    "path": {"type": "string",
             "description": "Entry path; preferred, indices shift on "
                            "load / remove"},
}
_ENTRY_REF = {"type": ["integer", "string"],
              "description": "Entry index or path"}


def _entry_params(arguments: dict[str, Any]) -> dict:
    out = {}
    if "index" in arguments:
        out["index"] = int(arguments["index"])
    if "path" in arguments:
        out["path"] = str(arguments["path"])
    return out

@app.list_tools()
async def list_tools() -> list[Tool]:
    return [
        Tool(
            name="list_instances",
            description=(
                "List every live idiff window currently running on this "
                "machine. Use this when the user mentions multiple idiff "
                "windows, when a tool returned an ambiguous-instance "
                "error, or to confirm IDIFF_PID points at the intended "
                "window. Returns label, pid, and socket path for each."
            ),
            inputSchema={"type": "object", "properties": {}},
        ),
        Tool(
            name="get_state",
            description=(
                "Snapshot the active idiff instance: identity, list of "
                "loaded entries (with width/height/frames), current "
                "selection, explicit reference (if any), view mode, "
                "overlay slider, and the group_by_name flag. Always "
                "start here before issuing any "
                "modifying call -- the entry indices change as the user "
                "loads / removes files."
            ),
            inputSchema={"type": "object", "properties": {}},
        ),
        Tool(
            name="load_images",
            description=(
                "Open one or more image files in idiff. Paths must be "
                "absolute (or anything the OS file dialog would accept). "
                "Same code path as the GUI File > Open: comparison-config "
                "JSONs are auto-detected, raw .yuv files queue the "
                "parameter dialog. Returns the number of entries actually "
                "added and the new total."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "paths": {
                        "type": "array",
                        "items": {"type": "string"},
                        "description": "Files to load (absolute paths preferred)",
                    },
                },
                "required": ["paths"],
            },
        ),
        Tool(
            name="duplicate_image",
            description=(
                "Append a second library entry that opens the same file "
                "as the given entry, shifted by frame_offset on the "
                "shared timeline. Selecting both entries compares two "
                "frames of one multi-frame source, for example frame N "
                "against frame N+1 of a single animated GIF. Returns the "
                "new entry's integer index; address it by index "
                "afterwards, because both entries now share one path."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    **_ENTRY_PROPS,
                    "frame_offset": {
                        "type": "integer",
                        "description": (
                            "Shift on the shared timeline (default 0; "
                            "use 1 for adjacent frames)"
                        ),
                    },
                },
            },
        ),
        Tool(
            name="set_reference",
            description=(
                "Mark an entry (by index or path) as the comparison "
                "reference ('A' side). Adds it to the selection if not "
                "already there. Also records the choice in the per-comparison "
                "reference map (keyed by the entry's comparison) so "
                "switching away and back to that comparison keeps "
                "this reference."
            ),
            inputSchema={"type": "object", "properties": _ENTRY_PROPS},
        ),
        Tool(
            name="list_comparisons",
            description=(
                "Enumerate the comparisons visible to the current "
                "library. A 'comparison' is the set of images shown "
                "together when the user picks one in the Group-by-Name "
                "image list (or the items of the active comparison-"
                "config group). This is the horizontal axis -- which "
                "images appear on screen at once. Each comparison has "
                "a stable 'key' (e.g. 'file:role1' or 'config:My "
                "Group'), a human-readable 'name', a 'current' flag "
                "(entries are loaded), and 'entries' with index, "
                "path, filename, directory, and is_reference. Use "
                "this to inspect file structure before deciding which "
                "entry should be reference per comparison, then call "
                "set_comparison_reference per comparison. Only the "
                "currently-resident comparison-config group has its "
                "entries populated; other config comparisons list "
                "key + name only."
            ),
            inputSchema={"type": "object", "properties": {}},
        ),
        Tool(
            name="set_comparison_reference",
            description=(
                "Pin a specific image path as the reference for one "
                "comparison, keyed by 'key' from list_comparisons. "
                "The mapping persists across comparison switches: "
                "when the comparison becomes active (selection "
                "changes to its members), the entry at this path is "
                "auto-marked as reference. Path is matched exactly "
                "against entry paths; pass an empty path to clear "
                "the mapping. This is the primitive idiff exposes -- "
                "callers implement any rule (by directory, prefix, "
                "regex, ML, ...) and call this per comparison."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "key": {
                        "type": "string",
                        "description": (
                            "Comparison key from list_comparisons[].key"
                        ),
                    },
                    "path": {
                        "type": "string",
                        "description": (
                            "Entry path to pin as reference, or empty "
                            "to clear the mapping for `key`"
                        ),
                    },
                },
                "required": ["key", "path"],
            },
        ),
        Tool(
            name="remove_image",
            description=(
                "Remove an entry (by index or path) from the library. "
                "Patches the selection automatically. After removal, "
                "indices of later entries shift down by one -- address "
                "entries by path, or re-call get_state before issuing "
                "more index-based calls."
            ),
            inputSchema={"type": "object", "properties": _ENTRY_PROPS},
        ),
        Tool(
            name="set_selection",
            description=(
                "Replace the current selection with the given entries "
                "(indices or paths). Empty list clears the selection. "
                "Every entry must resolve -- the call is rejected up "
                "front rather than applied partially."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "entries": {"type": "array", "items": _ENTRY_REF},
                    "indices": {
                        "type": "array",
                        "items": {"type": "integer", "minimum": 0},
                        "description": "Older form of entries",
                    },
                },
            },
        ),
        Tool(
            name="set_view_mode",
            description=(
                "Switch the viewport's comparison mode. 'split' shows "
                "every selected image side-by-side; 'overlay' blends "
                "the first two through an A/B slider; 'difference' "
                "renders one heatmap per partner against the reference; "
                "'reveal' shows each selected image as a signed "
                "local-contrast residual for spotting faint watermarks "
                "without a second image. Overlay uses slider (0..1), "
                "orientation, angle and swapped. Angle alone selects free rotation."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "mode": {
                        "type": "string",
                        "enum": ["split", "overlay", "difference", "reveal"],
                    },
                    **_OVERLAY_OPTIONS,
                },
                "required": ["mode"],
            },
        ),
        Tool(
            name="set_reveal",
            description=(
                "Tune the single-image reveal view. 'radius' is the "
                "background-estimate sigma in pixels (larger values keep "
                "broader structures and drop edge outlines), 'gain' "
                "amplifies the signed residual around mid-gray, "
                "'smooth' suppresses pixel grain, and 'palette' picks "
                "the color scheme. Every field is optional. Call "
                "set_view_mode with 'reveal' to display the result."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "radius": {"type": "number", "minimum": 1,
                               "maximum": 1000},
                    "gain": {"type": "number", "minimum": 0.1,
                             "maximum": 1000},
                    "smooth": {"type": "boolean"},
                    "palette": {
                        "type": "string",
                        "enum": ["gray", "inferno", "viridis", "coolwarm"],
                    },
                },
            },
        ),
        Tool(
            name="set_group_mode",
            description=(
                "Set the image-list grouping mode. 'by_name' groups "
                "images that share a filename stem, 'by_folder' groups "
                "by parent directory, 'none' disables grouping. While "
                "grouping is on, set_selection rejects a selection that "
                "spans more than one group -- the invariant the GUI "
                "enforces. get_state reports it as 'group_mode'."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "mode": {"type": "string",
                             "enum": ["none", "by_name", "by_folder"]},
                },
                "required": ["mode"],
            },
        ),
        Tool(
            name="set_group_by_name",
            description=(
                "Older form of set_group_mode limited to 'by_name' "
                "and 'none'. Toggle the image-list 'Group by Name' "
                "mode. When on "
                "(the default), images sharing a filename stem form a "
                "single comparison, and set_selection rejects any "
                "selection that spans more than one comparison -- the "
                "same invariant the GUI enforces. Turn it off to build "
                "free-form selections across groups. The current value "
                "is reported by get_state as 'group_by_name'."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "enabled": {"type": "boolean"},
                },
                "required": ["enabled"],
            },
        ),
        Tool(
            name="screenshot",
            description=(
                "Compose the current viewport contents into a single "
                "image and write it to `path`. Optional mode and divider "
                "settings override the GUI state for this snapshot only "
                "(no flicker on screen). Returns the actual file path "
                "written, the composed dimensions, and the encoded byte "
                "size."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "path": {
                        "type": "string",
                        "description": "Output file path (.png or .jpg)",
                    },
                    "mode": {
                        "type": "string",
                        "enum": ["split", "overlay", "difference", "reveal"],
                    },
                    **_OVERLAY_OPTIONS,
                },
                "required": ["path"],
            },
        ),
        Tool(
            name="set_zoom_pan",
            description=(
                "Set the viewport zoom and/or pan position. All "
                "parameters are optional -- only the provided fields "
                "are changed. Zoom > 1.0 magnifies; pan is in screen "
                "pixels from the content origin."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "zoom": {
                        "type": "number",
                        "description": "Zoom level (1.0 = actual pixels)",
                    },
                    "pan_x": {
                        "type": "number",
                        "description": "Horizontal pan in screen pixels",
                    },
                    "pan_y": {
                        "type": "number",
                        "description": "Vertical pan in screen pixels",
                    },
                },
            },
        ),
        Tool(
            name="set_channel_view",
            description=(
                "Switch the viewport to show a single color channel "
                "or the full RGB image. Values: r, g, b, a (alpha "
                "as grayscale), y (luma), u, v, none (full color), "
                "rgb (drop alpha). Use this to inspect individual "
                "channels for artifacts or alignment issues."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "channel": {
                        "type": "string",
                        "enum": ["r", "g", "b", "a", "y", "u", "v",
                                 "none", "rgb"],
                        "description": "Channel to display",
                    },
                },
                "required": ["channel"],
            },
        ),
        Tool(
            name="select_group",
            description=(
                "Select all entries that share the same group as the "
                "given entry (by index or path). Use this instead of "
                "set_selection when the user wants 'compare all images "
                "with this name'. Returns whether the selection changed "
                "and the new set of indices."
            ),
            inputSchema={"type": "object", "properties": _ENTRY_PROPS},
        ),
        Tool(
            name="select_range",
            description=(
                "Select all entries in the inclusive index range "
                "[from, to]. Replaces the current selection. Use "
                "this for batch operations like 'select the first "
                "10 images'."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "from": {"type": "integer", "minimum": 0},
                    "to": {"type": "integer", "minimum": 0},
                },
                "required": ["from", "to"],
            },
        ),
        Tool(
            name="get_actions",
            description=(
                "List the buttons in idiff's actions panel: label, "
                "command (argv), shortcut and origin ('user' for the "
                "actions.json file, 'session' for buttons a client "
                "registered). The index of a button is its position in "
                "this list."
            ),
            inputSchema={"type": "object", "properties": {}},
        ),
        Tool(
            name="set_actions",
            description=(
                "Replace the session buttons in idiff's actions panel. "
                "Each button runs its command (an argument vector, no "
                "shell) when clicked or when its shortcut is pressed, "
                "with IDIFF_PID set to this idiff. An empty list removes "
                "the session buttons; buttons from the user's "
                "actions.json stay."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "actions": {
                        "type": "array",
                        "items": {
                            "type": "object",
                            "properties": {
                                "label": {"type": "string"},
                                "command": {"type": "array",
                                            "items": {"type": "string"},
                                            "minItems": 1},
                                "key": {"type": "string",
                                        "description": "e.g. 'alt+1', "
                                        "'ctrl+shift+k', 'f5'"},
                            },
                            "required": ["label", "command"],
                        },
                    },
                },
                "required": ["actions"],
            },
        ),
        Tool(
            name="run_action",
            description=(
                "Press the actions-panel button at 'index' (see "
                "get_actions). Returns once the command has started, not "
                "when it ends."
            ),
            inputSchema={
                "type": "object",
                "properties": {"index": {"type": "integer", "minimum": 0}},
                "required": ["index"],
            },
        ),
        Tool(
            name="load_comparison_config",
            description=(
                "Load a JSON comparison-config file and replace the "
                "current session. The config defines multiple groups "
                "of images; only the first group's images are loaded "
                "into memory. Returns the entry count, group count, "
                "and current group index. After loading, use "
                "get_state to see the entries and switch_comparison_group "
                "to navigate between groups."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "path": {
                        "type": "string",
                        "description": "Absolute path to a .json config file",
                    },
                },
                "required": ["path"],
            },
        ),
        Tool(
            name="switch_comparison_group",
            description=(
                "Switch the active comparison-config group to "
                "`group_index`. Unloads the previous group's pixels "
                "and loads the new group's images. No-op if the index "
                "is already active. Returns the new entry count and "
                "group index."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "group_index": {
                        "type": "integer",
                        "minimum": 0,
                        "description": "Zero-based group index",
                    },
                },
                "required": ["group_index"],
            },
        ),
        Tool(
            name="set_timeline_frame",
            description=(
                "Jump to a specific frame on the shared timeline. "
                "All multi-frame entries (e.g. YUV video streams) "
                "are re-decoded to show the requested frame plus "
                "their per-entry frame_offset. Out-of-range values "
                "are clamped to the valid range. Use get_state to "
                "read the current frame and total frame count."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "frame": {
                        "type": "integer",
                        "minimum": 0,
                        "description": "Frame number to display",
                    },
                },
                "required": ["frame"],
            },
        ),
        Tool(
            name="set_frame_offset",
            description=(
                "Set a per-entry frame offset for one entry (by index "
                "or path). The "
                "effective frame for entry N becomes timeline_frame "
                "+ frame_offset[N], clamped to the entry's own range. "
                "Use this to align multi-frame streams that start at "
                "different frames. Returns the index and the new offset."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    **_ENTRY_PROPS,
                    "offset": {
                        "type": "integer",
                        "description": "Frame offset (can be negative)",
                    },
                },
                "required": ["offset"],
            },
        ),
        Tool(
            name="reload_all",
            description=(
                "Re-decode every loaded image from disk using the "
                "current loader backend. Equivalent to pressing F5 "
                "in the GUI. Use this after modifying image files "
                "externally to refresh the viewport."
            ),
            inputSchema={"type": "object", "properties": {}},
        ),
        Tool(
            name="set_loader_backend",
            description=(
                "Switch the image decoder backend and reload all "
                "images. Values: 'imagemagick' (Magick++, wide format "
                "support, ICC profiles), 'opencv' (OpenCV imgcodecs, "
                "always available), 'ffmpeg' (libav* HEIF/AVIF path). "
                "Use this to compare how different decoders render the "
                "same file."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "backend": {
                        "type": "string",
                        "enum": ["imagemagick", "opencv", "ffmpeg"],
                        "description": "Decoder backend to activate",
                    },
                },
                "required": ["backend"],
            },
        ),
        Tool(
            name="metrics_compare",
            description=(
                "PSNR, SSIM and MSE of each target against a reference, "
                "computed on the images the GUI Metrics panel measures. "
                "Defaults: the current reference, and the rest of the "
                "selection. Prefer this to a screenshot for judging how "
                "different images are. Images of another size or pixel "
                "format get an 'error' in their result; psnr is null "
                "and identical is true for identical images."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "ref": _ENTRY_REF,
                    "targets": {"type": "array", "items": _ENTRY_REF},
                },
            },
        ),
        Tool(
            name="pixel_sample",
            description=(
                "Pixel values at native coordinate (x, y) of each entry, "
                "as the GUI Pixel panel reads them (source bit depth for "
                "video). Default entries: the reference, then the rest "
                "of the selection. A coordinate outside an image gets an "
                "'error' in that image's result."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "x": {"type": "integer"},
                    "y": {"type": "integer"},
                    "entries": {"type": "array", "items": _ENTRY_REF},
                },
                "required": ["x", "y"],
            },
        ),
    ]


# ---------------------------------------------------------------------
# Tool dispatch

@app.call_tool()
async def call_tool(
    name: str, arguments: dict[str, Any]
) -> list[TextContent]:

    # list_instances doesn't need a single resolved target -- it
    # always reports every live one.
    if name == "list_instances":
        instances = discover_instances()
        pinned = _pin_pid()
        return _ok({
            "instances": [
                {
                    "pid": i.pid,
                    "label": i.label,
                    "socket": i.socket_path,
                }
                for i in instances
            ],
            "pinned_pid": pinned,
            "count": len(instances),
        })

    instance = _resolve()

    if name == "get_state":
        return _ok(_call(instance, "state.get"))

    if name == "load_images":
        paths = arguments.get("paths") or []
        if not isinstance(paths, list) or not all(
                isinstance(p, str) for p in paths):
            raise ToolError("'paths' must be a list of strings")
        return _ok(_call(instance, "library.load", {"paths": paths}))

    if name == "duplicate_image":
        p = _entry_params(arguments)
        if "frame_offset" in arguments:
            p["frame_offset"] = int(arguments["frame_offset"])
        return _ok(_call(instance, "library.duplicate", p))

    if name == "set_reference":
        return _ok(_call(instance, "library.set_reference",
                         _entry_params(arguments)))

    if name == "list_comparisons":
        return _ok(_call(instance, "library.list_comparisons"))

    if name == "set_comparison_reference":
        return _ok(_call(instance, "library.set_comparison_reference",
                         {"key":  str(arguments["key"]),
                          "path": str(arguments.get("path", ""))}))

    if name == "remove_image":
        return _ok(_call(instance, "library.remove",
                         _entry_params(arguments)))

    if name == "set_selection":
        if "entries" in arguments:
            return _ok(_call(instance, "selection.set",
                             {"entries": list(arguments["entries"])}))
        indices = [int(i) for i in arguments.get("indices") or []]
        return _ok(_call(instance, "selection.set",
                         {"indices": indices}))

    if name == "set_view_mode":
        params = {"mode": arguments["mode"]}
        params.update({k: arguments[k] for k in _OVERLAY_OPTIONS if k in arguments})
        return _ok(_call(instance, "view.set_mode", params))

    if name == "set_reveal":
        params = {}
        for key in ("radius", "gain"):
            if key in arguments:
                params[key] = float(arguments[key])
        if "smooth" in arguments:
            params["smooth"] = bool(arguments["smooth"])
        if "palette" in arguments:
            params["palette"] = str(arguments["palette"])
        return _ok(_call(instance, "view.set_reveal", params))

    if name == "set_group_mode":
        return _ok(_call(instance, "view.set_group_mode",
                         {"mode": str(arguments["mode"])}))

    if name == "set_group_by_name":
        return _ok(_call(instance, "view.set_group_by_name",
                         {"enabled": bool(arguments["enabled"])}))

    if name == "screenshot":
        params = {"path": arguments["path"]}
        if "mode" in arguments:
            params["mode"] = arguments["mode"]
        params.update({k: arguments[k] for k in _OVERLAY_OPTIONS if k in arguments})
        return _ok(_call(instance, "view.screenshot", params))

    if name == "set_zoom_pan":
        params = {}
        if "zoom" in arguments:
            params["zoom"] = float(arguments["zoom"])
        if "pan_x" in arguments:
            params["pan_x"] = float(arguments["pan_x"])
        if "pan_y" in arguments:
            params["pan_y"] = float(arguments["pan_y"])
        return _ok(_call(instance, "view.set_zoom_pan", params))

    if name == "set_channel_view":
        return _ok(_call(instance, "view.set_channel",
                         {"channel": str(arguments["channel"])}))

    if name == "select_group":
        return _ok(_call(instance, "selection.select_group",
                         _entry_params(arguments)))

    if name == "select_range":
        return _ok(_call(instance, "selection.select_range",
                         {"from": int(arguments["from"]),
                          "to": int(arguments["to"])}))

    if name == "get_actions":
        return _ok(_call(instance, "actions.get"))

    if name == "set_actions":
        return _ok(_call(instance, "actions.set",
                         {"actions": arguments["actions"]}))

    if name == "run_action":
        return _ok(_call(instance, "actions.run",
                         {"index": int(arguments["index"])}))

    if name == "load_comparison_config":
        return _ok(_call(instance, "comparison_config.load",
                         {"path": str(arguments["path"])}))

    if name == "switch_comparison_group":
        return _ok(_call(instance, "comparison_config.switch_group",
                         {"group_index": int(arguments["group_index"])}))

    if name == "set_timeline_frame":
        return _ok(_call(instance, "timeline.set_frame",
                         {"frame": int(arguments["frame"])}))

    if name == "set_frame_offset":
        return _ok(_call(instance, "timeline.set_frame_offset",
                         {**_entry_params(arguments),
                          "offset": int(arguments["offset"])}))

    if name == "reload_all":
        return _ok(_call(instance, "library.reload_all"))

    if name == "set_loader_backend":
        return _ok(_call(instance, "library.set_loader_backend",
                         {"backend": str(arguments["backend"])}))

    if name == "metrics_compare":
        params = {k: arguments[k] for k in ("ref", "targets")
                  if k in arguments}
        return _ok(_call(instance, "metrics.compare", params))

    if name == "pixel_sample":
        params = {"x": int(arguments["x"]), "y": int(arguments["y"])}
        if "entries" in arguments:
            params["entries"] = list(arguments["entries"])
        return _ok(_call(instance, "pixel.sample", params))

    raise ToolError(f"unknown tool: {name}")


# ---------------------------------------------------------------------
# Entrypoint

async def _main_async() -> None:
    async with stdio_server() as (read_stream, write_stream):
        await app.run(
            read_stream,
            write_stream,
            app.create_initialization_options(),
        )


def main() -> None:
    asyncio.run(_main_async())


if __name__ == "__main__":
    main()
