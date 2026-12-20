# idiff JSON-RPC 2.0 and MCP · 0.8.1

[Italiano](rpc-design-it.md) · [idiff](../README.md) · [GitHub](https://github.com/erathaowl/idiff)

## 1. Paradigm: Single-State Multi-Channel

idiff follows what we call the **Single-State Multi-Channel** paradigm:

> One authoritative in-memory state (`App` + `AppController` + the
> domain services it owns), driven by **multiple equally-privileged
> input channels**. The GUI is just one channel; an external agent
> over JSON-RPC is another. Both can read and mutate the same state,
> using the same code paths, with no second source of truth.

Implications that drove every design decision below:

| Implication | Consequence |
|---|---|
| Handlers must touch live App / SDL / OpenCV state | They run on the **main thread** only. The I/O thread never touches App. |
| GUI and RPC must agree on every operation | RPC handlers route through `AppController`; they do not duplicate logic. |
| External clients (CLI, AI agent, MCP) should be on equal footing with the GUI | Wire format is plain JSON-RPC 2.0 over a Unix Domain Socket — anything that can `connect(2)` and frame bytes can drive idiff. |
| Multiple instances coexist | Each idiff binds `/tmp/idiff-<pid>.sock`; the user can tell windows apart from a chip in the status bar. |

Two motivating user scenarios (the original "why"):

1. **Human → AI**: user reaches a buggy state in the GUI, asks the
   agent to introspect it. The agent calls `state.get` instead of
   asking for screenshots.
2. **AI → human**: agent sets up a complex comparison (load N images,
   mark reference, configure mode), hands off to the human for visual
   inspection. The user is already looking at the GUI.

---

## 2. Architecture

```
                  ┌─────────────────────────────────────────┐
                  │        idiff process (single-state)     │
                  │                                         │
   GUI events ────► App / AppController / domain services   │
                  │              ▲                          │
                  │              │ register_method()        │
                  │      ┌───────┴───────┐                  │
                  │      │ rpc::Dispatcher│                 │
                  │      └───────▲───────┘                  │
                  │              │  drain() called every    │
                  │              │  frame() on main thread  │
                  │      ┌───────┴───────┐                  │
                  │      │ rpc::RpcServer │  (Asio I/O      │
                  │      └───────▲───────┘   thread)        │
                  │              │ queue in, post back      │
                  └──────────────┼──────────────────────────┘
                                 │
                    ┌────────────┴────────────┐
                    │ POSIX                    │ Windows                │
                    │ AF_UNIX SOCK_STREAM      │ Named Pipe             │
                    │ /tmp/idiff-<pid>.sock    │ \\.\pipe\idiff-<pid>   │
                    │ 4-byte BE length + JSON  │ 4-byte BE length + JSON│
                    └──────────────────────────┴───────────────────────┘
                  ┌──────────────┐
                  │  External clients           │
                  │  - tools/idiff-mcp/         │
                  │    (Python, MCP shim)       │
                  │  - any socket/pipe client   │
                  └─────────────────────────────┘
```

### Key design choices

- **Threading model.** One Asio I/O thread owns sockets and framing;
  the main GUI thread is the only place handlers run. Hand-off is a
  mutex-guarded queue of requests, each carrying the callback that
  completes it, so nothing on the I/O thread waits on the GUI thread.
  `RpcServer::drain()` is called once per `App::frame()` and runs
  every queued handler synchronously on the main thread; each response
  is posted back to the I/O thread, which owns the connection.
  See `src/app/rpc/rpc_server.{h,cpp}` for the full picture.

- **Wire format.** Plain JSON-RPC 2.0 over a transport (UDS on POSIX,
  named pipe on Windows), framed with a 4-byte big-endian length
  prefix followed by UTF-8 JSON. Frames above **64 MiB** are rejected
  before allocation. The framing is self-contained in
  `rpc_server.cpp`; the dispatcher in `rpc_dispatcher.{h,cpp}` is
  pure protocol logic with no socket awareness, which is what makes it
  cheap to unit-test.

- **Identity.** Each instance binds a transport path:
  POSIX: `/tmp/idiff-<pid>.sock`; Windows: `\\.\pipe\idiff-<pid>`.
  The same `<pid>` is shown to the user as `idiff:<pid>` in three
  places: the OS window title, a status-bar chip on the far left, and
  (via cell-label prefixes) on every viewport panel as
  `[N] filename`.  Path / label composition lives in
  `src/app/rpc/socket_paths.{h,cpp}` (POSIX) and
  `src/app/rpc/socket_paths_win32.cpp` (Windows).

- **Stale-socket sweep.** On `App::init()`, we enumerate existing
  transport paths. On POSIX, we walk `/tmp/idiff-*.sock` and probe
  each via `connect(2)`. Anything that returns `ECONNREFUSED` is
  unlinked, but only after the pid in its filename turns out to be
  gone: a full accept queue answers `ECONNREFUSED` too, and that file
  belongs to a running instance that repairs its own path. Anything
  alive is left alone. On Windows, named pipes are kernel objects that vanish when
  the server process exits, so `FindFirstFileW` enumeration alone is
  sufficient — no probe or unlink is needed. This keeps discovery an
  honest list of running idiff windows — which the MCP server's
  auto-discovery depends on.

- **Listener recovery.** Two failures make a running instance unreachable
  while it keeps running: an accept that completes with a transport error,
  and a socket path that no longer names this instance's socket (anything
  that cleans `/tmp` can unlink it). Both are repaired on the I/O thread by reopening,
  rebinding and re-arming accept, with 50 ms to 1 s of backoff between
  attempts. Neither failure heals itself and neither is visible to a client:
  the socket file still answers `connect(2)`, so the client hangs instead of
  getting `ECONNREFUSED`, and the sweep classifies the path as alive.

