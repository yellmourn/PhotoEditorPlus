# PhotoEditorPlus – notes for Claude

- Owner does not code. Claude writes everything; the owner tests installers from GitHub Releases.
  Explain changes in plain, non-technical language.
- Native Windows app: C++17 + Qt 6 Widgets. Must keep working on Windows 10 (1809+).
- CI (`.github/workflows/build-windows.yml`) builds on windows-latest with Qt 6.8.3 MSVC, bundles the
  MSVC runtime, builds an Inno Setup installer and publishes a release on every push to `main`.
- Code must also compile with Qt 6.4 (used for local compile checks on Linux in cloud sessions).
- Own branding only: no Adobe names, icons or artwork.
- Layout: `src/` app code, `src/panels/` dock panels, `resources/` icons (SVG) and app icon, `installer/` Inno Setup script.
- Layers: `Layer` tree (children index 0 = bottom), `Compositor` renders tiles in float with all blend modes,
  `PsdFormat` reads/writes PSD/PSB. Adjustment/fill layers and layer effects are parsed but not rendered yet.
- Self-checks: configure with `-DPEP_BUILD_TOOLS=ON`, run `layerops` (layer ops + PSD round trip) and
  `psdtool <in> <out.png> [out.psd]`. Sample PSDs: psd-tools repo `tests/psd_files/` via raw.githubusercontent.com.
- Undo: `Document` keeps up to 50 snapshots of the layer tree (`Layer::shallowClone`, pixel data shared
  copy-on-write). Every change must end with `doc->commit(name)` (or a Document method that records history).
  Undo rebuilds `Layer` objects, so never keep `Layer*` across an undo.
- Tools live in `src/tools/` (one `Tool` subclass each, created by `CanvasView::currentTool`), settings in
  `ToolSettings`, per-tool options UI in `OptionsBar`. Pixel/geometry ops in `ImageOps`, dialogs in `src/dialogs/`.
- Don't use `QKeySequence::Undo` (on Windows it includes Alt+Backspace, which is Fill with Foreground).
- UI pieces: `HomePage` (start screen, hides panels via `MainWindow::showHome`), `ScrubField` (compact number field:
  scrub label, typed value, pop-out slider; use it for option/panel numbers), `BrushPicker` (size/hardness popup),
  `NewDocumentDialog` (preset gallery; recent/saved presets in QSettings `newDoc/*`). Tabbed docks hide their title bar
  (`MainWindow::updateDockTitles`). Bump `kStateVersion` when the default dock layout changes.
- Build: CMake object library `pepcore` globs `src/**/*.cpp` (all but main.cpp); app and dev tools link it, so new files
  only need `cmake .` again.
- Brush tools: one engine `tools/PaintTool` (dynamics, sampled tips, retouch kinds); presets in `BrushLibrary`
  (.abr import untested on real files), panels in `panels/BrushPanels`.
- Preferences: `Preferences::get()` (struct `Prefs`, saved via the PEP_PREFS X-macro, `changed()` signal);
  dialog `dialogs/PreferencesDialog`. Shortcuts: `Shortcuts` (menu path ids + tool letters, QSettings overrides),
  editor `dialogs/ShortcutsDialog`. View extras (rulers/guides/grid/snap) live in `CanvasView::viewOptions()`.
- Type: `TextEngine` (TextData = text + style runs + paragraph styles + transform + warp; TextLayout lays out with
  QTextDocument at the document dpi, vertical type by hand). `Layer::text` holds it; layer pixels are the rendered
  text. `TextTool::currentData` applies Move-tool offsets (rasterOffset). Tools that paint ask to rasterize
  (`ToolUtil::paintableLayer`). PSD: our data in a `pepT` JSON block; Photoshop `TySh` is parsed into editable text.
  While typing, `Tool::capturesKeyboard()` makes CanvasView take every shortcut.
