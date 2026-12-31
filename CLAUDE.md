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
  Brush strokes are stored as changed 128 px tiles (`HistoryPixels`, `HistoryEntry::packed`; the entry's own layer image
  is then empty): read a step through `stateAt()`/`unpacked()`, never `history()[i].root` pixels. `beginStrokePixels` +
  `commitRegion(..., true)` let a stroke paint without copying the layer. Panel previews use `quickThumb` (QuickThumb.h) and
  must not do long work in one go after a stroke; `PEP_BENCH_PAINT=20 PEP_BENCH_PAUSES=20` prints press/release/pause times.
- Tools live in `src/tools/` (one `Tool` subclass each, created by `CanvasView::currentTool`), settings in
  `ToolSettings`, per-tool options UI in `OptionsBar`. Pixel/geometry ops in `ImageOps`, dialogs in `src/dialogs/`.
- Don't use `QKeySequence::Undo` (on Windows it includes Alt+Backspace, which is Fill with Foreground).
- UI pieces: `HomePage` (start screen, hides panels via `MainWindow::showHome`), `ScrubField` (compact number field:
  scrub label, typed value, pop-out slider; use it for option/panel numbers), `BrushPicker` (size/hardness popup),
  `NewDocumentDialog` (preset gallery; recent/saved presets in QSettings `newDoc/*`). Bump `kStateVersion` when the default dock layout changes.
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
- Color (Step 10): `Channels` (modes, alpha channels, palettes, proofing), `panels/ChannelsPanel`, `dialogs/ModeDialogs`,
  `MainWindowColor`. Ctrl+Y = Proof Colors (redo is Shift+Ctrl+Z only); Ctrl+2.. = channels.
- Filters: one `Filters::Def` per filter (`Filters.cpp` built-ins, `FilterGallery.cpp` "Gallery/<group>" effects,
  `FilterCorrections.cpp` lens correction/liquify/puppet). Helpers in `FilterUtil.h` (use `util::kPi`, never M_PI).
  Menu wiring and `runFilter` (dialogs, smart filters, Last Filter, action recording) in `MainWindowFilters.cpp`.
  Smart filters store `{id, name, params, enabled, opacity}` on `SmartObjectData::filters`. Alt+Ctrl+V = Vanishing Point.
  `layerops` env: `PEP_FILTER_SHEET=<img>` writes every filter to /tmp/fs, `PEP_BENCH=1` times them.
- .8bf plug-ins: `Plugins` scans the app's `Plug-ins` folder + Preferences folder through the Windows-only helper
  `plughost/pep8bf.cpp` (no Qt, separate process, built only on Windows), registered via `Filters::registerExternal`
  as ids "8bf:<category>/<name>", params {"data": base64 plug-in settings}. Untested with real plug-ins.
- Actions: `ActionManager` (QSettings, JSON import/export), `panels/ActionsPanel`, `MainWindowActions.cpp`
  (generic menu recorder, playback, File > Automate > Batch). Menu actions that record themselves set `pepSelfRecord`.
- Animation: `Anim` (Animation.h) frames on `Layer::anim` of the root (undo covers it, PSD meta "anim"),
  `panels/TimelinePanel` (bottom dock), animated GIF read via QImageReader, written by `GifWriter`.
- Export/print (`MainWindowExport.cpp`): Quick Export, Save for Web (`dialogs/SaveForWebDialog`), artboards/layer comps/
  layers to files, Print (Qt PrintSupport). `FileFormats` lists writable formats (PSB, Targa, PDF, ICO...). PSB writing
  uses `t_writePsb` in PsdFormat (64-bit lengths, 32-bit RLE counts).
- Batch C modules: `WarpMesh` (Edit > Transform > Warp), `ContentAware` + `MainWindowContentAware` (fill/move/scale),
  `AtnImport` (.atn), `tools/PuppetTool` (on-canvas Puppet Warp, falls back to the filter dialog), `Video`/`VideoIO`
  (clips on the root anim JSON "video", Media Foundation read/write on Windows only, `panels/VideoTimeline`,
  `MainWindowVideo`), `HighBit` (16-bit: `Layer::hi` RGBA64 beside 8-bit pixels, `Compositor::render16`, PSD depth 16).
