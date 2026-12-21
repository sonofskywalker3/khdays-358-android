// native3d_plain.hlsl's ps_main() for a plain polygon with a replacement texture (gpu_native3d.c PLAIN_HD): read
// nearest from `hd` at the level native3d_z.hlsl picks without smoothing. Its own shader, so that the plain one
// has none of the replacements' code.
#define NATIVE3D_RASTER_DEPTH
#define NATIVE3D_PLAIN
#define NATIVE3D_PLAIN_HD
#include "native3d.hlsl"
