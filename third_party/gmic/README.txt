G'MIC 4.1.1 (https://gmic.eu), by the GREYC laboratory. License: CeCILL 2.1 (installer/licenses/gmic.txt), which goes
together with the GNU GPL.

gmic.cpp, gmic.h, gmic_stdlib.gmic and data/*.gmz come from https://github.com/GreycLab/gmic (tag v.4.1.1),
CImg.h from https://github.com/GreycLab/CImg (tag v.4.1.1). They are compiled into the helper gmichost/, never into the
editor.

Changed here (search for "PhotoEditorPlus"): with cimg_write_guard defined, files are only written, folders only made and
files only deleted where the helper allows it, and with cimg_no_system_calls no other program is ever started. A filter's
settings can come from a file somebody else made, so nothing in them may reach further than the picture.
