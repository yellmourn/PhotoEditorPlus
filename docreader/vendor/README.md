# Vendored readers

- `craft-*`: crates from craft-libs (https://github.com/storytold/craft-libs), MIT OR Apache-2.0. `LICENSE-*`, `NOTICE` and `ATTRIBUTION.md`
  are craft-libs' own files and also name parts that are not in this folder.
- `indd`: indd-utils (https://github.com/aiongg/indd-utils), MIT OR Apache-2.0.

Changed for PhotoEditorPlus (everything not named here only had tests, writers or unused parts left out):

- `craft-affinity`: linked symbols and shared objects are followed (`stream.rs`).
- `craft-cdr`: gradient fills and the UTF-16 type of versions 16 and newer.
- `craft-usd`: missing files, variants, sublayers, `inherits` and `specializes` are kept for the program to work out; a binary spec without a
  specifier counts as "over".
- `craft-zip`: only reading is used.
