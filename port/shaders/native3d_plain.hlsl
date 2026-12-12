// native3d.hlsl's ps_main() as native3d_z.hlsl has it, for the polygons that need the least, most of a scene: no
// replacement texture, no smoothing, no edge marking or wire frame, no clip volume in the list, not a shadow's
// receiver (gpu_native3d.c plain_polygon). The same colours from the same steps; the polygon's words come with its
// corners, and its texture is one already decoded (gpu/texture_atlas.h), where native3d.hlsl reads both from
// buffers at each pixel: on an Adreno 610 the field's 3D at 2x took 44 ms, 19 of them the polygon's words and what
// the other polygons need and 20 the texels (2026-12-12).
#define NATIVE3D_RASTER_DEPTH
#define NATIVE3D_PLAIN
#include "native3d.hlsl"
