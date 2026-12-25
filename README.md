# GerberView (C++)

A fast Gerber and Excellon viewer for Windows in the spirit of ViewMate, with a layer-by-layer
**Diff** for comparing two board designs and a drill-to-drill **Align** tool.

GerberView is written in **C++17**. The current version is **1.5.0**, shown in the title bar.

`GerberView.exe` is a single file with no installer. It needs no runtime because the MSVC runtime is linked statically.

**Quick start:** double-click `build.bat` (needs Visual Studio 2022 with the **Desktop development with C++** workload). It creates the `out` folder and builds `out\build\x64-release\GerberView.exe`. See [Building](#building) for other options.

---

## Demo

This video walks through the core workflow for comparing two board designs:

1. **Align (`L`):** place the two Gerber sets exactly on top of each other. After you pick the same drill hole in each design, all layers of the moved design are aligned accordingly: they are moved by the same amount along the X and Y axes, while the other design stays in place.
2. **Diff (`D`):** overlay the two designs to highlight the differences between them.
3. **Select the Diff area:** drag a rectangle over the area where both designs are present. GerberView uses this area to match each layer of one design to its counterpart in the other, then runs the Diff on the paired layers.
4. **Select the export area:** drag a second rectangle over the area to capture. A screenshot of each layer pair in this area is saved to the output folder, together with an HTML and CSV report.





https://github.com/user-attachments/assets/43703a95-ce67-4385-99b6-82431f7da6ba





## Building

### Visual Studio 2022 (recommended)

1. Install Visual Studio 2022 (Community is fine) with the **Desktop development with C++** workload.
   That workload includes CMake and Ninja.
2. **File › Open › Folder…** and pick this folder. Visual Studio detects `CMakePresets.json`.
3. In the toolbar, choose the configuration **x64 Release** and the startup item **GerberView.exe**.
4. **Build › Build All** (Ctrl+Shift+B). The result is `out\build\x64-release\GerberView.exe`.

To debug, choose **x64 Debug** and press F5. Use **ARM64 Release** for Windows on ARM devices.

If you prefer a classic `.sln`, run `cmake --preset vs2022` and open `out\vs2022\GerberView.sln`.

### Command line

Double-click `build.bat`, or run it in a terminal. It finds Visual Studio, then configures and builds
`out\build\x64-release\GerberView.exe`.

Or by hand, from an *x64 Native Tools Command Prompt*:

```
cmake --preset x64-release
cmake --build --preset x64-release
ctest --preset x64-release          (runs the tests)
```

### Linux / macOS (core and tests only)

The parsers, renderer and UI logic are platform independent. The Windows front end is the only part that is not.

```
cmake --preset linux-release
cmake --build --preset linux-release -j
ctest --preset linux-release
```

---

## Code tour (for maintainers)

```
src/
  util/      strutil.h (string helpers), fileio (UTF-8 paths), png (stb), zip (read-only), json (settings)
  gerber/    geom (points, shapes, affine), gerber.cpp (RS-274X/X2), macro.cpp (AM), excellon.cpp,
             detect.cpp (file sniffing + layer classification), layer.h (public API)
  render/    raster (anti-aliased signed-area scanline rasterizer), render (view transform,
             shapes -> coverage, compositing)
  app/       platform-independent UI; app.h is the map:
               app.cpp        layout, view, canvas + overlay painting
               panels.cpp     toolbar, layer list, info panel, status bar
               commands.cpp   menus and command dispatch (all command IDs are in app.h)
               events.cpp     mouse / keyboard
               hit.cpp        hit testing, Query, snapping, Align tool, info views
               load.cpp       open files / folders / zips, reload, layer colours
               diff.cpp       Diff mode: groups, pairs, colours, info panel
               pairing.cpp    automatic pairing (overlap score, name hints, Hungarian assignment)
               layermap.cpp   short-name -> artwork-name table (cc -> CS, wc -> SSCS, ...)
               designlabel.cpp VPC number detection for legends and file names
               diffexport.cpp diff images (PNG) + report.html / report.csv, in a background thread
               settings.cpp   settings.json (merge-on-save, so two windows don't overwrite each other)
               text.cpp       fonts (stb_truetype + embedded Go fonts) and drawing helpers
  win/       main_win32.cpp: the Windows host (window, menus, dialogs, DPI, drag & drop, clipboard)
res/         icon, manifest (DPI awareness), .rc (icon + version info)
tests/       tests.cpp: unit and integration tests (gerberview_tests [name-filter])
tools/       gvtest.cpp (built as gvrender): headless "render files to PNG"; embed_fonts.py
third_party/ stb_truetype, stb_image, stb_image_write (public domain), Go fonts (BSD)
```

How the pieces fit together:

- `app::App` owns all state and draws the whole window into an RGBA frame buffer (`App::Paint`).
  The host only passes input on (`MouseDown`, `KeyDown`, `Command`, …) and copies the frame to the screen.
  Everything except `src/win` therefore runs and is tested on any OS.
- The host implements `app::Host` (dialogs, menus, clipboard, `Post` to the UI thread).
  The tests use a `NullHost` that does nothing and answers OK to every question.
- A parsed file is a `gerber::Layer`: a flat list of `Prim`s in millimetres, each with a shape and an offset.
  Shapes are shared between flashes of the same aperture.
- Rendering: `render::LayerCoverage` turns a layer into an 8-bit coverage mask for a `View`. `render::Compose`
  blends the masks of all layers with their colours and opacities.
- Threads: parsing, per-layer rendering and diff export use `std::thread`. A diff export runs in
  `App::exportThread` and reports back with `Host::Post`.

Typical changes:
- **New menu command:** add an ID to `enum Cmd` in `app.h`, an entry in `App::MenuBar()` (commands.cpp),
  and a `case` in `App::Command()`.
- **New keyboard shortcut:** add it to `App::KeyDown()` (events.cpp) and to `helpLines()` (commands.cpp).
- **Layer-name pairs for Diff:** edit `defaultLayerMap()` in layermap.cpp. Users can also add pairs in `settings.json`.
- **Version:** change `Version` in app.cpp, `project(... VERSION ...)` in CMakeLists.txt, and the numbers in `res/gerberview.rc`.

Tests: `gerberview_tests` runs every test, and `gerberview_tests Diff` runs only the tests whose name contains "Diff".
Tests whose sample boards are missing are skipped. They read their data from `/tmp/...`, so change the paths
in `tests/tests.cpp` to point at your own sample folders.

---

## Using the viewer

### Opening files

- **File › Open** (Ctrl+O) opens files. **File › Open Folder** (Ctrl+Shift+O) opens a whole folder.
- You can also drag files, a folder or a `.zip` onto the window.
- Files can be passed on the command line (`GerberView.exe *.gbr`), so "Open with" works too.

Files are identified by their content, not their extension. Allegro `.art` files, odd CAM extensions and drill files
named `.txt` all load. Anything that is neither Gerber nor drill data is skipped and listed in the status bar.

### Formats

**Gerber RS-274X / X2**
- Standard apertures C/R/O/P, including holes.
- Aperture macros: all primitives, with expressions and variables.
- Regions, linear and circular interpolation (G74/G75), and dark/clear polarity (LP).
- Step & repeat (SR), block apertures (AB), and load mirror/rotate/scale (LM/LR/LS).
- Legacy IP/OF/SF/MI/IR/AS commands.
- X2 attributes: Query shows the file function, aperture function, net, component and pin.

**Excellon / NC drill**
- METRIC/INCH with LZ/TZ, and explicit `000.000` formats.
- KiCad `FORMAT={…}` and Altium/Allegro `FILE_FORMAT=` comments.
- Plated and non-plated holes, G85 slots, routing (G00/G01/G02/G03, M15/M16), and repeats.

**Allegro NC drill**
- Hole sizes and plating are read from the `;T1 Holesize … PLATED MILS` comments.
- An `nc_param.txt` next to the drill file (or in the same zip) supplies the format, units and zero suppression.
- **Layers › Drill Format** overrides the units, digits and zero suppression. Use it if coordinates still look wrong.

### Mouse and keyboard

| Action | How |
|---|---|
| Zoom | Mouse wheel or touchpad pinch (at the cursor), `+` / `-`, or the Zoom box tool (`Z`) |
| Pan | Middle or right drag in any tool, the Pan tool (`P`), or the arrow keys |
| Fit | `F` / Home fits all layers, Shift+F the active layer |
| Measure | `M`, then click two points. Shows the distance, ΔX, ΔY and angle |
| Query | `Q`, then click an object. Shows its aperture, size, position, arc data, area and net/component/pin. Click the same spot again to cycle through overlapping objects |
| Align layers | Select the layers of the design to move and press `L` (see **Align** below) |
| Bottom view | `B` mirrors X and reverses the layer stack |
| Rotate | `R` |
| Outline mode / transparent | `O` / `T` |
| Units | `U` toggles between mm and inch/mil |
| Layers | Ctrl/Shift+click selects several rows. The checkbox shows or hides a layer, the swatch changes its colour, double-click solos it, and dragging a row reorders the stack. Right-click a row for more |
| Info | `I` shows layer info, `A` the aperture or tool table, and Ctrl+C copies the info panel |
| Export | Ctrl+E saves the current view as a PNG |
| Reload | F5 re-reads all files from disk |
| Diff | `D` (see **Diff** below) |
| Help | F1 lists all shortcuts |

### Align

1. Select the layers of the design to move (Ctrl/Shift+click rows) and press `L`.
2. GerberView finds the drill layer of each design and shows only those two: the moving design in red,
   the other design in blue.
3. Click a via on the red drill layer, then the same via on the blue drill layer.

Snapping goes to the hole centres and prefers a hole of the same size. The selected layers shift and all layers come back.
- Esc cancels and Ctrl+Z undoes.
- Ctrl+Shift+arrows nudge the selected layers by one pixel.
- **Layers › Reset Offset** removes the shift. Moved layers show ↔ in the layer list.

A layer counts as a drill layer if it is an Excellon file or its name contains drl, drill, drd, np, npth or pth,
e.g. `…_DRILL.art` or `…_drl+gh`. Without drill layers, Align works pad to pad on all layers.

### Snapping (Measure and Align)

- **Cursor on an object:** snaps to the object's centre. Where objects overlap, the smallest wins, so a pad beats a copper pour.
- **Cursor next to an object:** snaps to the nearest object centre within about 12 px.
- **Ctrl:** snaps to corners, track ends and arc centres instead.
- **Shift:** places a free point without snapping.
- **Second Align click:** picks the object whose size matches the pad from the first click.

### Diff (comparing two designs)

Load the layers of both designs: one folder, two folders, or two zips. Then:

1. Align the designs first if they are offset (`L`).
2. Press `D`. The first design turns red at 100 % and the second (the "waived" one) yellow at 40 %.
3. **Step 1:** drag a rectangle around the area used for layer pairing. Both designs must be present there.
   Layers are paired by how much their artwork overlaps, or by the layer name table when one design uses
   short CAM names (drl → drill file, wc → SSCS, mc / mcpx → SMCS, cc → CS, l2…l7 → l2…l7, cs → PS, ms / mspx → SMPS,
   ws → SSPS, pasb → SPPS, past → SPCS). Layers without a partner are not compared.
   To add your own name pairs, put them in `settings.json`, e.g. `"layer_name_map": {"gnd": "l2"}`.
4. Check the pairs in the info panel. Pairs below 50 % are marked "check!". `N` / Shift+`N` steps through the pairs one at a time.
   To fix a pair, right-click a layer › *Diff: Pair With*.
5. **Step 2:** drag a rectangle around the area to compare. The output folder gets a new sub-folder
   `GerberDiff_<red VPC>_vs_<green VPC>_<date>` containing:
   - one PNG per pair, with a header showing the legend (orange = overlap, red = only in the red design,
     green = only in the yellow design) and the areas;
   - `report.html`, with all images sorted by amount of difference;
   - `report.csv`, with the same data.

*Diff › Exit Diff Mode* restores the original colours.

### Settings

The **Settings** menu holds:
- the diff output folder (default `Documents\GerberView Diff`);
- whether to ask for a folder on every export;
- whether to open the folder after an export;
- the diff image resolution (2000–12000 px).

Settings are saved in `%AppData%\GerberView\settings.json`.

### Known limitations

- RS-274D (Gerber without embedded apertures), ODB++, IPC-2581 and DXF are not supported.
- Gerber knockout (KO) and Excellon canned cycles (G32/G33, G87, M25 pattern repeats) are not supported.

---

## Licenses

- GerberView source: your company's.
- stb_truetype, stb_image, stb_image_write: public domain / MIT (Sean Barrett).
- Go fonts: BSD license, © Bigelow & Holmes (see `third_party/gofont/README`).