- **Why standalone-asio + nlohmann/json.** The user explicitly
  rejected hand-rolled sockets. Both libraries are header-only and
  available in Homebrew / vcpkg.

- **Why JSON-RPC 2.0 (not MCP directly).** Three reasons:
  1. The protocol is small enough to implement from scratch (see the
     unit tests in `test_rpc_dispatcher.cpp`).
  2. Decouples idiff from MCP version churn — the MCP shim lives in
     Python and can evolve separately.
  3. Any tool that speaks bytes can drive idiff (CLI, raw `socat`,
     scripts), not just MCP-aware agents.

---

## 3. Components on Disk

| Path | Role |
|---|---|
| `src/app/rpc/rpc_dispatcher.{h,cpp}` | Pure JSON-RPC 2.0 protocol layer (parse, route, error envelopes). Zero socket / threading dependencies. |
| `src/app/rpc/rpc_server.{h,cpp}` | Asio-backed transport (UDS on POSIX, named pipe on Windows). Owns the I/O thread (and accept thread on Windows) and the request queue. Rebuilds its own listener after an accept error, or once its socket path stops naming its socket. |
| `src/app/rpc/socket_paths.{h,cpp}` | Path / label composition + stale-socket sweep (POSIX). A path is stale only when nothing answers it *and* its pid no longer exists. |
| `src/app/rpc/socket_paths_win32.cpp` | Windows named-pipe path / label composition + enumeration (no stale cleanup needed). |
| `src/app/app_rpc_methods.cpp` | All 30 method handlers as `App::register_rpc_methods()`. Member function so handlers reach `App` privates. |
| `src/app/rpc_params.{h,cpp}` | Parameter validation and entry resolution (index or path) shared by the handlers; compiled into the tests directly. |
| `src/app/rpc_queries.{h,cpp}` | Per-image JSON for `metrics.compare` and `pixel.sample` (MetricsEngine, pixel sampler). |
| `src/app/screenshot_composer.{h,cpp}` | Pure renderer: viewport state + entries → `cv::Mat`. Used by both the GUI Save flow and `view.screenshot`. |
| `tests/test_rpc_dispatcher.cpp` | Unit tests covering protocol edge cases. |
| `tests/test_rpc_server.cpp` | Integration tests (platform-abstracted transport client). |
| `tests/test_rpc_params.cpp` | Entry references: index, verbatim and same-file paths, shared path, missing path, field exclusivity. |
| `tests/test_rpc_queries.cpp` | Metric JSON (identical images, known MSE, size mismatch) and pixel samples (8-bit, 16-bit, out of bounds). |
| `tests/test_socket_paths.cpp` | Sweep tests: which `/tmp/idiff-*.sock` files get removed and which are left alone (POSIX). |
| `tools/idiffctl/idiff_client.py` | Python client + discovery (standard library only). Shared by idiffctl and the MCP shim. |
| `tools/idiffctl/idiffctl.py` | Command-line client: one JSON document per command, exit status per failure class. |
| `tools/idiffctl/test_idiffctl.py` | idiffctl against fake servers on Unix sockets; registered with ctest as `idiffctl`. |
| `tools/idiffctl/SKILL.md` | Agent skill that teaches coding agents to use idiffctl; the directory is symlinked into the agent's skill directory. |
| `tools/idiff-mcp/idiff_mcp_server.py` | MCP shim (maintenance mode). 29 tools that map onto idiff RPC. |
| `tools/idiff-mcp/setup.sh` | Provision the local venv, print the `mcp.json` snippet (POSIX). |
| `tools/idiff-mcp/setup.ps1` | Same for Windows (PowerShell). |
| `tools/idiff-mcp/README.md` | User-facing setup / usage docs. |

