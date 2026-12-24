#!/bin/sh
# Makes resources/profiles/*.icc from openly published press measurements (.ti3 files of Debian's "icc-profiles-free"
# package) with ArgyllCMS (package "argyll"). Takes a few minutes. Usage: tools/make_press_profiles.sh <work folder>
set -e
data=/usr/share/color/icc
out=$(cd "$(dirname "$0")/../resources/profiles" && pwd)
mkdir -p "$1"
cd "$1"
make_one() { # measurements, file, name, most ink (%), source
    cp "$data/$1.ti3" "$2.ti3"
    # -kp: light black in the shadows like the usual press profiles; the look of photos is mapped from Adobe RGB
    colprof -qm -bm -kp 0 0.3 1 0.9 0.4 -l"$4" -cmt -dpp -S "$data/compatibleWithAdobeRGB1998.icc" -D "$3" \
        -C "Free to use. Made from the characterization data $5" "$2"
    cp "$2.icc" "$out/"
}
make_one FOGRA39L fogra39 "FOGRA39 Coated" 330 "by FOGRA (www.fogra.org)"
make_one FOGRA29L fogra29 "FOGRA29 Uncoated" 300 "by FOGRA (www.fogra.org)"
make_one TR005 swop5 "SWOP 2006 Coated Grade 5" 300 "in ANSI CGATS/SWOP TR 005-2007"
make_one TR003 swop3 "SWOP 2006 Coated Grade 3" 310 "in ANSI CGATS/SWOP TR 003-2007"
make_one TR006 gracol "GRACoL 2006 Coated" 330 "in ANSI CGATS/GRACoL TR 006-2007"
make_one TR002 snap "SNAP 2007 Newsprint" 220 "in ANSI CGATS/SNAP TR 002-2007"
