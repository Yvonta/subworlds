#pragma once

/*
 * worldmap - the world's map as the Subworlds client uses
 * it (step 3: the world as data).
 *
 * The map document is the API's published map for a world
 * (fetched with mapget, see apiclient): the presence/audio
 * geometry Axon reads, plus an `objects` array that is this
 * client's scene - the smart objects of Afterlife design
 * 3A. This module parses that array into blocks:
 *
 *   {"objects": [
 *     {"id": "backwall", "type": "box",
 *      "position": [0, 1.5, -12.5], "size": [11, 3, 0.3],
 *      "colour": [196, 178, 150]},
 *     {"id": "frontdoor", "type": "box",
 *      "position": [0, 1.1, -3.5], "size": [1.2, 2.2, 0.18],
 *      "colour": [146, 102, 64], "label": "door",
 *      "fields": {"slidespeed": 2},
 *      "script": "function onTick(dt) { ... }"}
 *   ]}
 *
 * position is the block's centre in metres, size its full
 * extents (a sphere's size is [radius]), colour is [r,g,b]
 * or [r,g,b,a] in 0-255. label, fields and script are
 * optional; fields is free-form JSON a script reads as its
 * own starting values, script is the block's JavaScript
 * (step 4, see smartscript).
 *
 * Step 5 adds three things to every block:
 *
 *   "rotation": [rx, ry, rz] - degrees around the block's
 *     own centre (visual only; Axon's geometry never sees
 *     it). A script can turn its block with setRotation.
 *   "texture": a NAME - one of the client's built-in set
 *     (brick, wood, stone, asphalt, grass, glass, metal),
 *     which the client generates procedurally, or, since
 *     step 6, the name of an external image file (see
 *     below). A map never carries image data itself.
 *   "material": a NAME from the client's built-in set
 *     (matte, glass, metal, emissive, water) - the shaders
 *     behind the names are compiled into the client; no
 *     shader code ever comes from map data. Unknown name:
 *     matte.
 *
 * and a third shape, "mesh": the block's own geometry as
 * raw arrays - "vertices" (flat [x,y,z,...] triples,
 * relative to the block's position), "indices" (flat
 * triangle triples into the vertices), and optionally
 * "normals" (one [x,y,z] per vertex; absent = flat
 * normals computed from the indices) and "uvs" (one
 * [u,v] per vertex; absent = zeros). For a mesh, "size"
 * is optional and unused for drawing; without it the
 * parser fills size with the mesh's bounding box, which
 * is also where the label floats. Mesh arrays are capped
 * (WORLDMAP_MESHMAXVERTICES / WORLDMAP_MESHMAXINDICES),
 * every index must name an existing vertex, the lengths
 * must agree and every number must be finite - a mesh
 * that breaks a rule is skipped like any bad block.
 *
 * Parsing is forgiving per block on purpose: an entry with
 * an unknown type or a missing required field is skipped,
 * so one bad or future block cannot take the whole world
 * down. Only a document that is not JSON, or whose objects
 * is not an array, fails as a whole - the caller then falls
 * back to the built-in house.
 *
 * Step 6 adds light and sky:
 *
 *   "sky": a NAME at the top level of the document (not
 *     per block): "daynight" (the default) is the sun
 *     cycle of daylight.c; "space" is a fixed black sky
 *     with stars, for other regions and planets. Unknown
 *     name: daynight, with one log line.
 *   "light": an optional object on a block -
 *     {"colour": [r, g, b], "intensity": 1.0,
 *      "range": 6} - the block is a point light in the
 *     scene: colour 0-255 (default a warm [255, 200, 140]),
 *     intensity 0-4 (default 1; 0 is a light that is off),
 *     range in metres (default 6). A script can drive the
 *     same values with setLight/getLight, so a lamp can
 *     come on at dusk. A light that is not an object is
 *     ignored.
 *   "texture" grows a second meaning: a name that is not
 *     built in may be an EXTERNAL texture - the client
 *     looks the name up as an image file (see the manual,
 *     section 8). A texture name is always a plain name,
 *     never a path: only lowercase letters, digits, '-'
 *     and '_' are allowed, and the name may not start
 *     with '-' or '_'. A name with a '/', a '..' or any
 *     other character is refused with one log line and
 *     the block draws flat.
 *
 * Step 7a adds fog and glow:
 *
 *   "fog": an optional top-level field (beside "sky") -
 *     the distance fog the lit shader lays over the
 *     world, in the sky's own horizon colour, so a city
 *     fades at its edge instead of ending. Three shapes
 *     are read: a bare number (the fog density), the
 *     string "off" (no fog), or an object with a
 *     "density" number. Density clamps to 0..0.2; 0 is
 *     no fog. Absent, the client default (0.011) serves;
 *     a value of the wrong shape is ignored with one log
 *     line and the default serves.
 *   Emissive maps ride along with textures, named the
 *     same way as everything else: the built-in `glass`
 *     texture carries a lit-windows map whose glow
 *     follows the time of day, and an external texture
 *     may bring its own as `<name>_emissive.png|.jpg`
 *     beside the diffuse file.
 */

