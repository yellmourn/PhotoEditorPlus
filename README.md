# PhotoEditorPlus

A native Windows image editor with a familiar pro-editor layout, being built step by step.

## Download

Every change to `main` is built automatically. Get the newest installer from the
[latest release](../../releases/latest): download `PhotoEditorPlus-Setup-<version>.exe` and run it.
No administrator rights are needed. A portable zip is attached too.

Requires Windows 10 (version 1809 or newer) or Windows 11, 64-bit.

## Roadmap

1. **Foundation** – main window layout, tools, panels, new/open/save PNG and JPEG, zoom and pan. *(done)*
2. **Layers and PSD** – layers panel, blend modes, groups, clipping, masks, open and save `.psd` files. *(done)*
3. **Core editing** – selections, move, crop, brush, eraser, fill, gradient, undo/history, adjustments, image size. *(done)*
4. **Feature growth** – masks, text, filters, transforms and more, one at a time.

## Credits and license

Created by Yellmourn. Coding by Claude AI by Anthropic.

PhotoEditorPlus is free software under the [GNU General Public License, version 3](LICENSE). The licenses of the
libraries, AI models, fonts and data in it are listed in the program under Help > About PhotoEditorPlus
(`resources/licenses/licenses.json`).

## Building from source

Needs Qt 6.8 (Widgets, Svg, and the Image Formats add-on), CMake 3.21+ and MSVC 2022.

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```
