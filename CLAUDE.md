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