#include "commons.h"

#define WORLDMAPTYPE_BOX 1
#define WORLDMAPTYPE_SPHERE 2
#define WORLDMAPTYPE_MESH 3

/* Built-in textures, named in the map (step 5). The
   client generates each one procedurally at startup; a
   map only ever names them. */
#define WORLDMAPTEXTURE_NONE 0
#define WORLDMAPTEXTURE_BRICK 1
#define WORLDMAPTEXTURE_WOOD 2
#define WORLDMAPTEXTURE_STONE 3
#define WORLDMAPTEXTURE_ASPHALT 4
#define WORLDMAPTEXTURE_GRASS 5
#define WORLDMAPTEXTURE_GLASS 6
#define WORLDMAPTEXTURE_METAL 7
#define WORLDMAPTEXTURE_COUNT 8

/* Built-in materials, named in the map (step 5). The
   shaders behind the names live in the client (app.c);
   map data carries no shader code. */
#define WORLDMAPMATERIAL_MATTE 0
#define WORLDMAPMATERIAL_GLASS 1
#define WORLDMAPMATERIAL_METAL 2
#define WORLDMAPMATERIAL_EMISSIVE 3
#define WORLDMAPMATERIAL_WATER 4

/* Mesh validation caps (step 5): one block's own
   geometry, generous for a single object (a converted
   AI-generated model of a building prop fits easily),
   small enough that a hostile or broken map cannot make
   the client swallow memory. The vertex cap also keeps
   every index inside raylib's unsigned-short indices. */
#define WORLDMAP_MESHMAXVERTICES 8192
#define WORLDMAP_MESHMAXINDICES 24576

/* The sky a map asks for (step 6), named at the top
   level of the map document. The client owns what the
   names mean (daylight.c and the sky shader in app.c);
   the map only names one. */
#define WORLDMAPSKY_DAYNIGHT 0
#define WORLDMAPSKY_SPACE 1

typedef struct {
    BOOL used;
    char id[64];
    int type;               /* WORLDMAPTYPE_* */
    float px, py, pz;       /* centre, from the map */
    float sx, sy, sz;       /* box: full extents; sphere: sx = radius; mesh: bounding box */
    float offx, offy, offz; /* offset a script drives (the door's slide) */
    float rotx, roty, rotz; /* step 5: current rotation, degrees; map value first, a script may turn it */
    int texture;            /* step 5: WORLDMAPTEXTURE_* */
    char texturename[48];   /* step 6: the texture name as written in the map (built-in or external file), "" when none */
    int material;           /* step 5: WORLDMAPMATERIAL_* */
    int r, g, b, a;         /* current colour; a script may change it */
    /* step 6: the block as a point light. haslight is
       TRUE only when the map carried a `light` object or
       a script called setLight. Colour is 0..1 floats,
       intensity 0..4 (0 = off), range in metres. */
    BOOL haslight;
    float lightr, lightg, lightb;
    float lightintensity;
    float lightrange;
    BOOL haslabel;
    char label[160];        /* current label; a script may change it */
    char *script;           /* malloc'd JavaScript source, or NULL */
    char *fieldsjson;       /* malloc'd JSON text of fields, or NULL */
    /* step 5 mesh geometry (type == WORLDMAPTYPE_MESH
       only): malloc'd arrays owned by the block. vertices
       are [x,y,z] triples relative to the position,
       normals one [x,y,z] per vertex (computed flat when
       the map omits them), uvs one [u,v] per vertex
       (zeros when omitted), indices triangle triples. */
    float *vertices;
    float *normals;
    float *uvs;
    unsigned short *indices;
    int vertexcount;
    int indexcount;
    BOOL near;              /* player inside this block's approach range */
    BOOL scriptpaused;      /* step 4: budget or error stopped this script */
} WORLDMAPBLOCK;

typedef struct {
    WORLDMAPBLOCK *blocks;
    int count;
    int sky;                /* step 6: WORLDMAPSKY_*; daynight when the map names none */
    /* step 7a: the map's fog wish. fogset is FALSE when
       the document named no fog (the client's default
       density then serves); when set, fogdensity is the
       density, clamped 0..0.2, and a negative value is
       the map's "off". */
    BOOL fogset;
    float fogdensity;
} WORLDMAP;

/* Parses a map document (the mapget data.map object as
   text). Returns a map - possibly with zero blocks, when
   the document carries no objects - or NULL when the text
   is not a map document at all. */
WORLDMAP *WORLDMAP_PARSE(const char *json);
void WORLDMAP_DESTROY(WORLDMAP *v);
WORLDMAPBLOCK *WORLDMAP_FINDBLOCK(WORLDMAP *v, const char *id);