CMake gates: `IDIFF_HAVE_RPC` is set unconditionally in the top-level
`CMakeLists.txt` (both POSIX and Windows). On Windows, `ws2_32` is
linked and `_WIN32_WINNT=0x0601` is set as a PUBLIC compile definition
on `idiff_rpc`.

---

## 4. RPC Method Reference

All methods live in `src/app/app_rpc_methods.cpp`.

**Entry references.** A method that acts on one entry takes either
`index` (integer) or `path` (string), never both. A path matches the
entries whose `path` (as `state.get` reports it) equals it verbatim;
when none does, the entries whose path names the same file once
symlinks and `.` / `..` are resolved. Exactly one entry must match:
comparison items and frame duplicates can share a path, which is
rejected with InvalidParams and the message lists their indices.
Below, *entry* stands for `index:int | path:string`. `library.duplicate`
creates a second entry with the same path, so address either entry by
integer index afterwards; a path that matches both is rejected.

### Identity

| Method | Params | Result |
|---|---|---|
| `app.identity` | none | `{name, pid, socket, label}` |
| `app.list_instances` | none | `{self_pid, self_socket, self_label, instances:[{path,pid,alive,removed,self?,label?}]}` |

### Snapshot

| Method | Params | Result |
|---|---|---|
| `state.get` | none | `{identity, entries:[{index,path,filename,label,width,height,frames,frame_offset,cached_frame}], selection:[int], reference:int\|null, explicit_reference:bool, group_mode:"none"\|"by_name"\|"by_folder", group_by_name:bool, view:{mode,slider,orientation,angle,swapped,zoom,pan_x,pan_y,channel_view,reveal:{radius,gain,smooth,channel,normalize,normalize_sigma,palette}}, timeline:{current_frame,total_frames,fps}, comparison_references:{key->path}, current_comparison_key:string\|null}` |

### Mutations

