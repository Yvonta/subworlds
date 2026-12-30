#pragma once

#if defined(__ARM_NEON) || defined(__aarch64__)
#include <arm_neon.h>
#else
#ifndef __cplusplus
typedef _Float32  float32_t;
typedef _Float64  float64_t;
#endif
#endif

typedef short BOOL;
typedef int CRESULT;
#define TRUE 1
#define FALSE 0
#define CFAILED 1
#define CSUCCESS 0


BOOL COMMONS_PARSEFLOAT(const char *str, float *out);
BOOL COMMONS_PARSEINT(const char *str, int *out);
const char *COMMONS_GETENVIROMENTOR(const char *name, const char *default_value);
/* TRUE when the point is on the camera's side of the
   plane through the camera, facing the target: the dot
   product of (target - camera) with (point - camera) is
   positive. A point exactly side-on (dot == 0), behind
   the camera, or a camera with no view direction
   (target == camera) is NOT in front. Overlay labels
   projected with GetWorldToScreen are only drawn when
   this says TRUE - behind the camera the projection
   folds back onto the screen, mirrored (step 5.2). */
BOOL COMMONS_POINTINFRONT(float camerapx, float camerapy, float camerapz,
                          float targetx, float targety, float targetz,
                          float pointx, float pointy, float pointz);
/* A fresh vertex-colour buffer for a hand-built raylib
   mesh: vertexcount * 4 unsigned chars, every byte 255
   (opaque white). raylib's shaders multiply texture x
   diffuse x vertex colour, and a mesh whose colors
   pointer stays NULL reads that attribute as black, so
   a custom mesh built without one renders pitch black
   (step 5.3). GenMeshCube/GenMeshSphere fill white
   colours themselves; a hand-built mesh must do it by
   hand. White is right: the block's own colour already
   tints through the material diffuse. The caller owns
   the buffer; handed to a Mesh, UnloadModel frees it
   with the mesh's other arrays. NULL when vertexcount
   <= 0 or there is no memory. */
unsigned char *COMMONS_MESHCOLOURS(int vertexcount);

/* Turns a height field into a tangent-space normal map
   (step 6): heights is width*rows floats (any scale,
   e.g. a texture's luminance), rgb receives width*rows*3
   bytes of normal-map RGB - (128,128,255) is a flat
   surface, the convention every normal map uses. The
   slopes come from the height differences (a Sobel
   read of the field), scaled by strength: strength 0
   always yields a flat map, larger values carve deeper
   relief. The field wraps at its edges, so a tiling
   texture's normal map tiles with it and no seam shows
   where the texture repeats. A height that grows
   towards +x tilts the normal towards -x; one that
   grows towards +row (down the image) tilts it towards
   +y, the way the generated textures are drawn. Pure
   math, no raylib, so the suite pins it directly. */
void COMMONS_NORMALFROMHEIGHT(const float *heights, int width, int rows, float strength, unsigned char *rgb);
