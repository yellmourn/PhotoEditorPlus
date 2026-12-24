Open Asset Import Library (https://github.com/assimp/assimp), commit b4af70c1 (after 6.0.5), BSD license (LICENSE; its
helpers in contrib/ carry their own). Reads the 3D files our own readers don't: 3DS, ASE, glTF, Collada, PLY, STL, LWO...

Only what reading those formats needs is here. Left out: exporters, tests, the readers for FBX and OBJ (third_party/ufbx
does those), Blender (src/model/BlendFile.cpp) and formats nobody paints on. include/assimp/config.h and revision.h are
made by assimp's own build normally; here they are fixed files.
