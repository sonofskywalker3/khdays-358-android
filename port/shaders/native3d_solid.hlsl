// native3d_plain.hlsl's ps_main() for a polygon all of whose pixels are opaque (gpu_native3d.c solid_polygon): nothing is
// left out, so the card tests the depth before it works out a colour.
#define NATIVE3D_RASTER_DEPTH
#define NATIVE3D_PLAIN
#define NATIVE3D_SOLID
#include "native3d.hlsl"
