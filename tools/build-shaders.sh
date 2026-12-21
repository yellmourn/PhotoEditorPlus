#!/bin/bash
# Rebuilds resources/shaders/*.qsb from the GLSL sources with Qt's qsb tool (Qt Shader Tools 6.6+).
# usage: tools/build-shaders.sh /path/to/qsb
set -e
QSB=${1:-qsb}
cd "$(dirname "$0")/../resources/shaders"
for f in *.vert *.frag; do "$QSB" --glsl "100 es,120,150" --hlsl 50 --msl 12 -o "$f.qsb" "$f"; done
for f in *.comp; do "$QSB" --glsl "310 es,430" --hlsl 50 --msl 12 -o "$f.qsb" "$f"; done