| Method | Params | Result |
|---|---|---|
| `library.load` | `{paths:[string]}` | `{added:int, total:int}` |
| `library.duplicate` | `{entry, frame_offset?:int}` | `{index:int, total:int}` — append a second entry for the same file, shifted on the shared timeline; use the returned append index to address it. Rejected with InvalidParams when the source has fewer than two frames. Offsets are clamped to the source's last frame |
| `library.set_reference` | `{entry}` | `{}` |
| `library.list_comparisons` | none | `[{key,name,current,entries:[{index,path,filename,directory,is_reference}],reference_path?}]` |
| `library.set_comparison_reference` | `{key:string, path:string}` | `{}` |
| `library.remove` | `{entry}` | `{}` |
| `library.reload_all` | none | `{}` — re-decode every entry from disk |
| `library.set_loader_backend` | `{backend:"imagemagick"\|"opencv"\|"ffmpeg"}` | `{backend}` — switch decoder + reload. GIF entries backed by `VideoFileSource` or `GifMagickSource` ignore this setting |
| `selection.set` | `{indices:[int]}` or `{entries:[int\|string]}` | `{}` (rejected with InvalidParams when grouping is on and the indices span more than one comparison) |
| `selection.select_group` | `{entry}` | `{changed:bool, indices:[int]}` |
| `selection.select_range` | `{from:int, to:int}` | `{changed:bool, indices:[int]}` |
| `view.set_mode` | `{mode:"split"\|"overlay"\|"difference"\|"reveal", slider?:float, orientation?:string, angle?:float, swapped?:bool}` | `{}` |
| `view.set_group_mode` | `{mode:"none"\|"by_name"\|"by_folder"}` | `{}` |
| `view.set_group_by_name` | `{enabled:bool}` | `{}` — **deprecated alias** for `view.set_group_mode` (mapped to `none`/`by_name`); kept so old clients keep working |
| `view.set_reveal` | `{radius?:number(1..1000 px), gain?:number(0.1..1000), smooth?:bool, channel?:"luma"\|"red"\|"green"\|"blue"\|"chroma_rg"\|"chroma_by"\|"lab_a"\|"lab_b", normalize?:bool, normalize_sigma?:number(1..1000 px), palette?:"gray"\|"inferno"\|"viridis"\|"coolwarm"}` | `{}` — all fields optional; rebuilds the Reveal view. `channel` picks the scalar field (chroma axes expose colour structure a luminance residual cancels out). `normalize` divides the residual by a blurred local magnitude, so one gain serves both flat background and textured mid-tones instead of saturating one of them |
| `view.set_zoom_pan` | `{zoom?:float, pan_x?:float, pan_y?:float}` | `{}` — all fields optional |
| `view.set_channel` | `{channel:"r"\|"g"\|"b"\|"a"\|"y"\|"u"\|"v"\|"none"\|"rgb"}` | `{}` |
| `view.screenshot` | `{path:string, mode?, slider?, orientation?, angle?, swapped?}` | `{path,width,height,bytes}` |
| `comparison_config.load` | `{path:string}` | `{entries:int, groups:int, current_group:int}` — JSON shape and the URL/local-mirror rules are documented in [the format guide](comparison-config-format.md) |
| `comparison_config.switch_group` | `{group_index:int}` | `{entries:int, current_group:int}` |
| `actions.set` | `{actions:[{label:string, command:[string], key?:string}]}` | `{count:int}` — replaces the buttons a client registered for the actions panel (`[]` removes them); `count` is the total number of buttons, including those from the user's `actions.json`. `key` is `[ctrl+][alt+][shift+]<a-z\|0-9\|f1-f12>` |
| `actions.run` | `{index:int}` | `{}` — starts the command of button `index` of `actions.get`, as a click does; returns once the command has started. The child gets `IDIFF_PID` in its environment |
| `timeline.set_frame` | `{frame:int}` | `{current_frame:int}` |
| `timeline.set_frame_offset` | `{entry, offset:int}` | `{index:int, offset:int}` |

**Overlay options.** `slider` is clamped to 0..1 along the directed normal (0.5 centers the divider). `orientation` accepts `vertical` (default), `horizontal` or `free` (keeps the previous angle). `angle` is clockwise degrees from vertical; supplying it alone selects Free. Fixed orientations require matching angles (0 or 90). `swapped` reverses only the visual mapping. Omitted fields keep their session values. `view.screenshot` applies overrides only to the export, including the thin divider but not its handles. A matching live layout uses the visible crop; a mode override without a matching layout uses the full canvas.

### Queries

Both methods decode any entry they read; entries outside the selection
are then handed to the LRU like any other departed entry. A failure
that concerns one image (size mismatch, coordinate outside the image,
decode failure) is reported as `error` in that image's element, and the
call as a whole still succeeds.

| Method | Params | Result |
|---|---|---|
| `actions.get` | none | `{actions:[{label,command,key,origin:"user"\|"session"}]}` — user buttons first |
| `metrics.compare` | `{ref?:entry, targets?:[entry]}` — defaults: current reference, rest of the selection | `{ref:{index,path}, results:[{index,path,psnr,ssim,mse,identical} \| {index,path,error}]}` — measured on the image the Metrics panel uses; `psnr` is null when `identical` |
| `pixel.sample` | `{x:int, y:int, entries?:[entry]}` — native pixel coordinates; default: reference then the rest of the selection | `{x,y,samples:[{index,path,kind,channels,depth,values,text} \| {index,path,error}]}` — `text` matches the Pixel panel |

### Error policy

