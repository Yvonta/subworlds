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
 *      "colour": [146, 102, 64], "label": "deur",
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
 * Parsing is forgiving per block on purpose: an entry with
 * an unknown type or a missing required field is skipped,
 * so one bad or future block cannot take the whole world
 * down. Only a document that is not JSON, or whose objects
 * is not an array, fails as a whole - the caller then falls
 * back to the built-in house.
 */

#include "commons.h"

#define WORLDMAPTYPE_BOX 1
#define WORLDMAPTYPE_SPHERE 2

typedef struct {
    BOOL used;
    char id[64];
    int type;               /* WORLDMAPTYPE_* */
    float px, py, pz;       /* centre, from the map */
    float sx, sy, sz;       /* box: full extents; sphere: sx = radius */
    float offx, offy, offz; /* offset a script drives (the door's slide) */
    int r, g, b, a;         /* current colour; a script may change it */
    BOOL haslabel;
    char label[160];        /* current label; a script may change it */
    char *script;           /* malloc'd JavaScript source, or NULL */
    char *fieldsjson;       /* malloc'd JSON text of fields, or NULL */
    BOOL near;              /* player inside this block's approach range */
    BOOL scriptpaused;      /* step 4: budget or error stopped this script */
} WORLDMAPBLOCK;

typedef struct {
    WORLDMAPBLOCK *blocks;
    int count;
} WORLDMAP;

/* Parses a map document (the mapget data.map object as
   text). Returns a map - possibly with zero blocks, when
   the document carries no objects - or NULL when the text
   is not a map document at all. */
WORLDMAP *WORLDMAP_PARSE(const char *json);
void WORLDMAP_DESTROY(WORLDMAP *v);
WORLDMAPBLOCK *WORLDMAP_FINDBLOCK(WORLDMAP *v, const char *id);
