# idiff

Cross-platform media (image + video) comparison tool.

![img.png](resource/img.png)

## Features

### Comparison Modes

- **Split** — side-by-side grid, auto-upscales different-resolution images (Lanczos / Nearest / Bilinear / Area)
- **Overlay** — slider with drag handle that wipes between the reference image and any other selected image
- **Difference** — pixel-level heatmap of the reference vs every other selected image, with adjustable amplification and color scheme (Inferno / Viridis / Magma / Turbo / Coolwarm)

The **reference image**, tagged `[Ref]` in the media list, feeds Overlay
and Difference. By default, the first selected row is the reference.
Right-click any row and choose **Mark as Reference** to pin it without
reordering the list.

The image-list header offers a grouping combo (**No Grouping** /
**Group by Name** / **Group by Folder**): group by filename stem so
same-named files across directories compare as a unit, or by parent
directory for same-folder batches.

### Image tags

Click **Tags** beside a file in **Media List**, or right-click its name and
choose **Tags**. Combine any of five colors, numbers 1–9 and text labels.
Press Enter to add a label. Uncheck a tag to remove it.

**Ctrl+1** through **Ctrl+9** toggle a number on each selected row that
matches the current filter. In Pairwise mode the shortcut targets the
candidate when present. Plain digits still switch channels.

Choose **Filter tags** to show files matching **any** checked tag. **Reset**
shows all files. Filtering leaves the comparison and selection intact, so
**Remove Selected** also affects hidden selections. Tags survive sorting and
reloads. For media opened directly, tags last until the file is removed or
idiff closes. Source images are unchanged.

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

### Pairwise mode

Right-click an image, choose **Mark as Reference**, then enable
**Pairwise mode** above the media list. Click another image's label or
checkbox to compare it with the reference. Each click replaces the
previous candidate, even across filename or folder groups. Clicking the
same candidate keeps it selected. Click the reference to show it alone.

If you enable the mode without marking a reference, idiff pins the current
`[Ref]` or the first image you click. Only the first other selected image
is kept. Marking the candidate as the reference swaps the two roles.
Use **Select Group** or the comparison config selector to switch groups
and recall their saved references.

Pairwise mode is off by default. Turning it off keeps the current selection
and restores multi-selection. idiff remembers the setting between sessions.

![overlay](resource/overlay.png)

![diff](resource/diff.png)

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
- **Grid overlay** — configurable columns / rows
- **Zoom** — fit, 1:1, scroll-wheel, or toolbar buttons
- **Pan** — click-drag to pan
- **Save viewport** — export current Split / Overlay / Diff view to PNG or JPEG at full image resolution

![grid](resource/grid.png)

### Comparison Config

Load a JSON file to batch-compare groups of images (local paths or URLs):

```json
{
  "groups": [
    {
      "name": "Model A vs B",
      "images": [
        { "url": "https://example.com/ground_truth.png", "title": "GT" },
        { "url": "https://example.com/model_a.png", "title": "Model A" },
        { "url": "https://example.com/model_b.png", "title": "Model B" }
      ]
    }
  ]
}
```

Open via `File > Open Comparison Config...` or drag the JSON into the window. Adjacent groups are prefetched in the background.

Other projects that generate these files should follow
`docs/comparison-config-format.md`: it defines the canonical shape, the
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
`docs/rpc-design.md` for the wire format and full method reference.

## Build

### GitHub Actions

Run **Build** with a version such as `0.8.1` to test Linux, macOS and
Windows. Download the `idiff-windows` artifact and extract the enclosed
ZIP before starting `idiff.exe`. The version is embedded in the executable.
Windows requires the Visual C++ x64 runtime.

**Release** calls the same build and also packages the macOS app.
Enter a version and leave **Publish a GitHub Release** unchecked for a
dry run. Check it to publish the tested archives for the selected commit.
Pushing a tag such as `v0.8.1` publishes automatically after all jobs pass.

### Prerequisites

- CMake 3.20+
- C++17 compiler
- OpenCV 4.x (with imgcodecs and quality module from opencv_contrib)
- SDL2
- FFmpeg 8.0+ (optional — video containers, raw YUV, native HEIF/AVIF; see notes below per platform)
- LibRaw (optional — required for camera RAW formats: .dng, .cr2, .nef, ...)
- ImageMagick 7+ (optional — preferred loader for ICC profiles and wider format coverage)
- vcpkg (recommended on Windows)

### macOS

```bash
brew install opencv libraw sdl2 imagemagick ffmpeg
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(sysctl -n hw.ncpu)
```

### Linux (Ubuntu/Debian)

```bash
sudo apt install libopencv-dev libopencv-contrib-dev libraw-dev libsdl2-dev libmagick++-dev
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
```

FFmpeg ≥ 8.0 is not in Ubuntu's apt repositories (they ship 6.x), so
install it from a PPA or build it from source to enable video /
HEIF/AVIF support; alternatively configure with
`-DIDIFF_WITH_FFMPEG=OFF` for a video-free build (HEIF/AVIF then
depends on ImageMagick's libheif delegate).

### Windows (vcpkg)

```cmd
set VCPKG_ROOT=C:\path\to\vcpkg
cmake -B build -DCMAKE_TOOLCHAIN_FILE=%VCPKG_ROOT%/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release
```

## Usage

```bash
# Open with no images
./build/src/app/idiff

# Open with images from command line
./build/src/app/idiff image_a.png image_b.png

# Open a comparison config
./build/src/app/idiff comparison.json
```

### Keyboard Shortcuts

| Shortcut | Action |
|---|---|
| `Ctrl+O` | Open images |
| `Ctrl+S` | Save viewport |
| `F5` | Reload all |
| `0` / `F` | Fit to content |
| `Ctrl+1`–`Ctrl+9` | Toggle numeric tags |
| `1`–`9` | Channel view (1=all, 2=RGB, 3=R, 4=G, 5=B, 6=Alpha, 7=Alpha contour, 8=Y, 9=U) |
| `Space` | Timeline play/pause (with multi-frame media loaded) |
| `←` / `→` | Step one frame (with multi-frame media loaded) |
| `[` / `]` | Previous / next group (with a comparison config loaded) |
| `Esc` | Cancel selection |
| Double-click | Fit to content |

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

## Testing

```bash
cmake --build build --target idiff_tests
cd build && ctest --output-on-failure
```

## License

MIT