- 2023-style workspace: `MainWindowWorkspace.cpp` (Essentials/Painting/Photography/Motion layouts, `PanelStrip` icon
  column, command search Ctrl+F, screen modes F), `panels/AdjustmentsPanel` (icons + presets), `ContextTaskBar`
  (floating bar on CanvasView, QSettings ctb/*), `Theme::darkTitleBar`.
- Batch D modules: `WindowFrame` (frameless window: icon + menus + caption buttons on one line; `PEP_CUSTOM_TITLEBAR=1`
  previews it on Linux), `MainWindowLayerMenu` (layer right-click menu), `ToolPresets`, `GradientLibrary`,
  `FilterMore.cpp` (3D bump/normal maps, Blur Gallery, Camera Raw, Lighting Effects, render/video filters),
  `MainWindowEditExtras` (Paste Special, Matting, Perspective Warp via `dialogs/PerspectiveWarpDialog`),
  `Annotations` (samplers, notes, counts, ruler, measurement log in `doc->meta()`), `tools/AnnotateTools` (Color Sampler,
  Ruler, Note, Count, Perspective Crop, Frame, Art History Brush), `panels/LibraryPanels` + `MainWindowLibrary`
  (Gradients/Patterns/Shapes/Styles/Glyphs/Char+Para Styles/Tool Presets/Clone Source/Notes/Measurement Log docks),
  `PhotoMerge` + `MainWindowPhoto` (auto-align/blend, Photomerge, HDR, focus/stack modes), `MainWindowAutomate`
  (Contact Sheet, Image Processor, Scripts: .pepscript = one menu path per line, Variables/Data Sets from CSV).
  CharStyle has OpenType bits/stylistic set/variable axes (applied only on Qt >= 6.7, `openTypeSupported()`).
- Formats: `ExtraFormats` reads TGA/DDS (BC1-5, BC7)/BLP/RAW embedded preview/SVG; on Windows also HEIC (bundled
  libheif) and AVIF (bundled libvips) from the `codecs/` folder (copied next to the exe by CI) and anything WIC
  decodes (JPEG XR...). RAW files open in the Camera Raw filter unless `m_quietOpen` (batch tools) is set.
- Panels: `PanelArea` (right-side QDockWidget `m_panelAreaDock`) holds every panel except the Timeline: columns of tab
  groups, folded icon columns (« / ») with one flyout at a time, grip bars, ≡ menus, tab/group drag to dock or float.
  Layout JSON in QSettings `panels/layout`; workspaces in `workspaceLayout()` (MainWindowWorkspace.cpp). The old
  QDockWidgets stay as hidden handles (title = panel name): use `showPanel(dock)` / `isPanelShown` / `hidePanel`,
  never dock->show().
- Menus: commands are made in `createMenus` and its helpers and get their ids there (never change an id: shortcuts, actions, lessons and
  help use it). `MainWindowMenus.cpp` then puts them in their final order (one readable list: submenus, the AI menu that only shows when
  offline AI is installed, the 3D menu); a new command needs a line there. In texts, name the menu where the command *stands*
  (`Shortcuts::menusOf`), not its id. Check: `PEP_ONLY_LOOKS=1 layerops` (`PEP_MENU_TREE=1` prints all menus).
- Batch E modules: `CrashLog` (crash/error reports in AppLocalData/CrashReports, `CrashLog::Application` catches
  exceptions, `CrashLog::note` breadcrumbs, test env `PEP_TEST_CRASH=crash|throw`), `AutoSave` (recovery PSDs in
  AppLocalData/AutoRecover, test env `PEP_AUTOSAVE_SECONDS=2`), `DocArea` (replaces the document QTabWidget: panes for
  Window > Arrange n-up/tile, floating `DocWindow`s; keep using the QTabWidget-like API on `m_tabs`), `StyleLibrary`
  (style presets), Layer Style extras (`moreDropShadows`... on LayerStyle; the dialog has + buttons), History snapshots +
  non-linear history in `Document` (Prefs history*), saved workspaces in QSettings `workspaces/<hex name>`,
  `MainWindowCanvasMenu` (right-click canvas menus, pen eraser end, Layer via Copy/Cut), pen tilt/rotation/wheel on
  `ToolEvent`, `BlurGallery` + `tools/BlurGalleryTool` (on-canvas Blur Gallery, filter id "blurGallery").
  PanelArea uses `PanelClip` instead of QScrollArea (a QScrollArea there caused a layout recursion crash). Panels can
  add ≡ menu items with a public slot `fillPanelMenu(QMenu*)`. Ctrl while dragging disables snapping (`makeEvent`).
- Batch F modules: `ColorProfiles` (Little CMS 2 vendored in `third_party/lcms2`, static lib `lcms2`): profile list
  (built-ins + Windows colour folder + AppData/Profiles), Color Settings (QSettings color/*, cached; `setSettings`),
  RGB transforms, `Cmyk` lookup converters (`workingCmykRef()` for per-pixel use), monitor profile, PNG/JPEG ICC read/embed.
  Empty ICC = sRGB. `ColorSetup::cmykIcc` = CMYK document profile (empty = working CMYK); CMYK docs keep sRGB pixels.
  Dialogs in `dialogs/ColorSettingsDialog` (Color Settings, Assign/Convert, mismatch/missing questions via the doc property
  "pepProfileQuestion", asked in `MainWindow::askAboutProfile`). `PaintTool` paints 16-bit documents at 16 bits (`m_hi16`).
  BC6H DDS in ExtraFormats. Status bar readout in `MainWindowStatus.cpp`. Reference files in `tests/fixtures`
  (layerops gets `PEP_FIXTURES`); `PEP_CMYK_ICC=<icc>` runs a real-CMYK-profile check.
- Batch G modules: `MathExpr` (sums in ScrubField; double-click label resets, PageUp/Down ±10), `RawMath.h` (Camera Raw
  maths shared with the Light / Color & Vibrance / Clarity & Dehaze / Grain adjustments; AdjKind values after HDRToning).
  Clarity layers get a quarter-size blurred "guide" of everything below (Compositor `prepareGuides`, thread_local
  `t_stopAt` render, cached on `Layer::adjGuide` by a hash of the layers below). `tools/MaskBrushTools` (Selection Brush,
  Adjustment Brush = paints an adjustment layer's mask, makes one with a black mask if needed). ContextTaskBar modes
  (Mask/Type/Crop/Gradient, commands run in `MainWindow::attachTaskBar`, `maskCommand`). GradientTool keeps the last
  gradient live (redrawn from saved pixels while its key matches). PaintTool pulled-string smoothing (`dyn.pulledString`,
  catchUp, smoothZoom) and wrap-around painting when `viewOptions().patternPreview` (View > Pattern Preview).
- Batch H+I modules: split view (`CanvasView::setSplitView`, before = history source state), Blend If (`Layer::blendThis/
  blendUnder`, Compositor `applyBlendIf`, PSD blend ranges, `BlendIfSlider`), onion skins (`Anim::onionSkin`, drawn in
  CanvasView), History thumbs/compact (QSettings history/*), ParaStyle list/direction, dynamic text codes
  (`TextEngine::expandDynamic`), `dialogs/FontBrowserDialog`, `MainWindow::exportAs` (scales table), Wavelet Sharpen,
  Swatches recent row (QSettings swatches/recent), `dialogs/ReferenceImageWindow` (View > Reference Image).
  (GPU canvas: see the GPU batch notes below.)
  LibRaw vendored in `third_party/libraw` (static lib `libraw`, USE_X3FTOOLS): `RawDecode` (16-bit sRGB), ExtraFormats
  falls back to the embedded preview. `CameraRaw::develop` = Camera Raw engine (8/16 bit, all sections; filter id
  "cameraRaw" uses it), `dialogs/CameraRawDialog`; RAW opens there (Cancel closes the file, OK = "Open").
  Type on a path draws shaped glyph runs (`PGlyph`). `VideoFFmpeg` drives a bundled ffmpeg/ffprobe (CI downloads the
  BtbN GPL shared build into `ffmpeg/` next to the exe; Linux uses an installed one; `PEP_NO_FFMPEG`).
- Batch J modules: `Clones` (Layer::cloneOf/cloneDelta, synced in Document::structureChanged, PSD own["cloneOf"]),
  nested adjustments (params["stack"] on an adjustment layer, `Processor::canNest`, PropertiesPanel `buildNested`),
  Smart Filter Inspector (`SmartObjects::setStepHook`, filter "blend" key), linked smart objects
  (`SmartObjectData::linkedPath/linkedTime`, MainWindow `checkLinkedFiles` timer every 2 s, `linkedAction`),
  `XcfFormat` (GIMP .xcf reader; fixtures tests/fixtures/gimp*.xcf made with GIMP 2.10), `Cage` + `tools/CageTool`
  (Edit > Cage Warp, filter id "cageWarp"), `FilterRemove.cpp` ("removeWires", "relight").
- Painting speed: `Document::refresh(rect)` exposes the rect as `changedRect()` while imageChanged() is sent; CanvasView
  repaints only that part during a PaintTool stroke (GPU tiles marked dirty), and strokes end with `commitRegion` (no full
  re-render). Full-image listeners must throttle (Navigator: 150 ms timer). Timing hook: `PEP_BENCH_PAINT=<moves>`
  (+ `PEP_BENCH_STROKES=<n>`) on the app with a file argument prints ms per move/stroke and quits.
- Batch K modules: `XcfFormat` also writes .xcf (`Xcf::write`, notes via `Document::saveNotes()`), `Layer::linearBlend`
  (GIMP linear-light layers, Compositor `blendBufferLinear`, PSD own["linear"]), `tools/RelightTool` (on-canvas Relight),
  `WireRemoval.h` (find/remove wires: curve-following across busy areas, Content-Aware fill there; used by filter
  "removeWires" and `WireBrushTool` in RetouchTools), Clarity guides patched in place (`Layer::adjGuideRaw`,
  `adjGuideStructKey`, Compositor `updateGuide` with `s_renderArea`), Blur Gallery smart filters re-edited on canvas
  (`MainWindow::reeditBlurGallery`, `m_blurReedit`), Adjustment Brush "Onto: Layer Pixels" (`adjBrushPixels`),
  PropertiesPanel Document page (`buildDocument`, uses `findMenuAction` via `setActionFinder`), Image > Trim
  (`MainWindow::trimDocument`). Prefs.useGpu is unused now (old switch).
- GPU batch (Qt RHI, needs Qt >= 6.6 + Qt6::GuiPrivate, define PEP_HAVE_RHI; Qt 6.4 builds the processor path only):
  `gpu/GpuDevice` (Gpu::Api Automatic/D3D11/D3D12/Vulkan/OpenGL/Off = Prefs.gpuApi, shared QRhi on the main thread,
  crash guard QSettings gpu/starting -> gpu/bad, `Notifier` aboutToReset/changed), `gpu/GpuCanvas` (own QWindow in a
  window container on CanvasView's viewport: 2048px tiles per zoom level, only changed rects uploaded, overlay texture;
  keys re-injected to the top-level window), `gpu/GpuCompute` (`usable(pixels)`: main thread, >= 1 MP unless
  PEP_GPU_FORCE, Drawing Mode not Basic; `Job` = storage buffers + compute passes + one read-back; blur, variableBlur,
  radial/surface blur, composite (Compositor::renderOnGpu, pools kept between calls), meshWarp (WarpMesh::warpImage)),
  `CameraRaw::developOnGpu` (8-bit; the dialog runs it on the main thread). Every GPU function returns false/null when it
  can't run and the caller does the processor version. Shaders: resources/shaders/*.comp|vert|frag, compiled .qsb files
  committed, rebuild with `tools/build-shaders.sh <qsb>` (LC_ALL=C.UTF-8), then regenerate resources/shaders.qrc.
  Binding modes must match the shader (readonly 'r', writeonly 'w', both 'b') or D3D11 fails. D3D11 also needs Dynamic
  uniform buffers in 256-byte steps and never one buffer in two slots of a step (Job::run refuses it); otherwise it
  silently skips the work. gpucheck fails a check when `GpuCompute::jobsDone()` didn't grow (card didn't do it).
  Checks: `gpucheck [d3d11|d3d12|vulkan|opengl]` compares GPU vs processor (CI runs d3d11/d3d12 on WARP);
  env PEP_GPU_API, PEP_GPU_SOFTWARE, PEP_GPU_FORCE, PEP_GPU_DEBUG, PEP_GPU_VSYNC, PEP_NO_GPU, PEP_TIME_RAW.
  Local Qt 6.8 for RHI checks: micromamba env /opt/qt68 (conda-forge qt6-main + mesa lavapipe), build dir /tmp/b68;
  run with LD_LIBRARY_PATH=/opt/qt68/lib, VK_ICD_FILENAMES=lavapipe icd, QT_XCB_GL_INTEGRATION=none for Vulkan.
  Brushes, Liquify and Cage stay on the processor (they redraw small areas; ~1 ms per brush move).
- Batch Setup: the installer is our own Qt program `setup/` (target PEPSetup, not in pepcore): `SystemCheck` (CPU, RAM,
  DXGI card + VRAM, QRhi probes per API, disk), `Installer` (copy from the folder beside PEPSetup.exe or env
  PEP_SETUP_SOURCE, install-files.txt list = the only files uninstall deletes, HKCU Uninstall\PhotoEditorPlus key,
  shortcuts via IShellLink, Open-with entries, first settings prefs/gpuApi + prefs/memoryPercent + setup/aiTier +
  setup/uiStyle; replaces the classic Inno entry {6C1E...}_is1), `SetupWindow` (frameless pages; install/update/uninstall).
  `--uninstall` copies PEPSetup + every DLL it has loaded from its folder to %TEMP% (never a hand-kept list) and reruns with `--uninstall-from <dir>`. Shipped as one file by
  `installer/SetupBootstrap.iss` (Inno unpacks dist to {tmp}\pep, hides itself, runs PEPSetup); the classic
  `PhotoEditorPlus.iss` still builds as PhotoEditorPlus-Setup-Classic. CI writes dist\version.txt. On Linux the setup
  runs against ~/.local/share/PhotoEditorPlus-test-install for screenshots. Every page must fit the fixed 980x640 window (a page that
  needs more height gets squashed and can make the window grow on Windows): `SetupWindow::layoutProblem()`, checked by `PEPSetup --selftest`,
  which also runs the installed uninstaller for real (`--uninstall --check <report>`, no Qt on the PATH).
  With a copy on the PC the first page is `pageInstalled` (`Setup::compare`: older = update, same = repair, both + change options + uninstall; newer = only
  Finish). Update and repair (`startDirect`) skip every page and keep what is installed (`installedAiTier`, shortcut, "Open with", no settings written); only
  half-present AI packs are downloaded. The editor's update window starts the installer with `/PEPUPDATE` (-> `PEPSetup --update` = no first page).
- User agreement: installer/agreement.txt (ASCII; shown by both installers, copied to "User Agreement.txt"). Nothing installs before both boxes (agree, 18+)
  are ticked: `SetupWindow::startInstall` holds the line. Remembered in QSettings `setup/agreementVersion`, so updates ask only once; raise `kAgreementVersion`
  when the meaning changes. It must never limit what the GPL allows (section 6 of the text): no rules about who may run, change or share the program.
- Batch L (high bit depth): `Layer::hi` is RGBA64 in 16-bit docs and Format_RGBA32FPx4_Premultiplied (gamma-encoded floats,
  may exceed 1.0) in 32-bit docs (`HighBit::setHi/mergedHi/mergedFloat/pixelF`, `HighBit::fromLinear/toLinear` = gamma 2.2;
  HDR files store linear light). `Compositor::render32`, `renderView` (32-bit preview exposure, status bar slider,
  `setViewExposure`; files use `Document::composite8()`). Filters get deep pixels through `HighBit::FilterScope` hooked into
  `Filters::util::toF/fromF` (filters that write scanlines directly stay 8-bit there). `HdrFormats` = own OpenEXR (scanline,
  none/RLE/ZIPS/ZIP; no PIZ/tiled), Radiance .hdr, PFM; 32-bit PSD (Lr32, ZIP-predict layer channels, raw merged), float TIFF,
  GIMP float .xcf. PaintTool paints/smudges/clones/heals deep (`pxFromDeep/pxToDeep`, `RetouchOps::healDeep`, t_pxMax).
  Gray profiles: `ColorSetup::grayIcc` (empty = numbers as they are); Grayscale pixels keep the shown grey, files store
  `ColorProfiles::grayLut` device values (save PNG/JPEG/TIFF/PSD, open, Assign/Convert in `profileCommand`); Dot Gain 10-30%.
- Batch M (Camera Raw): `LensProfiles` = Lensfun database (resources/lensfun/*.xml via lensfun.qrc in pepcore, CC BY-SA,
  comments stripped) read by our own code: lens/camera lookup (`findLens` token match + focal range + crop), `Correction`
  (ptlens/poly3/poly5 distortion with auto zoom, linear/poly3 TCA, pa vignetting; Lensfun coordinate maths), shot info from
  `RawDecode::lensInfo` (LibRaw) or a small EXIF reader (`fromExif`, JPEG/TIFF). Camera Raw params: lensProfile, removeCA,
  lensModel/lensFocal/lensAperture/lensCrop, lensDistortionAmt/lensVignetteAmt (100 = profile). Masks: params["masks"]
  (components linear/radial/brush/luminance/color with add/subtract/intersect, geometry in document fractions, local adj keys
  in `CameraRaw::localKeys`, ranges look at the incoming colours). Crop: cropL/T/R/B + cropAngle, only when a RAW file opens
  (`setCropAllowed`); MainWindow::openFile crops the document with `ImageOps::perspectiveCrop` (remapLayers keeps 16/32-bit
  `Layer::hi`). Lens profiles and masks always run on the processor (developOnGpu returns null). Use 4-point polygons with
  `QTransform::quadToQuad` (QPolygonF(QRectF) has 5 points and fails).
- Batch N (video): `Audio` (Audio.h: clips in the video JSON "audio" array {id,name,path,s,ip,d,vol,fi,fo,mute,link}, decoded by
  FFmpeg (`VideoFFmpeg::readAudio/hasAudio`) or our WAV reader to 48 kHz stereo floats, cached; `mix`, `writeWav`,
  `Player` = Windows waveOut (winmm), silent elsewhere). A video's sound comes in linked to its layer (moves with it in
  `Video::setClip`; PSD remap of "link"). Render Video muxes a mixed WAV (`VideoFFmpeg::write(..., audioWav)`). Playback in
  TimelinePanel follows a clock (`m_clock`). Transitions: `Video::Transition` per clip end (JSON "ti"/"to"/"tc"),
  `Video::stateAt` -> transient `Layer::timeFx` (wipe/iris/tint) applied in Compositor `applyTimeFx` (GPU path bails);
  cross fades hold the clip that ends (`neighbour`, `crossLength`). PSD frame animations: resource 4000 "mani"/"AnDs" +
  layer "shmd"/"mlst" read in `importPsdFrames` (when our own "anim" meta is absent) and written on save
  (`psdAnimResource`, `psdLayerStatesBlock`, lyid); fixture tests/fixtures/ps-frame-anim.psd (made with ag-psd).
- Batch O (workspace styles): `UiStyle` (0 Standard, 1 GIMP, 2 Krita, 3 Affinity, 4 Paint.NET = installer order; menuKeys/toolKeys/
  panelLayout(style)/toolCells), Prefs.uiStyle (falls back to QSettings setup/uiStyle; QSettings ui/appliedStyle = last laid out).
  `MainWindowStyle.cpp`: applyUiStyle, arrangeMenus (moves/renames the standard QMenus, never rebuilds them; GIMP/Krita Tools
  menu), Krita `PopupPalette` on right-click (Shift+right-click = menu).
  Shortcuts: per-style key maps over the standard keys (claimed keys removed from other commands), overrides saved in
  QSettings group shortcuts-style<N>, "Keys/..." extras (swap/default colours, command search, screen mode), findCommand(id)
  (use it, not menu walking: menus move). Non-Standard styles use direct tool keys (each key cycles its tools).
  `PEP_DUMP_MENUS=<file>` on the app writes every menu command id and its standard keys.
- Offline AI batch: separate helper `aiworker/` (target PEPAIWorker = PhotoEditorPlus.AIWorker.exe, loads ONNX Runtime 1.24
  at run time from `<dir>/{cuda,dml,cpu}` engine folders: PEP_AI_ENGINES, AppLocalData/AI, appdir/ai; `--probe`), talks to the
  editor over QLocalSocket (`ai/AiProtocol`, `ai/AiClient` singleton, `runWithProgress`). Tasks in aiworker/Tasks.cpp (subject,
  object = SAM 2.1, inpaint = LaMa, upscale = Real-ESRGAN tiles, depth = Depth Anything V2) and Diffusion.cpp (generate =
  SD 1.5 / SD 2 inpainting fp16, DDIM, CLIP BPE in Tokenizer.cpp). Catalog resources/ai/models.json (made by
  tools/ai/make_catalog.py, pinned HF commits + sha256; packs t0..t3 + "cuda" engine pack with archive `keep` lists).
  `ai/AiPacks` = download/verify/import/remove (used by setup and `dialogs/LocalModelsPage`, Preferences > Local Models).
  Editor side: `ai/AiEdit` (subject/object masks, removeArea with ContentAware fallback), `tools/AiTools` (Object Selection,
  Remove Tool), MainWindowAi.cpp (Upscale, Generative Fill/Expand, `ensureDepthMap` for Relight "depth" -> `Filters::setDepthMap`).
  Setup: aiTier 0 = Core-Only (skips `isAiFile`: worker + ai/), tiers from `Setup::aiTiers()` (catalog), downloads after install,
  writes hardware_profile.json (`Setup::hardwareProfile`); SystemCheck.cpp is also compiled into pepcore. Checks: layerops (catalog +
  file:// pack installs; PEP_AI_TEST=1 with tests/ai/make_test_models.py), `aitool --selftest` (CI, PEP_AI_ENGINE=cpu|dml).
- Batch P (safe PSD files): `PsdNative` writes/reads Photoshop's own blocks (TySh type, vector shapes, smart objects, adjustments, effects,
  locks, mask density/feather, guides); `PsdKeep.h` carries blocks we don't understand through a save; `PsdDescriptor.h` = descriptor
  helpers. Our own meta still wins on open; `Psd::setIgnoreOwnData` tests what others see. `Psd::lostOnSave(doc)` feeds
  `MainWindow::askAboutLosses`. `PhotoInfo` = author/EXIF/XMP kept in PSD/JPEG/PNG. `dialogs/MissingFontsDialog`.
  Checks: `tests/PsdChecks.cpp` (in layerops), fixtures `tests/fixtures/psd-tools/`.
- Batch Q (basics): `LayerTransform` moves/scales whole layers (pixels, type, shapes, smart, 16/32-bit, masks) and is used by the
  Transform tool (several layers/groups at once), Image Size and canvas turns: use it rather than remapping pixels by hand.
  `Document` multi-layer calls (`selectedTopLayers`, `setSelected...`, `arrangeSelected`, `ungroupSelected`, `replaceWith` = Revert).
  Locks: `Layer::locks` + `isLocked(flag)` (checks parent groups); anything that paints must go through `ToolUtil::paintableLayer`
  and `ImageOps::KeepTransparency`. Masks: read through `shownAt` after `prepareSoft()` (density/feather). `Resample` = resizing
  methods at 8/16/32 bits. `Fade` compares the last two history states. Commands in `MainWindowBasics.cpp`; layer filter row and
  Isolate in LayersPanel. Checks: `tests/BasicsChecks.cpp`.
- Properties panel: `PropertiesPanel.cpp` (document, adjustment, fill, shape, mask pages) + `PropertiesLayer.cpp` (Transform, type, smart
  object, artboard, several layers, align, quick actions). `LayerGeometry` = size/position/angle as numbers (measure/apply; live shapes
  stay live, artboards change their frame only). Pages are rebuilt only when `pageKey()` changes; otherwise `m_loaders` refill the
  controls. Its Character/Paragraph sections are the real panels in compact form. Checks: `tests/PropertiesChecks.cpp`
  (`PEP_ONLY=properties layerops` runs just these; `PEP_SIZE_SHOTS=<dir>` = pictures). "Constrain proportions" = `proportionBox(key, standard)`.
- Color Picker (`ColorPickerDialog`): `m_color` always carries a hue, also for black/white/greys (`withHue`); Qt's own hue is -1 there.
  Checks: `tests/PickerChecks.cpp` (`PEP_ONLY=picker layerops`).
- Batch R+S (selections + photo work): `Matting` (hair-fine edges, focusMap/focusMask), `Cutout` (where a mask goes), `SkyReplace`,
  `dialogs/MaskCanvas` (picture + mask preview used by all these windows), `SelectAndMaskDialog`, `PhotoSelectDialogs` (Focus Area,
  Sky, Find Distractions, Content-Aware Fill), commands in `MainWindowSelect.cpp`. AI pack "t0s" = scene (DETR panoptic) + noise removal.
  Camera Raw: `CameraRawPrep` runs first (noise -> lens -> fringes -> spots -> geometry; cache of 3), Upright = `findLines`/`solveUpright`,
  presets/snapshots/remembered settings in `CameraRawPresets`, dialog extras in `CameraRawExtras.cpp` (filmstrip: `forFiles`).
  `LensBlur` + `LensBlurDialog` (params engine 2; without it the old blur runs, for saved smart filters; depth map stored in params).
  `PhotoInfo` reads/writes author + camera notes in JPEG/PNG/TIFF/WebP/HEIC/AVIF/JXL/PSD (kept on root `psdKeep->resources`; replace the
  whole PsdKeep, never edit it), `ExifData` = EXIF/TIFF tags, `FileInfoDialog`. `BoxFormats` = HEIC/AVIF container written by us around
  FFmpeg's x265/libaom output, JPEG XL through libjxl. OpenEXR reads everything but DWA, deep and subsampled files.
  Checks: PhotoChecks, RawChecks, FileChecks (`PEP_ONLY_PHOTO|RAW|FILES=1 layerops`), fixtures `tests/fixtures/exr`.
- Batch T (type + shapes): `TextFlow` (type inside a shape, wraps to its outline), `Spell` (vendored Hunspell in `third_party/hunspell`,
  dictionaries in resources/spell), `dialogs/TextSearchDialogs` (Find and Replace, Check Spelling), `MatchFont`, `MainWindowTypeExtras`
  (text to work path/shape/frame, own custom shapes), Curvature Pen = Pen variant 5, `GradientDef` + `GradientDialog` (midpoints,
  smoothness, noise). Checks: `tests/TypeChecks.cpp` (`PEP_ONLY_TYPE=1 layerops`).
- Batch U (web + automation): `Slices` (on root `Layer::slices`, PSD resource 1050, web page export), `ImageAssets` (layer names like
  "logo.png" keep files up to date, `Watcher`), `PhotoSplit`, `ArtboardTool`, `SliceTools`, commands in `MainWindowWeb.cpp`.
  `Script` = .jsx scripts in a QJSEngine: the objects scripts see are JavaScript in `resources/scripts/dom.js` on top of the small
  `ScriptHost` in Script.cpp; the program side is the `Script::App` callbacks (`MainWindow::runJsx`). No ScriptUI windows, no starting programs.
  Actions: steps play through `playStep`/`playSteps` (return what went wrong, no message boxes); step types "if", "stop", "script";
  `BatchJob` + `runBatch` serve Batch and droplets (`--droplet <job.json> files...`; jobs in AppData/Droplets, a .lnk on Windows).
  `m_unattended` > 0 = collect problems instead of showing windows. Tool bar: `toolGroups()` is the current layout (`ToolLayout`,
  QSettings toolbar/layout; last group may be `extra` = under the ⋯ button), `defaultToolGroups()` the standard one: tools go by name.
  Checks: `tests/WebChecks.cpp` (`PEP_ONLY_WEB=1`), `tests/AutomationChecks.cpp` (`PEP_ONLY_AUTO=1`).
- Batch V (more offline AI): worker tasks "edit" + "generate" with spec engine "flux2" (`aiworker/Flux.cpp`, FLUX.2 klein 4B, 4 steps, Qwen tokenizer),
  harmonize/colorize/faces/face/restoreface/style/names (`aiworker/Neural.cpp`), object3d (`aiworker/Object3d.cpp`, TripoSR + own mesh drawing);
  a job can carry more pictures (`AiClient::run(..., extras)`; Describe a Change sends up to three references). `src/ai/AiMake` = everything between helper and document, always through a `Runner`
  (`withProgress` = window, `Quiet` = previews that keep the dialog alive), so checks can pass a stand-in. Windows: `dialogs/NeuralDialog`,
  `dialogs/RotateObjectDialog`, the rest in `MainWindowNeural.cpp`; `LayerCleanup` = Layer > Clean Up Layers. AI menu entries with data "runtime" show
  whenever the helper is installed and offer Local Models when their pack is missing (`wantsAiPack`).
  Packs: `AiCatalog::tierPacks` decides what setup installs; pack flags `bundled` (aimodels/builtin, shipped in Models/packs/builtin), `old` (SD 1.5/2),
  `extra` (Rotate Object, Local Models only), `replaces`. resources/ai/names.bin = `tools/ai/make_names.py`; resources/ai/styles = our own style pictures.
  Half-precision models are ~100x slower on the processor: tier 0 models must be fp32 or int8. FLUX needs ~11 GB of memory when tried on the processor.
  DirectML can't do Reshape with allowzero=1 and a -1: `withoutAllowZero` (OrtRuntime.cpp) switches the mark off in memory. Its memory blocks stop at
  4 GB (`sideThatFits` in Flux.cpp). Models up to 3500 vramMB move to the processor when the card fails (`Worker::run`, info "ranOnProcessor"; LaMa always does).
  Windows resets a card that works on one job for over 2 s (887A0006), and DirectML sends all steps up to the next one it leaves to the processor
  as one job (from the second run on: the first is slower but cut up by compiling). `aiworker/graphs/` = the FLUX graphs with such stops (`Compress`),
  made by `tools/ai/card_graphs.py`, found by the checksum of the original: a changed model file needs new ones. A reset at the very end gives
  no error but an answer of one single value. After a lost card (`Result::cardLost`) AiClient starts a new helper and tries again: small models on
  the processor, big ones at 768 then 512 (QSettings ai/processorModels, ai/carefulModels). Measured on an RTX 4070 Ti (12 GB): 768 = 47 s with
  opening the models. To try a model on a PC: `PhotoEditorPlus.AIWorker --try <model id> --size N` with PEP_AI_TIMING=1.
  A DirectML check without a graphics card silently runs on the processor: set `PEP_AI_SOFTWARE=1` (WARP; real models take minutes there).
  CUDA pack = several archives (ONNX Runtime + NVIDIA's libraries): an engine counts as installed only with every "keep" file of its pack
  (`engineInstalled`/`engineIncomplete`), so the catalog names each DLL. onnxruntime.dll loads without them and then runs everything on the processor
  without a word: `Runtime::startCuda` opens a one-step model first, and the helper goes on with DirectML when that fails (`cudaProblem`).
  Checks: `tests/AiChecks.cpp` (`PEP_ONLY_AI=1 layerops`; `PEP_AI_REAL=<folder>` with real models), `aitool --selftest` with tests/ai/make_test_models.py.
- Draw a Change (`src/ai/AiDraw`, `dialogs/DrawChangeDialog`, `MainWindow::aiDrawChange`): the image models don't follow marks. Tried with FLUX.2 klein 4B (2026-12): an
  arrow or a color scribble on the picture is only wiped off, or colors the wrong things too. So `AiDraw::draft` carries the marks out itself (outline from "object", gap from
  "inpaint", `recolored`), and the model only finishes: shadows, the repaired background, a rough drawing made real. That last one works when the sentence is "Replace the
  <color words> paint with <what the person wrote>" (told of a "sketch" it took the drawing away; without words it stayed a drawing), so words are required. Moved things
  and drawings go through it in two rounds: asked for both at once it added a second tree and left the painted trunk. A new color never goes
  through the model. `inFront` = what stands in front of a thing that goes away; the gap stops there (a dog in front of a crossed-out bicycle lost
  an eye). klein 9B is the same: it ignores an arrow, and
  finishes well with the same sentences. Not tried with Qwen, nor on a graphics card. Checks: `drawn()` in AiChecks (`PEP_AI_DRAW_SHOT=<png>`).
- A model with a license of its own to agree to (pack `terms` = its text in :/licenses; FLUX.2 klein 9B = t3k, non-commercial only): only in Local Models
  (`imageModelPacks` leaves it out of setup), `dialogs/ModelTermsDialog` asks, `AiPackInstaller::termsAgreed` holds the line for downloads and imports (setup skips such packs on its own page too).
  How a model is shown the empty area of a fill: spec `gapColor`, `fillPlain`, `fillWith`; `fillAdd` = two rounds, first the scene goes on, then the new thing is added (%2 `placeOf`, %3 `roomOf`).
  9B needs those: in one round it left new objects out, cut them off at the edge, or made the area a picture of its own. Try a fill and an expand, with several seeds, for a new model.
- Choice of image models: packs with a `choice` name (FLUX.2 = t2e/t3e, Z-Image = t2z, Qwen Image Edit 2511 = t2q; the last two are `extra`, so the
  tier setting doesn't hide them). `AiClient::chosenModel(task)` = what every job of that task uses (QSettings ai/model/<task>, by name; the best one
  when nothing was chosen), `dialogs/AiModelBox` = the list in the windows, setup's `aiPacks()` = tier packs with the ticked image models.
  Z-Image can't edit (its makers never released that version; look again some day); Qwen Image 2.1 is for non-commercial use only, so 2511 it is.
  Both run with stable-diffusion.cpp through Vulkan (`aiworker/ImageEngine`, spec "engine": "sdcpp"), loaded at run time from `ai/sdcpp`. CI bundles a
  pinned version: its functions and option names change often, so header (`third_party/stable-diffusion`), download and code go up together.
  vulkan-1.dll comes with the graphics driver, vcomp140.dll with us. Checks: `PEP_AI_SDCPP=<build>/fakesd` = a stand-in library (`tests/ai/fake_sd.cpp`),
  used by `aitool --selftest` and `PEP_AI_TEST=1 PEP_ONLY_AI=1 layerops`. Tried for real only on the processor of a cloud machine (2026-12: Z-Image Q8, Qwen as Q3_K_S; fill and change both good), not yet on a graphics card.
  On a graphics card (klein 9B, RTX 4070 Ti, 12 GB): Windows never refuses memory, it puts what doesn't fit outside the card. 9B as Q6_K missed by 500 MB at 1024 and took
  188 s instead of about 20, and turning the numbers into pixels at the end (4 GB) reset the driver even at 768. So: a file that fits (Q4_K_M), `Worker::sideOnCard`
  (spec `workMB` = [MB always, MB per token], measured) makes the picture smaller before it spills, the VAE works in tiles on the card (`PEP_AI_PIECES=1` = also on the
  processor), and a "DeviceLost" in the engine's log counts as a lost card. Its Windows build doesn't
  clean up after C++ errors (no /EHsc): after an error in `vk::Queue::submit` a lock stays taken, and even `sd_ctx_free` aborts. `g_stuck` in ImageEngine.cpp = never
  touch the engine again, a new helper goes on. The stand-in does the same (`touchCard`). Pack `outdated` = files of its earlier version, deleted after an install.
  Z-Image fills with strength 0.8 from the surrounding colors: from pure noise the new part came out paler. `PEP_AI_MAX_RAM=<GB>` for small machines.
- Search by Content (Browse Photos): `ai/PhotoSearch` looks at every photo of the open folder once (helper task "search", SigLIP 2, pack "t0p", always on the
  processor) and keeps a row of 16-bit numbers for each in AppLocalData/PhotoSearch/photos.bin (key = hash of name, size and date: no names, no pictures; typed
  words are never written). It only works while the browser is open, and waits while other AI tools are in use (`AiClient::isQuiet`). `PhotoBrowser::contentSearch` =
  what is typed is looked for in pictures too; the order "Best match" exists only then. Picture half as q4: the 8-bit file finds only half as much.
  minScore/nearBest in the catalog = what counts as found (measured on 1000 COCO photos). Checks: `photoSearch` in AiChecks (PEP_AI_TEST), real photos:
  `PEP_ONLY_AI=1 PEP_SEARCH_PHOTOS=<folder> PEP_SEARCH_WORDS="dog on a beach|red car" PEP_AI_SHOTS=<dir> layerops` with PEP_AI_MODELS/PEP_AI_ENGINES.
- Select by Typing: task "find" (`aiworker/Find.cpp`, SAM 3, pack "t0f", only in Local Models because of its own license), `AiEdit::phrases/findByWords/fittedMask`,
  `dialogs/SelectByTypingDialog` (takes a stand-in finder), `MainWindow::selectByTyping`. The pack holds two readers for the picture: `vision` (half precision, graphics card)
  and `visionProcessor` (8 bits; the other one takes many minutes on a processor), chosen in `find`; the words always run on the processor. Under 5.6 GB of graphics
  memory the editor asks for the processor. Tried for real on a processor only. Test words in `make_test_models.py`: anything is found, "z" isn't.
- Words in photos (Type > Edit Text in Photo; checks: `PEP_ONLY_PHOTOTEXT=1 layerops`, pictures `PEP_PHOTOTEXT_SHOTS=<dir>`, real photos `PEP_PHOTOTEXT_REAL=<folder>` with the
  PEP_AI_* settings): worker task "read" (`aiworker/Reading.cpp`, PP-OCRv6 small, pack t0w) gives lines with four corners. `PhotoText::lift` lays a line flat, tells paper from ink,
  asks `MatchFont`, moves the font's letters until they cover the photo's (place, then slant, then perspective) and says what has to go; plain paper is filled right there,
  busy backgrounds through `AiEdit::removalPatch`. Main thread only (font caches). When letters and font don't agree (`match` < 0.42) it settles for upright letters of the right size.
  `tools/PhotoTextTool` = the canvas side (`setReader` = stand-in for checks); new patches go below type layers that lie on top. `TextData::soften` = blur of a type layer.
- Hide Private Things (Edit menu, `makerCommand("hide")`, checks `PEP_MAKER=hide`): `Privacy` = finding (tasks "faces" with "thorough", "plates" =
  open-image-models' YOLOv9 s in aimodels/builtin/plates, "read") and `cover()` = what goes over one thing: few colors, taken from slightly wrong places, never
  an ordinary blur (that can be undone). `dialogs/HidePrivateDialog` takes a stand-in finder. The helper looks at photos part by part (`closerLooks` in Neural.cpp),
  or small faces are missed. The command also drops previews from the photo's notes (`PhotoInfo::withoutPreviews`): they would still show the faces.
  Real photos: `PEP_ONLY_MAKER=1 PEP_MAKER=hide PEP_HIDE_PHOTOS=<a,b> PEP_MAKER_SHOTS=<dir>` with the PEP_AI_* settings.
- Split into Layers (Edit menu, `MainWindow::splitIntoLayers`): `AiMake::splitLayers` -> worker task "layers" (`Worker::layers` in Flux.cpp, Qwen Image Layered through
  stable-diffusion.cpp, pack t2l; answer = one strip, bottom layer first) -> `LayerSplit` (no AI). The model draws at about 640 px and its colors drift, so `rebuild` takes
  what can be seen from the picture itself and only the hidden parts from the model, works out soft edges against what is behind, and lets only the upper of two
  layers with the same thing keep it. `leftBehind` finds things the model cut out but also left in the background (common with photos); those places go through
  `AiEdit::removalPatch` before `rebuild`. Stacked up, the layers must show the picture again: `LayerSplit::difference`.
  Measured on an RTX 4070 Ti (12 GB) at 640: 20 steps 109 s, "quick" (4 steps with the lora) 52 s, 11 GB. Without a text cfg 4 and cfg 1 give practically the same picture, so
  ImageEngine leaves the second pass out then. The 8-step lora put things on two layers; more layers didn't separate better.
  Sides must be multiples of 32 (at 16 the answer came back stretched), and now and then every layer is empty without an error (tried once more with the next seed).
  Of 9 real pictures 7 came apart well; two flat posters stayed in one piece with 20 steps and did better with "quick".
- Cloud storage: `cloud/CloudService` (shared sign-in with PKCE + local address, requests with retries, downloads, uploads in 10 MiB
  pieces) + `CloudProviders` (Google Drive, Dropbox, OneDrive personal). No keys are in the repo (it is public): the person enters
  their own in `dialogs/CloudDialog` (set-up steps there), kept in QSettings `cloud/<id>/*`, tokens locked with DPAPI (`Vault`).
  `CloudSync` = working copies in AppLocalData/CloudFiles + links.json: documents open/save the copy, then `saved(path)` uploads it
  (anything that saves to `doc->filePath()` must call it); a changed or deleted original leads to `conflict`, unsent copies are retried.
  Use `ExportFiles::docDir(doc)` for default folders, never the working copy's own. UI hooks in `MainWindowCloud.cpp`.
  iCloud has no sign-in for other programs: `ICloudFolders` finds the folder of Apple's Windows app (`folderOnly()` services).
  Checks: `PEP_ONLY_CLOUD=1 layerops` (stand-in server for all three; `PEP_CLOUD_SHOTS=<dir>`); never tried with real accounts.
- Batch W (polish, templates, painting, touch, version history):
  Presets: `PsPresets` reads .abr/.pat/.asl/.grd/.csh/.aco/.atn and Photoshop's own *.psp preset files (`PsPresets::read`/import;
  `dialogs/ImportPresetsDialog`, `MainWindowPresets.cpp`, env `PEP_PS_SETTINGS=<folder>`), `BrushLibrary` has folders, `Patterns` = pattern store.
  Never commit preset files from someone's PC: the repo is public. `PsEvents` plays recorded Photoshop steps we have no own step for (action step
  type "event"). Brushes: real dual brush/texture/transfer engine, `dyn.media` 1 = oil (bristles, paint load), 2 = watercolor (wet edges, bleed).
  `Versions` = a copy of the file at every save in AppLocalData/Versions/<hash>/ (index.json, thinned out over time, Prefs keepVersions, versionsMaxGB);
  `dialogs/VersionsDialog`, `MainWindowVersions.cpp`. After going back the document must count as changed (`setModified(true)`).
  `Templates`: designs written by `tools/templates/make_templates.py` into resources/templates/templates.json (previews: `PEP_TEMPLATE_PREVIEWS`),
  open-licence fonts in resources/templates/fonts (`Templates::loadFonts`), own ones in AppData/Templates, `dialogs/TemplatesDialog`;
  picture frames are filled by double-click with the Move tool or by dropping a file.
  Turned/mirrored view: `CanvasView` works in "flat" coordinates (`toFlat`/`toScreen`/`viewTransform`); tools and overlays never see the turn.
  `screenZoom()` = what the user sees as 100% (Windows scaling). Touch: `CanvasView::touch()` (one finger = tool after 8 px, two = pan/zoom/turn, taps =
  undo/redo, palm ignored after the pen). `Theme::touch(px)` = sizes for "Larger buttons for touch screens".
  `Perspective` (guide in `doc->meta()["perspective"]`, `Follower` bends strokes to the lines), `tools/PerspectiveTool`.
  `Tool::leave()` = the pointer left the canvas (hide the brush circle). `Theme.cpp` draws combo/spin arrows, check boxes and message pictures (ui-*.svg,
  msg-*.svg). User-visible words use American spelling (color, center).
  Checks: `tests/PolishChecks.cpp` (`PEP_ONLY_POLISH=1`, `PEP_PS_FILES`/`PEP_PS_ACTIONS=<folder>` with real preset files;
  `PEP_TOUR=<folder>` opens every window in the menus and keeps a picture of each, `PEP_TOUR_ONLY=<menu part>`).
  Image > Adjustments also work on a layer mask or alpha channel in front (`ToolUtil::greyTarget`/`setGreyTarget`). Recorded Photoshop steps
  leave out what is "as usual" (effects on, no "null" target, legacy contrast): `PEP_PS_ACTIONS=<folder> PEP_ACTION=<name>
  PEP_ACTION_SHOTS=<dir>` plays one action and keeps a picture after every step.
- Matches Photoshop 2023 (measured on real files, 2026-12): keep these formulas, don't "tidy" them. `LayerStyle.cpp` (shadow/glow blur =
  two running averages, bevel as a height map, outside strokes go behind the layer), `Adjustments.cpp` (brightness, balance, vibrance, photo
  filter...), `GradientDef::curve`, `TextEngine::warpGrid` (each warp style = one 4x4 Bezier patch), type (sub/superscript 58.3%/33.3%,
  faux bold 0.027 em, line by line leading, justified word spaces shrink to 80%, upright vertical letters 1 em apart, box text starts at
  the tall letters = `boxLift`). `TextFlow` lays out boxes that are justified, mix sizes, hyphenate or sit in a shape.
  PSD: our own layer data sits in image resource 4098 (`kOwnLayersId`), never in unknown layer blocks (Photoshop warns about those); Light, Color,
  Dehaze are saved as color tables (`clrL`); a clipped layer's effects stay inside its base; `FillData::phase` = where a pattern starts.
  To check again: save test files, open them in Photoshop through a .jsx (File > Scripts > Browse) that saves PNGs, compare numbers.
- Locks: "lock all" means nothing changes the layer (also the Background, which only knows locked or not). New commands ask
  `Document::refusesEdit(layer)` first (it explains why in the status bar); `Document::keepLockedLayers` puts a locked layer back at
  every commit as a safety net. Commands that change the whole document (turn, crop, layer comps) commit inside a `Document::WholeDocument`.
  Checks: `PEP_ONLY=basics layerops`.
- Color profiles: `ColorProfiles` lists built-ins, Photoshop's own (`photoshopFolders`, keys "profile:<name>", copied to AppData/Profiles/Photoshop by
  `keepPhotoshopProfiles`; its RGB files replace our twins) and Windows' folder, ordered by `Entry::rank`. Adobe's .icc files must never be committed or
  shipped (license). resources/profiles = presses from public FOGRA/CGATS measurements (`tools/make_press_profiles.sh`). Dot Gain N% = gray^log2(1/(0.5-N)),
  Photoshop's own curve. Spot: `Settings::spot`, `spotCoverage()`, `SpotInk` in Channels.cpp (solidity 0 = clear ink). `InkLibraries` reads .acb/.ase/named
  ICC books (Photoshop's folder + AppData/Color Books), `dialogs/InkLibraryDialog`. Checks: `tests/ColorChecks.cpp` (`PEP_ONLY_COLOR=1`,
  `PEP_REAL_PROFILES`/`PEP_REAL_BOOKS=<folder>` with real files, `PEP_COLOR_SHOTS=<dir>`; env PEP_PS_PROFILES/PEP_PS_BOOKS stand in for Photoshop's folders).
- Batch X (photo work, everyday, drawing; checks `tests/StudioChecks.cpp`: `PEP_ONLY_STUDIO=1 layerops`, one part with `PEP_STUDIO=<part>`, pictures with
  `PEP_STUDIO_SHOTS=<dir>`, `PEP_PDFIUM=<libpdfium.so>`; with `QT_QPA_PLATFORM=xcb` the lessons part shoots the whole screen):
  `LiveFilter` (adjustment layers that run a filter on everything below, live masks), `FrequencySplit`, `tools/ToneBrushTool`, `MainWindowLive.cpp`;
  `StarStack`, `Panorama360` + `dialogs/SkyDialogs`, commands in `MainWindowStudio.cpp` (a 360° view is a document whose Save goes into the photo:
  `putViewBack`). `PhotoLibrary` + `dialogs/PhotoBrowser` (stars/labels/keywords go into the photo's own notes), `Updates` + `UpdateDialog` (GitHub
  releases; what's new = `installer/whats-new.md`: rewrite it for every release), `Scopes`/`ColorHarmony` + `panels/ScopePanels`, `Pdf` (PDFium loaded at
  run time, downloaded by CI).
  Drawing: `LineArt` (areas between lines with gap closing; bucket and `tools/AutoColorTool`), `Comic` + `tools/ComicPanelTool` (a panel = group with a
  vector mask + "Border" shape layer), `DrawGuides` (doc meta "drawGuides", `Follower` bends strokes) + `tools/DrawGuideTool`, `MyPaint` (vendored engine
  `third_party/libmypaint`; CC0 brushes packed by `tools/mypaint/pack_brushes.py`), `TimeLapse` (pictures in AppLocalData/TimeLapse/<id>, meta
  "timeLapse"), commands in `MainWindowDraw.cpp`.
  `Lessons` (resources/lessons/lessons.json, format in Lessons.h; practice pictures drawn in Lessons.cpp) + `LessonCoach` (card + ring, windows of their
  own because of the GPU canvas) + `MainWindowLessons.cpp`. Every lesson has a "group" (its heading in the list).
  A lesson with "files" (photos, wide, group, film, addon) gets practice files in AppLocalData/Lessons (`Lessons::practiceFolder`), and file windows open there until it
  ends (`MainWindow::lessonFiles`). Spot "browser" = the card moves to the photo browser's window.
  `PEP_STUDIO=play` plays the lessons in `StudioChecks::playLessons` for real (one with `PEP_LESSON=<id>`): add a new lesson there, that finds wrong words. A new tool needs a walkthrough there: the lessons check fails without one, and also when a
  text names a menu, panel or option that doesn't exist.
- Help (F1): `Help` (pages in resources/help/help.txt, format in Help.h) + `dialogs/HelpWindow` (pages for tools, keys and single commands are made from
  `Lessons`, `Shortcuts` and the menus, so they follow the workspace style), opened by `MainWindow::showHelp`. New features: add them to a page there (a new panel: page "panels").
  Checks: `PEP_ONLY_STUDIO=1 PEP_STUDIO=help layerops` (fails when a page names a menu, panel or tool that doesn't exist).
- Workspace looks (each non-Standard style looks like the program it is named after; Standard must stay pixel for pixel as it is):
  `src/looks/`: `Look` (write every widget in Standard's greys: `Look::ui(QColor)` and Theme's event filter translate colors and style sheets
  per style, `/*color*/` in a sheet keeps it as written, `extraSheet()` = a style's own rules, `Look::light()` = Paint.NET, `notifier()->changed`
  after a switch), `Icons::get/pixmap` (never `QIcon(":/icons/...")` directly; a file in `resources/looks/<gimp|krita|affinity|paintnet>/`
  replaces the icon of the same name), `TopBar` (title, menus, picture strip), `ValueBar` (each style's number field), `LookWidgets`.
  `MainWindowLooks.cpp`: applyLook/prepareLook, the bars and status rows of each style, `updateLook()` (one timer for all of them).
  `UiStyle::toolCells(style, persona)` = the tool box, cell by cell; a new tool must be named there or it lands under the "more" button.
  `OptionsBar` pages stand upright in the Tool Options panel in GIMP/Krita (`OptionLayout`), and own pages exist for the main tools (`page()`).
  Windows inside the window: the graphics card canvas is a native window, so `AA_DontCreateNativeWidgetSiblings` is set (main.cpp and the
  checks); without it panels become native too and are drawn twice after a move. Whatever floats over the canvas needs `Qt::WA_NativeWindow`.
  `restoreSettings` reads the window state as a normal (not full screen) window, or Qt puts a stale bar layout back later. `lookscheck` =
  these checks alone, run by CI on real Windows with the software graphics card (artifact "workspace-styles"); locally with Qt 6.8 + lavapipe
  + xvfb + openbox. `PEP_TEST_NATIVE_CANVAS=1` = a stand-in native canvas for Qt 6.4.
  Own icons only, no logos of other programs. Checks: `tests/LooksChecks.cpp` (`PEP_ONLY_LOOKS=1`, `PEP_LOOK=<style>`,
  `PEP_LOOK_SHOTS=<dir>` = a picture per style and tool); windows in a style: `PEP_ONLY_POLISH=1 PEP_TOUR=<dir> PEP_TOUR_STYLE=<1 to 4>`.
- Image Trace: `ImageTrace` (engine, any thread: palette without soft edge pixels -> labels -> outlines at sub-pixel places -> corners ->
  Bezier fits; `unit` = width of a soft edge in working pixels, every length in `Fit` is measured in it; Lines mode = thinned center lines
  with widths), `dialogs/ImageTraceDialog`, `MainWindowTrace.cpp` (layers/path from a result, action playback, File > Export > Save as SVG through
  `ImageAssets::svg` of the root). Checks: `PEP_ONLY_STUDIO=1 PEP_STUDIO=trace layerops`.
- HDR photos for phones (File > Export): `UltraHdr` + `dialogs/PhoneHdrDialog`. A normal JPEG with a gain map behind it, described twice: XMP (Android 14; its reader only
  takes attributes, so all three colors share one maximum) and ISO 21496-1 (iPhones, newer Androids), found through the MPF list. The visible photo never changes, only the map is
  worked out: from bright parts, from values above 1.0 in 32-bit documents (one map per color), or `keep`: the glow a photo was opened with (document property, used only while the
  picture still looks the same). `Document::load` drops the XMP notes about it (`withoutGlowNotes`). Checks: `PEP_ONLY_MAKER=1 PEP_MAKER=phonehdr layerops`; `PEP_HDR_FILES=<dir>` keeps
  the files to compare with Google's library (`pip install imagecodecs`, `ultrahdr_decode(data, boost=64)`, linear, 1 = white). Never seen on a real phone or HDR screen by Claude.
- Sprite animation (`Sprites` in SpriteAnim.h, `panels/SpritePanel`, `MainWindowSprites.cpp` (`spriteCommand`); checks: `PEP_ONLY_MAKER=1 PEP_MAKER=animations layerops`):
  an animation = a top-level group with recipe kind "sprite" (speed, repeat), its children = the frames, bottom = first; other layers are a backdrop and never get on
  the sheet. The frame that shows follows the active layer (`Sprites::follow`), and looking at another frame is no history step. The faded frames behind are drawn by
  CanvasView only (`behindPart`), never part of `image()`. `SpriteSheet::pack` order 2 = a row for each animation, JSON with Aseprite's "duration" and "frameTags".
- Several pages (`Pages`, checks `tests/PagesChecks.cpp`: `PEP_ONLY_PAGES=1 layerops`, pictures with `PEP_PAGE_SHOTS=<dir>`): `Document` always *is* one page
  (its layers, size, guides); the others wait in `Document::pages()` as `DocPage`s that never change once they are in a `PageSet` (history steps share them).
  `showPage(id)` swaps, `setPages(set, show, name)` is the one way to change the set with a history step. `pageList()` is quick but its entry for the live
  page is old; `pages()` has it up to date, `preparedPages()` also the masters and page numbers. A master page shows as a locked group with `Layer::masterOf`
  on the pages that use it, refilled in `Pages::prepared`. In a PSD the first page is the file, the others are PSDs inside our own data block.
  Flat formats hold the page being worked on, PDF all of them. `CanvasView::sheet()` = page + facing page in pixels of the page: everything about scrolling
  and fitting uses it, everything else the page. `PagesPanel` only shows and asks; `MainWindow::pageCommand` (MainWindowPages.cpp) does the work for panel and menu.
  `PanelArea::setHome` = next to which tab a panel opens that isn't in the workspace.
- G'MIC (`Gmic`, `dialogs/GmicDialog`, helper `gmichost/` + `third_party/gmic/`, our patches in its README.txt): the filters run in a process of their own
  (`gmic/pepgmic.exe` next to the program; messages described at the top of gmichost/main.cpp). It needs GCC: CMake builds it on Linux only, CI builds it in MSYS2 with
  `gmichost/build-windows.sh` (cached until its sources change). The list comes from the `#@gui` comments in gmic_stdlib.gmic; filter ids are `gmic:<command>`. What
  needs a window, the internet or other programs is left out of the list, and the helper refuses it anyway: no network, no commands, files only in its own folder.
  Checks: `PEP_ONLY_GMIC=1 layerops`, every filter once with `PEP_GMIC_ALL=1` (`PEP_GMIC_ONLY=<name part>`, `PEP_GMIC_SHOTS=<dir>`), `aitool --gmic` (CI);
  `PEP_GMIC_HOST=<helper>` = another helper, `PEP_GMIC_DEBUG=1` = what G'MIC says when a filter fails. The Windows helper also runs in wine
  (`env -i ... /usr/lib/wine/wine64`).
- Makers (checks: `PEP_ONLY_MAKER=1 layerops`, parts with `PEP_MAKER=<a,b>`, pictures `PEP_MAKER_SHOTS=<dir>`, real AI needs the PEP_AI_* settings and
  `PEP_MAKER_FACE=<photo>`; commands in `MainWindowMaker.cpp` (`makerCommand`), `MainWindowGames.cpp`, `MainWindowMotion.cpp`):
  Settings windows with a preview build on `dialogs/PreviewDialog` (`slider/combo/check/...`, `render` runs in another thread, give it fresh data on
  `aboutToRender`; combo data never ""). `Layer::recipe` (JSON, "kind") = what a generated layer was made from; double-click on its thumbnail goes
  to `MainWindow::editRecipe`, painting on it asks first (kind "tiles" stays paintable). `Render3d.h` = small ray marcher (mockups, pose figures).
  Photos: `Portrait` (face mesh pack `aimodels/builtin/facemesh`, works roughly without AI), `DepthTools`, `FilmNegative`, `PhotoRepair`, `PhotoSort`.
  Best Faces for Group Photo (`GroupShot` = engine without AI or windows, `dialogs/GroupShotDialog`, `MainWindow::groupPhoto`): faces -> `camera` (how the
  photo moved, from what stands still) -> `people` (who is who) -> `swap`: several places for the new head are tried, for each the cheapest closed line around
  both faces is looked for (`findSeam`), the cheapest wins; then light is matched along that line. `misfit` > `kPoor` = the "!" mark, never chosen by itself.
  `Lessons::practiceFaces` stands in for the AI on the drawn lesson photos. Checks: `PEP_MAKER=group`, real photos `PEP_GROUP_PHOTOS=<a,b,c>`.
  Print and share: `Watermark` (also on every export), `QrCode`, `Collage`, `Mockup`, `dialogs/SheetCanvas` (print layout), `dialogs/GrabDialogs`
  (scanner, webcam, screenshot: Windows parts never tried on real devices).
  `Lithophane` + `dialogs/LithophaneDialog` (photo -> panel for 3D printers: `Panel` = thickness laid out flat, `meshOf` = one closed surface, flat, curved or
  round; thickness from how plastic swallows light, `kSwallow` is an estimate; writes .3mf/.stl; `PEP_MAKER=lithophane`, `PEP_LITHOPHANE_FILES=<dir>` writes
  files to try with `admesh` and `prusa-slicer --export-gcode`). Never printed for real.
  `CraftPattern` + `dialogs/CraftDialog` (File > Automate > Craft Pattern): paint by number, coloring pages, cross-stitch. A `Craft::Pattern` never changes
  and draws its pages in mm from shapes (preview, layers and PDF use the same `draw`; `layers(page)` = its parts). Thread colors: resources/craft/floss.csv.
  Real photos: `PEP_MAKER=craft PEP_CRAFT_PHOTOS=<a,b> PEP_MAKER_SHOTS=<dir>`.
  `PaperModel` (parts in `PaperModelData.h`) + `dialogs/PaperModelDialog` (3D > Paper Model, for documents with a model): `Source::mesh` tidies the model up and
  collapses edges until few enough faces are left, `Maker` joins faces to parts (never overlapping, always fitting the paper), then tabs, numbers, packing by outline.
  A reduced shape has no texture places of its own: `Plan::Data::paint` looks up the nearest place on the original surface. A click on an edge turns every fold into a
  list ("joins"/"cuts" + `shape`, `Plan::changed`), and nothing is joined automatically from then on. Checks: `tests/PaperChecks.cpp` (`PEP_MAKER=paper`; `sound()` =
  what must hold for every paper model, own models with `PEP_PAPER_MODELS=<folder>`). Never built from real paper.
  Stickers: `Sticker` (cut lines in mm: distance maps -> `ImageTrace` curves, sheets, SVG/DXF, the tables of papers and machines with Cricut's largest
  areas) + `dialogs/StickerDialog`. Cut line and picture must agree: a Cricut gets only the .png and finds the edge itself, so no bleed there.
  Checks: `PEP_MAKER=stickers`. Never tried in the machines' own programs.
  Games: `TextureSet`, `SpriteSheet`, `PixelArt` (`Layer::pixelArt` on the root = palette, tiles, locks; `watches`/`afterChange` hook in
  `Document::structureChanged`: tile layers are redrawn when a tile was painted), `tools/TileTool`, `panels/PixelArtPanel`.
  Drawing: `SmartShape` (`PaintTool::toShape` after 650 ms of rest; actions record it as event 3 = `Tool::rest`), `Balloon` + `tools/BalloonTool`
  (group with a shape layer that holds the recipe and a type layer; `Balloon::data` works out moves and resizes from the outline), `GradientMesh` +
  `tools/MeshTool`, `PoseFigure` + `dialogs/PoseDialog` (pose = directions of the limbs, so it fits every body).
  Keyframes: `Video::Key`s in the clip JSON ("kf", times from the clip's start, "px"/"py" = pivot). `Video::apply` puts a moved picture on
  `Layer::timeStand`; the Compositor draws that instead of the layer, whose own pixels never move. `tools/AnimateTool` (hidden tool, started by
  `startAnimate`) + diamonds in `panels/VideoTimeline`. Tools ask the main window for things through `CanvasView::toolCommand("<area>:<command>")`.
- Painting on 3D models (`src/model/`, commands in `MainWindowModel.cpp`, windows in `dialogs/ModelDialogs`; checks: `PEP_ONLY_MODEL=1 layerops`,
  parts `PEP_MODEL=<read,layout,export,program,ui>`, pictures `PEP_MODEL_SHOTS=<dir>`, `PEP_LOOK=<style>`, timings `PEP_MODEL=time PEP_MODEL_FILE=<file>`;
  CI runs them on real Windows as `lookscheck --model`):
  `Model3d` = triangles, places in the texture, materials (Y up, texture (0, 0) top left; never changed once a document has it). `ModelImport`: ufbx (FBX, OBJ),
  own readers `BlendFile` (.blend from 2.4x on, with mirror/subdivision) and `MaxFile` (.max: meshes, polys, primitives, common modifiers), assimp for the rest
  (`third_party/`, static libs modelread + assimp). What a reader can't work out goes to `needsProgram`/`needsWhy`; `ModelConvert` then lets an installed
  Blender or 3ds Max write the model out (3ds Max never tried for real). `ModelUnwrap` (xatlas) makes layouts, `ModelExport` writes .glb and .obj.
  `ModelDoc`: `Document::model()` + one page per material and map (page meta "model" = {material, map}); saved in a PSD as resource 4100.
  `ModelRender` draws on the processor: `trace` = which triangle every pixel shows, `shade` = light, also for just the part whose texture changed.
  `ModelPaint`: tools paint on a hidden sheet document as big as the view (a `CanvasView` made with `hidden`), whose changes are projected onto the texture
  (Over / Erase / Change), so a new brush tool only needs to be named in `ModelPaint::canPaint`. `ModelView` = the widget left of the canvas (`CanvasView::setSide`).
- Materials, wear and game work on 3D models (checks: `PEP_ONLY_MODEL=1 layerops` with `PEP_MODEL=<shapes,materials,wears,paint,tools,detail,change>`,
  `tests/ModelMaterialChecks.cpp`, `PEP_MODEL_WINDOW=<WxH>`; CI runs them as a second `lookscheck --model`):
  `ModelGeometry::of(model)` (cached for each model) = neighbors, rays, nearest place, edges/hollows/shade maps, tangents (as MikkTSpace); `TextureWalk.h` = every texel
  of a triangle + seams. `SurfaceMaterial` draws one coat of a material in 3D space (JSON: "coats" with color, rough, metal, bump, patterns, "wear"), so it has no
  seams and fits every model; ready ones in resources/materials3d (`MaterialLibrary`). On a model a material is a layer or group on *each* map page with the same recipe
  uid and mask: `MaterialLayers` plans (main thread) -> runs (any thread) -> finishes as one history step, `follow` keeps the pages alike at every commit.
  `SurfaceLines` = stitches, welds... (a material with wear kind "line", points in model units). `ModelStageTools.cpp` = decals, stencils, lines, hiding.
  `ModelTransfer` = another model or layout under the same paint: opens as a new document, because the model of a document is not part of its history; materials are
  worked out anew, everything else is looked up through the nearest place on the surface, normal maps are turned along. `ModelBake` = align two models, normal map +
  color from a finer one. The normal map lies under the bumps: `ModelExport::normalOf`. `ModelExport::filesFor` = names and packing for engines.
  `Model3d::splitTiles` makes a material of each UDIM tile ("Skin 1002"), `tileOf` tells its number; `ModelPaint::acrossMaterials` lets strokes cross over.
  Work with a progress window: `Background::run` (dialogs/Background.h). A panel that needs room of its own: `PanelArea::setOwnColumn`.
- Minecraft addons (`src/minecraft/`, `panels/AddonPanel`, commands in `MainWindowMinecraft.cpp`; checks: `PEP_ONLY_ADDON=1 layerops`, parts
  `PEP_ADDON=<files,java,real,program>`, pictures `PEP_ADDON_SHOTS=<dir>`; "real" needs `PEP_ADDON_MODELS=<blocks_models.json>` of the npm package
  minecraft-assets; CI: `lookscheck --addon`. Never commit or ship Mojang's pictures or models). Bedrock (.mcaddon, .mcpack, folders, worlds) and Java
  (resource packs, mods). `AddonFiles` = zip or folder: entries nobody touched are copied byte for byte, a pack inside an addon is `a.mcpack!textures/x.png`.
  `Addon` = packs, texture list, reading/writing one texture; the first write keeps the original in AppLocalData/Addons/<hash> (Restore). `LooseJson` = JSON
  as Minecraft reads it (comments, stray commas), `spans` = change one value and leave the rest of the text alone. A save raises the version in Bedrock
  manifests (in files, not folders), or Minecraft ignores the new file. `AddonShapes` builds the block, mob, item or player that wears a texture as a
  `Model3d` with `pixelated` = hard pixels, holes where a texel is empty, Pencil/Eraser paint whole texels. `MinecraftHome` finds the installed game, for
  shapes and pictures an addon only refers to (env `PEP_MINECRAFT_JAVA|BEDROCK|VANILLA`). An open texture is a normal document with page meta
  "minecraft" = {addon, entry}; Save writes into the addon, its layers are kept in the data folder. Java mobs have no shape (the game has them in its
  code), nor have Bedrock poly_mesh models. Never tried in the real game.
- Writing files: anything that can land on a person's file goes through `SafeFile` (`write` = bytes, `save` = an image, `replace` = a writer that needs a
  file name) or `QSaveFile`: a complete new file, then a swap, so a crash can't damage the old one. Never `QFile` + `WriteOnly` or `img.save(path)` there.
  `MainWindow::keepEarlierVersion(path)` before saving over an original (version history copy; asks when there's no room). Checks: `tests/SaveChecks.cpp`
  (`PEP_ONLY_SAVE=1 layerops`, `PEP_SAVE_KILLS=<n>`; CI: `lookscheck --save`) kill a second copy of the program in the middle of saves.
- Files of other programs (`src/formats/`, checks `tests/FormatChecks.cpp`: `PEP_ONLY_FORMATS=1 layerops`, parts
  `PEP_FORMATS=<layered,helper,jp2,usd,maya,zbrush>`, pictures `PEP_FORMAT_SHOTS=<dir>`, own files `PEP_FORMAT_FILES=<folder>`; CI: `lookscheck --formats`).
  `LayeredFiles` = one door for all of them: own readers `KritaFile`, `PaintNetFile`, `ClipStudioFile` (SQLite through our small `SqliteFile`), and
  `DocReader` for InDesign, Affinity, CorelDRAW, IDML and EPS. `Jpeg2000` = OpenJPEG (`third_party/openjpeg`), reads and writes, 8/16 bit.
  `docreader/` = helper `pepdocs` in Rust (`docs/pepdocs.exe` next to the program; `cargo build --release` there, locally put it at `<build>/docs/pepdocs` or
  set `PEP_DOCS_HOST`): writes drawing.json (format in `out.rs`), drawing.pdf (EPS, needs PDFium) or scene.json + scene.bin (USD, format in `scene.rs`).
  Its vendored crates and what we changed in them: `docreader/vendor/README.md`. Without the helper its file types disappear from the windows.
  Models: `model/UsdFile`, `MayaFile` (.ma tried with real files; .mb only with self-made ones; modeling history we can't redo is named or refused),
  `ZBrushFile` (from published notes, never tried with a real file). Cinema 4D can't be read: the message says what to export.
- Python plug-ins (`PyPlugins` namespace, `pyhost/`, `MainWindowPlugins.cpp`, `dialogs/PluginsDialog`, `tools/PluginTool`; checks `tests/PluginChecks.cpp`:
  `PEP_ONLY_PLUGINS=1 layerops`, parts `PEP_PLUGINS=<host,filters,commands,tools,windows>`, pictures `PEP_PLUGIN_SHOTS=<dir>`; CI: `lookscheck --plugins`). `Plugins` without Py = .8bf.
  They run in a process of their own: `python/runtime/python.exe -I host.py` (messages: `pyhost/pep/_wire.py`; CI makes the folder with `pyhost/build-runtime.ps1`; on Linux
  `python3` with numpy, scipy, Pillow; env `PEP_PYTHON`, `PEP_PYTHON_DIR`, `PEP_PYTHON_PLUGINS`). `PyPlugins::Catalog` = what there is; a person's file is only run when its
  hash was allowed (`plugins/on/<key>`), descriptions are cached by hash. `pyhost/pep` is what plug-ins import, `pyhost/GUIDE.md` its description, which "Make a Plug-in" copies for the
  chat: change both together (the checks run the guide's examples). Old plug-ins must keep working: only add to it.
  Filters are ordinary `Filters::Def`s with ids "py:<file>/<name>" (`Filters::find`); commands and tools reach the document through `Script::Bridge` (the functions of `ScriptHost`, by name).
  `Document::holdHistory`/`releaseHistory` = everything in between is one step or is taken back. Menu actions of plug-ins are never deleted, only hidden (`m_pluginActions`).
  The rules about internet, files and programs in host.py (`needs`) are a safety net for honest plug-ins, no wall: what protects the person is the question before the first run.
- About window (`dialogs/AboutDialog`) + `Licenses`: resources/licenses/licenses.json lists every piece by others with its license text. A new library,
  AI model, font or data file needs an entry there (and its text in licenses.qrc). Checks: `PEP_ONLY_STUDIO=1 PEP_STUDIO=about layerops` (compares with
  third_party/ and models.json). The icon: resources/icons/app.png (512) and resources/app.ico (16 to 256), used by the program, setup and shortcuts.
- Crash reports: `CrashHandler` (Qt Core only; catches the crash, writes `<prefix>-<time>.txt` with stack + program files) is used by the editor (through `CrashLog`) and by the
  AI helper (`--reports <folder>`, prefix "helper", never a .dmp: it would hold prompts); when the helper dies without a word `CrashLog::writeHelperReport` writes one.
  `CrashSend::shareable` = what may leave the PC: only lines it knows, without names of files, folders and people; Sentry's event is built from that shown text and
  nothing else. A new `CrashLog::note` whose text after ": " may be sent must be named in `cleanNote`; never put prompts, layer names or paths in a note.
  `dialogs/CrashReportDialog` asks at the next start; nothing is sent without its button. The inbox address in CrashSend.cpp is public by design (it can only hand in).
  CI gives Sentry the .pdb files (GitHub secret SENTRY_AUTH_TOKEN). Checks: `tests/CrashChecks.cpp` (`PEP_ONLY_CRASH=1 layerops`, `PEP_CRASH_SHOTS=<dir>`; CI: `lookscheck --crash`).
- Never name a member `slots`/`signals` (Qt macros).
- kStateVersion is 14.
