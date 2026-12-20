# idiff

[Italiano](README-it.md) · [GitHub](https://github.com/erathaowl/idiff) · [Release](https://github.com/erathaowl/idiff/releases/latest) · [Actions](https://github.com/erathaowl/idiff/actions) · [Upstream](https://github.com/quink-black/idiff)

Compare images and video frames with [idiff 0.8.1](https://github.com/erathaowl/idiff/releases/tag/v0.8.1). Extract the complete [Windows x64 ZIP](https://github.com/erathaowl/idiff/releases/download/v0.8.1/idiff-v0.8.1-windows.zip) and run `idiff.exe` beside its DLLs. macOS users can open the [DMG](https://github.com/erathaowl/idiff/releases/download/v0.8.1/idiff-v0.8.1-macos.dmg) or extract the [ZIP](https://github.com/erathaowl/idiff/releases/download/v0.8.1/idiff-v0.8.1-macos.zip). Build from source on Linux.

[Comparison JSON](docs/comparison-config-format.md) · [CLI](tools/idiffctl/README.md) · [RPC](docs/rpc-design.md) · [MCP](tools/idiff-mcp/README.md) · [Bridge](tools/idiff-bridge/README.md) · [Changelog](CHANGELOG.md)

## First comparison

Drag two files into the window or choose **File → Open Media...**. Set **Media List → No Grouping** to compare arbitrary filenames. Check both rows, right-click the original and choose **Mark as Reference**. In Overlay drag the divider, then switch to Diff to locate differences. Reopen hidden panels from **View**.

![Media List, Viewport, Inspector](resource/img.png)

Drag a row to reorder. Shift+click a filename for a range. Right-click for **Select All**, **Select Only This**, **Select Group**, **Invert Selection** or **Unselect All** where available. **Remove**, **Remove Selected** and **Remove All** unload entries and leave disk files intact.

## Features

### Comparison Modes

- **Split** — side-by-side grid, auto-upscales different-resolution images (Lanczos / Nearest / Bilinear / Bicubic)
- **Overlay** — drag a divider between the reference and the candidate, or rotate it with Alt+drag
- **Difference** — pixel-level heatmap of the reference vs every other selected image, with adjustable amplification and color scheme (Gray / Inferno / Viridis / Coolwarm)

The **reference image**, tagged `[Ref]` in the media list, feeds Overlay
and Difference. By default, the first selected row is the reference.
Right-click any row and choose **Mark as Reference** to pin it without
reordering the list.

The image-list header offers a grouping combo (**No Grouping** /
**Group by Name** / **Group by Folder**): group by filename stem so
same-named files across directories compare as a unit, or by parent
directory for same-folder batches.

### Image tags

Right-click a file in **Media List** and choose **Tags**. Combine any of five colors, numbers 1–9 and text labels.
Press Enter or click **Add** to add a label. Uncheck a tag to remove it or use **Clear tags** to remove all tags on that item.

**Ctrl+1** through **Ctrl+9** toggle a number on each selected row that
matches the current filter. In Pairwise mode the shortcut targets the
candidate when present. Plain digits still switch channels.

The five color flags appear as dots. Numbers have fixed badge colors and
case-sensitive labels get a stable color from their text. By default badges
appear below the filename. **Compact** puts dots before the name and other
badges after it; **Expand** restores the second line. Hover a clipped row for
details. The layout is saved in `panel.compact_tags`, not in comparison JSON.

Choose **Filters** to show files matching **any** checked tag. **Reset**
shows all files. Filtering leaves the comparison and selection intact, so
**Remove Selected** also affects hidden selections. Tags survive sorting and
reloads. For media opened directly, tags last until the file is removed or
idiff closes. Source images are unchanged.

**Tags → Clear** offers **Clear All Numeric**, **Clear All Colors**, **Clear All Texts**
and **Clear All**. Confirm with **Clear** or choose **Cancel**. Unlike **Clear tags**
on one row, this affects all media, including filtered rows and inactive comparison
groups. Other tag categories are preserved. Save the configuration explicitly.

#### Saving comparison tags

After **File > Open Comparison Config**, tags stay with each item as you
switch groups. **File > Save Comparison Config** writes all groups to the
open JSON file. **Save Comparison Config As...** writes a copy and makes
it the destination for subsequent saves. Save before closing or opening
another configuration. Files added outside the configuration are excluded.

The optional `tags` object accepts any combination of the following fields.

```json
{
  "url": "images/photo.png",
  "title": "Original",
  "tags": {
    "colors": ["rose", "blue"],
    "numbers": [1, 3],
    "labels": ["approved", "favorite"]
  }
}
```

Colors are `rose`, `ochre`, `teal`, `blue` and `violet`. Numbers range from
1 through 9. Existing group and item keys and custom metadata are retained.
A plain string becomes a URL object only when tagged. Legacy URL maps use
`idiffTagsByKey`, and items with a non-object `tags` field use `idiffTags`.
Save As preserves the original paths. Keep the same relative media layout
when moving the JSON to another folder.

### Local file actions

Right-click a row to act on that file, regardless of selection. **Show in File Explorer**
reveals it in Windows Explorer or macOS Finder. Linux requests selection via
FileManager1 and falls back to opening the folder with `xdg-open`. **Save As...**
copies the original bytes with the original filename suggested. Confirm before
replacing an existing file. The copy is not added to the list. Neither action
uses URL-backed cache files or decoded frames.

### Pairwise mode

Right-click an image, choose **Mark as Reference**, then enable
**Pairwise mode** above the media list. Click another image's label or
checkbox to compare it with the reference. Each click replaces the
previous candidate, even across filename or folder groups. Clicking the
same candidate keeps it selected. Click the reference to show it alone.

With **Media List** focused, **↑** and **↓** replace the candidate in visible
order, skipping filtered rows. They stop at either end without switching
comparison configs or loading another group. Landing on **Ref** shows it alone.

If you enable the mode without marking a reference, idiff pins the current
`[Ref]` or the first image you click. Only the first other selected image
is kept. Marking the candidate as the reference swaps the two roles.
Use **Select Group** or the comparison config selector to switch groups
and recall their saved references.

Pairwise mode is off by default. Turning it off keeps the current selection
and restores multi-selection. idiff remembers the setting between sessions.

![overlay](resource/overlay.png)

In **Overlay**, choose **Vertical** (default), **Horizontal** or **Free**. In Free, drag the angle field or Ctrl+click to type degrees clockwise from vertical (90° is horizontal). Drag the divider to move it. Alt+drag rotates around its midpoint; hold Shift too for 15° steps. **Center** or a double-click on the divider centers it without changing the angle, zoom or pan. **Swap** exchanges the visible sides only, leaving the selection, reference and Pairwise order intact. These controls keep their state across modes and candidates during the session.

**Save...** exports the visible crop at source scale with the current sides and a thin divider, without handles or controls. RPC `view.set_mode` and `view.screenshot` accept `slider`, `orientation`, `angle` and `swapped`; [see the RPC reference](docs/rpc-design.md#4-rpc-method-reference).

![diff](resource/diff.png)

### Reveal

Select one image to expose faint structure. Reveal subtracts a blurred background. Start with **Luma**, radius 30 px and gain 40×. A larger radius (2–200 px) exposes broader features. Higher gain (1–200×) makes small variations more visible. Try Red, Green, Blue, Chroma R-G, Chroma B-Y or `Lab a*/b*` for color artifacts.

**Smooth** reduces grain. **Local** normalizes by local magnitude (10–400 px). Gray and Coolwarm preserve the sign of the residual. Inferno and Viridis display its magnitude.

### Viewport and Inspector controls

| Control | Usage |
|---|---|
| Split | Auto, Row, Col or NxM. Set columns with C. Choose Nearest in Upscale for sharp pixel edges. |
| Diff | Set Amp from 1× to 50×. Check the selected channel before interpreting color differences. |
| Background | Black, White, Red, Green, Blue, Dark Checker, Light Checker. Inspect transparent edges on two backgrounds. |
| Properties | Check dimensions, bit depth, format and available profile information per selection. |
| Pixel | Shift+click or P pins a sample under the pointer. Enter X/Y and choose Add, edit coordinates, remove with x or use Clear. Switch RGB/YUV where available. |
| Metrics | Compute Metrics compares each partner against Ref. For the same size and format look for lower MSE and higher PSNR/SSIM. |
| Statistics | Compute All or Compute for one entry. Toggle Show Histogram for stills. |
| Measurements | Hold M and left-drag a rectangle. Hover and click x to delete one, or use Clear Measurements. |
| Zoom | Wheel or +/−, 1:1 for actual pixels. Right-drag or Ctrl+left-drag to zoom to a rectangle. Esc cancels an active rectangle. Drag to pan. |

### GIF, video and raw YUV

Drag the timeline for a keyframe preview and release for the exact frame. Set playback to 1–120 fps. Use per-entry offsets to align clips. For adjacent frames of one animation, right-click **Duplicate for Frame Compare**. The second entry starts one frame ahead and stops at the last frame. Animated GIF needs FFmpeg or ImageMagick. With neither, only the first frame opens.

For raw YUV enter the actual width and height. Right-click **Edit YUV parameters...** to correct them. Choose a preset below or **Custom...** with an FFmpeg pixel format. Match the encoder’s range, matrix, primaries and transfer to avoid incorrect levels and colors.

- Pixel format: `yuv420p`, `yuv422p`, `yuv444p`, `yuv420p10le`, `yuv422p10le`, `yuv444p10le`, `nv12`, `nv21`, `p010le`.
- Color range: Limited/TV, Full/PC.
- Color matrix: BT.601, BT.709, BT.2020 NCL.
- Color primaries: BT.601, BT.709, BT.2020.
- Transfer: BT.709/SDR, sRGB, PQ/ST 2084, HLG.

### Settings and reload

**View → Image Loader** switches between OpenCV and ImageMagick when available and reloads the images. HEIF/AVIF always tries FFmpeg first, then ImageMagick and OpenCV. **File → Restart (Reload Media)** restores paths on restart. Save JSON edits first. On a file change choose Reload or Ignore.

`settings.txt` lives in `$XDG_CONFIG_HOME/idiff` (default `~/.config/idiff`), `~/Library/Application Support/idiff` or `%APPDATA%/idiff`. Close the app before editing. Defaults for retained images, video frames per decoder and GPU tiles are `cache.cpu_mib=2048`, `cache.frame_mib=512` and `cache.gpu_tile_mib=512`. Before launch, set `IDIFF_LOG_LEVEL` to choose the console threshold (`trace`, `debug`, `info` by default, `warn`, `error` or `off`). Set `IDIFF_LOG_FILE` to choose the log path. Run `idiff --smoke` to initialize the app and exit immediately.

### Inspector views

Choose **Histograms** to see a 256-bin RGB chart for each selected still
image. Charts use the original pixels and update automatically on reload.
Video sources are excluded, including from the histogram option in Statistics.

Choose **Stacked Images** to see the selected images and current video frames
in a vertical list. Each preview fits its panel independently of viewport zoom.

In both views, click a header to collapse or expand it, drag it onto another
header to reorder the panels, or drag the bottom border to adjust the height.
The order is shared by the two views and resets when the selection count
changes. Replacing a Pairwise candidate keeps the layout. The selected view
is saved between sessions.

### Quality Metrics

- PSNR, SSIM, MSE per-pair and per-image
- Per-channel statistics (mean, stddev, min, max, variance)
- Histogram visualization
- Cached computation — flip tabs without recomputation

### Pixel Inspector

- Sample every selected image at a shared coordinate and read back
  R/G/B (or Y/U/V) values in a multi-row table
- Manual coordinate entry alongside hover-driven sampling
- Per-channel delta between RGB and RGBA samples; cross-kind
  comparisons (e.g. RGB vs YUV) are refused instead of printing
  meaningless numbers

### Reload

- File watcher detects on-disk changes and surfaces a reload dialog
- `Reload` and `Reload All` entries in the image list right-click
  menu, plus a Reload button in the toolbar
- Video reloads honor the new file contents instead of replaying
  cached frames

### Video

- **Container formats** (MP4, MKV, MOV, …) via FFmpeg ≥ 8.0, including
  10-bit HDR / wide-gamut content (color-managed to display sRGB)
- **Timeline** — scrub, frame stepping, and auto-playback with an
  editable fps (Space toggles play/pause, ←/→ step one frame)
- **Anamorphic (SAR) content** — display-space handling kept correct
  for the pixel inspector, rulers, and status bar
- **Raw YUV video streams** — configurable resolution, pixel format,
  frame stepping (requires FFmpeg)

### Image Support

- **Formats**: PNG, JPEG, WebP, TIFF, BMP, RAW (via LibRaw, optional), HEIF/AVIF (via FFmpeg ≥ 8.0, or ImageMagick 7+ as fallback)
- **ICC color profile** detection and display
- **HTTP/HTTPS URLs** — automatic download with on-disk cache and background prefetch
- **Drag-and-drop** files or comparison-config JSON into the window

### Channel Inspection

- R, G, B single-channel views
- Alpha channel (grayscale or contour)
- YUV planar channels (Y, U, V)
- RGB composite (drop alpha)

![alpha](resource/alpha.png)

![alpha-gray](resource/alpha-gray.png)

### Viewport Tools

- **Ruler** — pixel-coordinate rulers anchored to cell edges
- **Grid overlay** — show or hide the grid on images
- **Zoom** — fit, 1:1, scroll-wheel, or toolbar buttons
- **Pan** — click-drag to pan
- **Save viewport** — export visible region of Split, Overlay, Diff or Reveal to PNG or JPEG at source scale. Fit first for the whole frame

![grid](resource/grid.png)

### Comparison Config

Load a JSON file to batch-compare groups of images (local paths or URLs):

```json
{
  "groups": [
    {
      "name": "Model A vs B",
      "items": [
        { "url": "ground_truth.png", "title": "原图" },
        { "url": "model_a.png", "title": "Model A" },
        { "url": "model_b.png", "title": "Model B" }
      ]
    }
  ]
}
```

Place the JSON beside the three PNG files. Open via `File > Open Comparison Config...` or drag the JSON into the window. Adjacent groups are prefetched in the background.

Other projects that generate these files should follow
[the format guide](docs/comparison-config-format.md): it defines the canonical shape, the
lenient aliases idiff accepts, and the URL-to-local-file rules that let
one JSON load from http URLs on one machine and from a local mirror on
another.

## Agent Control (JSON-RPC + MCP)

Every running window hosts a JSON-RPC 2.0 server —
`/tmp/idiff-<pid>.sock` on POSIX, `\\.\pipe\idiff-<pid>` on Windows —
so external clients (scripts, AI agents) can load media, drive the
selection, change views, take screenshots, and read state back through
the same code paths the GUI uses. `tools/idiff-mcp/` ships a Python
MCP bridge for MCP-capable agents; it auto-discovers running
instances, or pin one with `IDIFF_PID=<pid>`. See
[the RPC reference](docs/rpc-design.md) for the wire format and method list. Run MCP from a checkout with the sibling `idiffctl` directory. The 0.8.1 release packages omit that dependency.

## Usage

```bash
# Open with no images
./build/src/app/idiff

# Open with images from command line
./build/src/app/idiff image_a.png image_b.png

# Open a comparison config
./build/src/app/idiff comparison.json
```

### Keyboard shortcuts

| Shortcut | Action |
|---|---|
| `Ctrl+O` | Open media |
| `Ctrl+S` | Export the viewport (use File → Save Comparison Config for JSON) |
| `F5` | Reload all |
| `0` / `F` | Fit to content |
| `Ctrl+1`–`Ctrl+9` | Toggle numeric tags |
| `1`–`9` | Channel view (1=all, 2=RGB, 3=R, 4=G, 5=B, 6=Alpha, 7=Alpha contour, 8=Y, 9=U) |
| `Space` | Timeline play/pause (with multi-frame media loaded) |
| `←` / `→` | Step one frame (with multi-frame media loaded) |
| `[` / `]` | Previous / next group (with a comparison config loaded) |
| `Esc` | Cancel an active zoom or measurement rectangle |
| Double-click | On the Overlay divider: center it. Elsewhere: fit to content |

Mouse: scroll to zoom, drag to pan.

### Actions

Buttons in the image list panel start external commands. Define them in
`actions.json` next to `settings.txt` (`~/.config/idiff/` on Linux,
`~/Library/Application Support/idiff/` on macOS):

```json
{"actions": [
  {"label": "Open folder", "command": ["xdg-open", "."], "key": "ctrl+shift+o"}
]}
```

`command` is an argument vector run without a shell, with `IDIFF_PID` set
to the idiff process id so that `idiffctl` in the command finds this window.
`key` is optional: modifiers `ctrl`, `alt`, `shift`, then a letter, a digit
or `f1`-`f12`. A command that exits with a non-zero status is reported in
the status bar. Clients can add buttons for the current session with the
`actions.set` RPC method. Actions are not available on Windows yet.


## Build

Clone the [fork](https://github.com/erathaowl/idiff). Run commands from its root. Use CMake 3.20+, a C++17 compiler, SDL2 and OpenCV with imgcodecs and the contrib quality module. Allow network access for FetchContent. Install curl for remote media.

```bash
git clone https://github.com/erathaowl/idiff.git
cd idiff
```

### Linux (Debian / Ubuntu)

```bash
sudo apt install build-essential cmake git pkg-config curl libopencv-dev libopencv-contrib-dev libgtk-3-dev libsdl2-dev libraw-dev libmagick++-dev ffmpeg
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DIDIFF_WITH_FFMPEG=OFF
cmake --build build --parallel
```

The Linux CI profile disables the FFmpeg libraries. To enable video, install FFmpeg 8+ development packages and set `-DIDIFF_WITH_FFMPEG=ON`. The ffmpeg command generates test fixtures separately.

### macOS

```bash
brew install cmake pkg-config opencv libraw sdl2 imagemagick ffmpeg
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
open build/src/app/idiff.app
```

### Windows x64 (PowerShell, MSVC + vcpkg)

```powershell
$env:VCPKG_ROOT = "C:\vcpkg"
cmake -S . -B build -A x64 "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake"
cmake --build build --config Release
.\build\src\app\Release\idiff.exe
```

Windows requires the Visual C++ x64 runtime. See the [manifest](vcpkg.json) and the [CI recipe](.github/workflows/ci.yml) for the prebuilt dependencies used in releases.

### Options and tests

- `IDIFF_WITH_FFMPEG`, `IDIFF_WITH_LIBRAW`, `IDIFF_WITH_IMAGEMAGICK`: AUTO detects available backends, ON requires them and OFF excludes them. LibRaw reads camera RAW. ImageMagick supplies extended still and ICC support.
- `IDIFF_BUILD_TESTS=ON` enables Catch2. `ENABLE_SANITIZERS` defaults to ON in Debug and OFF in Release. `IDIFF_VERSION` sets the version at configure time.

```bash
ctest --test-dir build -C Release --output-on-failure --no-tests=error
```

[Build](https://github.com/erathaowl/idiff/actions/workflows/ci.yml) tests Linux, macOS and Windows. [Release](https://github.com/erathaowl/idiff/actions/workflows/release.yml) accepts X.Y.Z for a dry run. Checking **Publish a GitHub Release** or pushing a version tag publishes after successful tests. The release includes Windows ZIP and macOS ZIP/DMG.

[Claude Code](CLAUDE.md) · [CodeBuddy](CODEBUDDY.md) · [MIT](LICENSE)