- `-32602 InvalidParams` — bad shape, missing field, unknown enum
  value, out-of-range index. Message names the specific field.
- `-32603 InternalError` — unexpected I/O failure (encode failure,
  file write failure). Should be rare in practice.
- The handler validates indices up front so `selection.set` cannot
  apply partially.

---

## 5. MCP Tool Reference

Defined in `tools/idiff-mcp/idiff_mcp_server.py`. Each tool is a thin
shim over one RPC method. A failed call is returned with `isError` set.
The shim is in maintenance mode: it gains a tool when an RPC method is
added, and nothing beyond that (see section 6). The table is the shim's tool surface, not
the full RPC method list: `app.identity` is consumed by the discovery
probe and has no direct tool.

| Tool | Underlying RPC |
|---|---|
| `list_instances` | `app.list_instances` (and re-runs local discovery) |
| `get_state` | `state.get` |
| `load_images` | `library.load` |
| `duplicate_image` | `library.duplicate` (index or path, optional `frame_offset`) |
| `set_reference` | `library.set_reference` (index or path) |
| `list_comparisons` | `library.list_comparisons` |
| `set_comparison_reference` | `library.set_comparison_reference` |
| `remove_image` | `library.remove` (index or path) |
| `set_selection` | `selection.set` (`entries` or `indices`) |
| `set_view_mode` | `view.set_mode` |
| `set_reveal` | `view.set_reveal` |
| `set_group_mode` | `view.set_group_mode` |
| `set_group_by_name` | `view.set_group_by_name` (deprecated alias) |
| `screenshot` | `view.screenshot` |
| `set_zoom_pan` | `view.set_zoom_pan` |
| `set_channel_view` | `view.set_channel` |
| `select_group` | `selection.select_group` (index or path) |
| `select_range` | `selection.select_range` |
| `load_comparison_config` | `comparison_config.load` |
| `switch_comparison_group` | `comparison_config.switch_group` |
| `get_actions` | `actions.get` |
| `set_actions` | `actions.set` |
| `run_action` | `actions.run` |
| `set_timeline_frame` | `timeline.set_frame` |
| `set_frame_offset` | `timeline.set_frame_offset` (index or path) |
| `reload_all` | `library.reload_all` |
| `set_loader_backend` | `library.set_loader_backend` |
| `metrics_compare` | `metrics.compare` |
| `pixel_sample` | `pixel.sample` |

### Discovery / multi-instance behaviour

| State | MCP behaviour |
|---|---|
| 1 idiff alive | auto-targets it |
| 0 alive | tools fail with "start idiff first" |
| ≥2 alive (or `IDIFF_PID` points at a non-existent pid) | tools fail with an error listing every live instance with pid + label + socket; the agent should ask the user, then either restart with `IDIFF_PID=<pid>` or use `list_instances` |

The user pin is `IDIFF_PID=<pid>` in the MCP server's environment.
The chip in idiff's status bar shows the matching `idiff:<pid>` so
the user always knows which window the agent is talking to.

---

## 6. Client integration

[CLI](../tools/idiffctl/README.md) · [MCP](../tools/idiff-mcp/README.md) · [Bridge](../tools/idiff-bridge/README.md) · [JSON](comparison-config-format.md)

Open a window first. From the repository root, confirm the PID, then request the state. Replace 12345 with the actual PID.

```bash
python3 tools/idiffctl/idiffctl.py instances
python3 tools/idiffctl/idiffctl.py --pid 12345 state --brief
python3 tools/idiffctl/idiffctl.py --pid 12345 call view.set_mode '{"mode":"overlay","slider":0.4}'
```

On Windows use `python` from PowerShell. Use absolute paths in raw calls. Re-read state after mutations. Grouping can reject cross-group selections. Pairwise can reduce the selection to two. `state.get` uses display labels for channels. Send lowercase enum values to `view.set_channel`. A failed configuration load can return the previous session. Verify expected paths.

In 0.8.1 use the GUI for tag editing, filtering, Pairwise activation and saving the comparison JSON. `view.screenshot` exports a rendered image. For new endpoints update [handlers](../src/app/app_rpc_methods.cpp), validation, tests, client schemas and both reference tables. Run CTest and check Windows pipes and POSIX sockets separately.
