#define _POSIX_C_SOURCE 200809L

#include "worldmap.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <cjson/cJSON.h>

#include "log.h"

static BOOL WORLDMAP_VEC(cJSON *item, float *out, int count)
{
  if(!item || !cJSON_IsArray(item) || cJSON_GetArraySize(item) < count)
  {
    return FALSE;
  }
  for(int i = 0; i < count; i++)
  {
    cJSON *part = cJSON_GetArrayItem(item, i);
    if(!part || !cJSON_IsNumber(part))
    {
      return FALSE;
    }
    out[i] = (float)part->valuedouble;
  }
  return TRUE;
}

static int WORLDMAP_CLAMPCOLOUR(double value)
{
  if(value < 0) return 0;
  if(value > 255) return 255;
  return (int)value;
}

/* Step 5: the built-in texture and material names a map
   may use. The client owns what the names mean (app.c
   generates the textures and holds the shaders); the map
   only names them, so no image or shader data ever rides
   in a map document. */
static const char *const WORLDMAP_TEXTURENAMES[WORLDMAPTEXTURE_COUNT] = {
  "", "brick", "wood", "stone", "asphalt", "grass", "glass", "metal"
};

static int WORLDMAP_TEXTUREFROMNAME(const char *name)
{
  for(int i = 1; i < WORLDMAPTEXTURE_COUNT; i++)
  {
    if(strcmp(name, WORLDMAP_TEXTURENAMES[i]) == 0)
    {
      return i;
    }
  }
  return -1;
}

/* Step 6: is this a usable texture NAME? A texture name
   is a plain name, never a path - the client turns it
   into a filename itself (a built-in, or an image file
   in the textures folder), so anything that could walk
   out of that folder is refused here: no '/', no '\\',
   no '.', no uppercase, no spaces, nothing but lowercase
   letters, digits, '-' and '_', and the name may not
   start with '-' or '_' (a leading '-' reads as a flag,
   a leading '_' as a private file). 1 to 47 characters,
   so it always fits the block's texturename field. */
static BOOL WORLDMAP_TEXTNAMEVALID(const char *name)
{
  if(!name || !name[0])
  {
    return FALSE;
  }
  size_t length = strlen(name);
  if(length > 47)
  {
    return FALSE;
  }
  if(name[0] == '-' || name[0] == '_')
  {
    return FALSE;
  }
  for(size_t i = 0; i < length; i++)
  {
    char c = name[i];
    BOOL ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
    if(!ok)
    {
      return FALSE;
    }
  }
  return TRUE;
}

static int WORLDMAP_MATERIALFROMNAME(const char *name)
{
  if(strcmp(name, "matte") == 0) return WORLDMAPMATERIAL_MATTE;
  if(strcmp(name, "glass") == 0) return WORLDMAPMATERIAL_GLASS;
  if(strcmp(name, "metal") == 0) return WORLDMAPMATERIAL_METAL;
  if(strcmp(name, "emissive") == 0) return WORLDMAPMATERIAL_EMISSIVE;
  if(strcmp(name, "water") == 0) return WORLDMAPMATERIAL_WATER;
  return -1;
}

/* Step 5: reads one flat JSON number array (a mesh's
   vertices, normals, uvs or indices) into a malloc'd
   float array. Every element must be a finite number and
   the element count must sit between mincount and
   maxcount; anything else frees and fails. The caller
   owns the array on success. */
static BOOL WORLDMAP_FLOATARRAY(cJSON *item, int mincount, int maxcount,
                                float **out, int *count)
{
  *out = NULL;
  *count = 0;
  if(!item || !cJSON_IsArray(item))
  {
    return FALSE;
  }
  int n = cJSON_GetArraySize(item);
  if(n < mincount || n > maxcount)
  {
    return FALSE;
  }
  float *values = (float *)malloc((size_t)n * sizeof(float));
  if(!values)
  {
    return FALSE;
  }
  for(int i = 0; i < n; i++)
  {
    cJSON *part = cJSON_GetArrayItem(item, i);
    if(!part || !cJSON_IsNumber(part) || !isfinite(part->valuedouble))
    {
      free(values);
      return FALSE;
    }
    values[i] = (float)part->valuedouble;
  }
  *out = values;
  *count = n;
  return TRUE;
}

/* Step 5: flat normals for a mesh the map gave no normals
   for - each triangle's own face normal, written to its
   three vertices (a later triangle overwrites an earlier
   one's normal on a shared vertex; flat shading is the
   honest look for generated geometry without normals). */
static void WORLDMAP_FLATNORMALS(const float *vertices, const unsigned short *indices,
                                 int indexcount, float *normals, int vertexcount)
{
  memset(normals, 0, (size_t)vertexcount * 3 * sizeof(float));
  for(int i = 0; i + 2 < indexcount; i += 3)
  {
    const float *a = vertices + (size_t)indices[i] * 3;
    const float *b = vertices + (size_t)indices[i + 1] * 3;
    const float *c = vertices + (size_t)indices[i + 2] * 3;
    float ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
    float vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
    float nx = uy * vz - uz * vy;
    float ny = uz * vx - ux * vz;
    float nz = ux * vy - uy * vx;
    float length = sqrtf(nx * nx + ny * ny + nz * nz);
    if(length > 0.0f)
    {
      nx /= length;
      ny /= length;
      nz /= length;
    }
    for(int k = 0; k < 3; k++)
    {
      float *target = normals + (size_t)indices[i + k] * 3;
      target[0] = nx;
      target[1] = ny;
      target[2] = nz;
    }
  }
}

/* Step 5: parses and validates one mesh's arrays out of
   an objects entry into locals the caller commits (or
   frees) at the end of the block parse. On success the
   block's size fields hold the bounding box when the map
   gave no usable size. */
static BOOL WORLDMAP_PARSEMESH(cJSON *entry, WORLDMAPBLOCK *block,
                               float **vertices, float **normals, float **uvs,
                               unsigned short **indices,
                               int *vertexcount, int *indexcount)
{
  *vertices = NULL;
  *normals = NULL;
  *uvs = NULL;
  *indices = NULL;
  *vertexcount = 0;
  *indexcount = 0;

  float *rawindices = NULL;
  int rawindexcount = 0;
  int floats = 0;

  if(!WORLDMAP_FLOATARRAY(cJSON_GetObjectItemCaseSensitive(entry, "vertices"),
                          3, WORLDMAP_MESHMAXVERTICES * 3, vertices, &floats))
  {
    return FALSE;
  }
  if(floats % 3 != 0)
  {
    goto fail;
  }
  *vertexcount = floats / 3;

  if(!WORLDMAP_FLOATARRAY(cJSON_GetObjectItemCaseSensitive(entry, "indices"),
                          3, WORLDMAP_MESHMAXINDICES, &rawindices, &rawindexcount))
  {
    goto fail;
  }
  if(rawindexcount % 3 != 0)
  {
    goto fail;
  }
  *indices = (unsigned short *)malloc((size_t)rawindexcount * sizeof(unsigned short));
  if(!*indices)
  {
    goto fail;
  }
  for(int i = 0; i < rawindexcount; i++)
  {
    double value = (double)rawindices[i];
    if(value < 0.0 || value != (double)(int)value || (int)value >= *vertexcount)
    {
      goto fail; /* an index must name an existing vertex, exactly */
    }
    (*indices)[i] = (unsigned short)(int)value;
  }
  *indexcount = rawindexcount;
  free(rawindices);
  rawindices = NULL;

  cJSON *normalsitem = cJSON_GetObjectItemCaseSensitive(entry, "normals");
  if(normalsitem)
  {
    int normalfloats = 0;
    if(!WORLDMAP_FLOATARRAY(normalsitem, *vertexcount * 3, *vertexcount * 3,
                            normals, &normalfloats))
    {
      goto fail;
    }
  }
  else
  {
    *normals = (float *)malloc((size_t)(*vertexcount) * 3 * sizeof(float));
    if(!*normals)
    {
      goto fail;
    }
    WORLDMAP_FLATNORMALS(*vertices, *indices, *indexcount, *normals, *vertexcount);
  }

  cJSON *uvsitem = cJSON_GetObjectItemCaseSensitive(entry, "uvs");
  if(uvsitem)
  {
    int uvfloats = 0;
    if(!WORLDMAP_FLOATARRAY(uvsitem, *vertexcount * 2, *vertexcount * 2,
                            uvs, &uvfloats))
    {
      goto fail;
    }
  }
  else
  {
    *uvs = (float *)calloc((size_t)(*vertexcount) * 2, sizeof(float));
    if(!*uvs)
    {
      goto fail;
    }
  }

  /* size is optional for a mesh: without a usable one the
     bounding box stands in (it is also where the label
     floats, via sy). */
  {
    float size[3];
    if(WORLDMAP_VEC(cJSON_GetObjectItemCaseSensitive(entry, "size"), size, 3)
       && isfinite(size[0]) && isfinite(size[1]) && isfinite(size[2]))
    {
      block->sx = size[0];
      block->sy = size[1];
      block->sz = size[2];
    }
    else
    {
      float minx = (*vertices)[0], maxx = (*vertices)[0];
      float miny = (*vertices)[1], maxy = (*vertices)[1];
      float minz = (*vertices)[2], maxz = (*vertices)[2];
      for(int i = 1; i < *vertexcount; i++)
      {
        const float *p = *vertices + (size_t)i * 3;
        if(p[0] < minx) minx = p[0];
        if(p[0] > maxx) maxx = p[0];
        if(p[1] < miny) miny = p[1];
        if(p[1] > maxy) maxy = p[1];
        if(p[2] < minz) minz = p[2];
        if(p[2] > maxz) maxz = p[2];
      }
      block->sx = maxx - minx;
      block->sy = maxy - miny;
      block->sz = maxz - minz;
    }
  }
  return TRUE;

fail:
  free(*vertices);
  free(*normals);
  free(*uvs);
  free(*indices);
  free(rawindices);
  *vertices = NULL;
  *normals = NULL;
  *uvs = NULL;
  *indices = NULL;
  *vertexcount = 0;
  *indexcount = 0;
  return FALSE;
}

/* Fills one block from one objects entry. Returns FALSE
   when the entry misses a required field or names a type
   this client does not know; the caller skips it. */
static BOOL WORLDMAP_PARSEBLOCK(cJSON *entry, WORLDMAPBLOCK *block)
{
  memset(block, 0, sizeof(WORLDMAPBLOCK));
  block->a = 255;
  block->material = WORLDMAPMATERIAL_MATTE;

  /* step 5 mesh arrays live in locals until the whole
     entry has parsed; they are committed to the block at
     the end, so a late failure frees them here instead of
     leaking them into a skipped slot. */
  float *meshvertices = NULL;
  float *meshnormals = NULL;
  float *meshuvs = NULL;
  unsigned short *meshindices = NULL;
  int meshvertexcount = 0;
  int meshindexcount = 0;

  cJSON *id = cJSON_GetObjectItemCaseSensitive(entry, "id");
  cJSON *type = cJSON_GetObjectItemCaseSensitive(entry, "type");
  if(!id || !cJSON_IsString(id) || !id->valuestring || !id->valuestring[0])
  {
    return FALSE;
  }
  if(!type || !cJSON_IsString(type) || !type->valuestring)
  {
    return FALSE;
  }
  if(strcmp(type->valuestring, "box") == 0)
  {
    block->type = WORLDMAPTYPE_BOX;
  }
  else if(strcmp(type->valuestring, "sphere") == 0)
  {
    block->type = WORLDMAPTYPE_SPHERE;
  }
  else if(strcmp(type->valuestring, "mesh") == 0)
  {
    block->type = WORLDMAPTYPE_MESH;
  }
  else
  {
    return FALSE; /* a future shape this client cannot draw yet */
  }

  float position[3];
  if(!WORLDMAP_VEC(cJSON_GetObjectItemCaseSensitive(entry, "position"), position, 3))
  {
    return FALSE;
  }
  block->px = position[0];
  block->py = position[1];
  block->pz = position[2];

  if(block->type == WORLDMAPTYPE_BOX)
  {
    float size[3];
    if(!WORLDMAP_VEC(cJSON_GetObjectItemCaseSensitive(entry, "size"), size, 3))
    {
      return FALSE;
    }
    block->sx = size[0];
    block->sy = size[1];
    block->sz = size[2];
  }
  else if(block->type == WORLDMAPTYPE_SPHERE)
  {
    float size[1];
    if(!WORLDMAP_VEC(cJSON_GetObjectItemCaseSensitive(entry, "size"), size, 1))
    {
      return FALSE;
    }
    block->sx = size[0];
    block->sy = size[0];
    block->sz = size[0];
  }
  else if(!WORLDMAP_PARSEMESH(entry, block, &meshvertices, &meshnormals, &meshuvs,
                              &meshindices, &meshvertexcount, &meshindexcount))
  {
    return FALSE; /* the helper has already freed its locals */
  }

  cJSON *colour = cJSON_GetObjectItemCaseSensitive(entry, "colour");
  if(!colour || !cJSON_IsArray(colour) || cJSON_GetArraySize(colour) < 3)
  {
    free(meshvertices);
    free(meshnormals);
    free(meshuvs);
    free(meshindices);
    return FALSE;
  }
  int channels[4] = {0, 0, 0, 255};
  int nchannels = cJSON_GetArraySize(colour);
  if(nchannels > 4)
  {
    nchannels = 4;
  }
  for(int i = 0; i < nchannels; i++)
  {
    cJSON *part = cJSON_GetArrayItem(colour, i);
    if(!part || !cJSON_IsNumber(part))
    {
      free(meshvertices);
      free(meshnormals);
      free(meshuvs);
      free(meshindices);
      return FALSE;
    }
    channels[i] = WORLDMAP_CLAMPCOLOUR(part->valuedouble);
  }
  block->r = channels[0];
  block->g = channels[1];
  block->b = channels[2];
  block->a = channels[3];

  /* Step 5, all optional: rotation in degrees (a
     malformed one is ignored, like a malformed label),
     and the texture/material names. An unknown NAME is
     worth one log line, because the block then quietly
     looks plainer than its author meant. */
  {
    float rotation[3];
    if(WORLDMAP_VEC(cJSON_GetObjectItemCaseSensitive(entry, "rotation"), rotation, 3)
       && isfinite(rotation[0]) && isfinite(rotation[1]) && isfinite(rotation[2]))
    {
      block->rotx = rotation[0];
      block->roty = rotation[1];
      block->rotz = rotation[2];
    }
    cJSON *texture = cJSON_GetObjectItemCaseSensitive(entry, "texture");
    if(texture && cJSON_IsString(texture) && texture->valuestring)
    {
      int found = WORLDMAP_TEXTUREFROMNAME(texture->valuestring);
      if(found >= 0)
      {
        block->texture = found;
        snprintf(block->texturename, sizeof(block->texturename), "%s", texture->valuestring);
      }
      else if(WORLDMAP_TEXTNAMEVALID(texture->valuestring))
      {
        /* step 6: not a built-in, but a clean name - an
           external texture. The parser keeps the name;
           app.c looks the image file up when the world
           loads (and logs once when no file exists). */
        snprintf(block->texturename, sizeof(block->texturename), "%s", texture->valuestring);
      }
      else
      {
        E("worldmap: block '%s': invalid texture name '%s', flat colour used",
          id->valuestring, texture->valuestring);
      }
    }
    cJSON *material = cJSON_GetObjectItemCaseSensitive(entry, "material");
    if(material && cJSON_IsString(material) && material->valuestring)
    {
      int found = WORLDMAP_MATERIALFROMNAME(material->valuestring);
      if(found >= 0)
      {
        block->material = found;
      }
      else
      {
        E("worldmap: block '%s': unknown material '%s', matte used",
          id->valuestring, material->valuestring);
      }
    }
    /* Step 6: an optional point light on the block.
       Only an object counts; inside it every field is
       optional and forgiving on its own - a bad colour
       keeps the warm default, a bad number keeps its
       default, and the values are clamped to the
       documented ranges. */
    cJSON *light = cJSON_GetObjectItemCaseSensitive(entry, "light");
    if(light && cJSON_IsObject(light))
    {
      block->haslight = TRUE;
      block->lightr = 1.0f;
      block->lightg = 200.0f / 255.0f;
      block->lightb = 140.0f / 255.0f;
      block->lightintensity = 1.0f;
      block->lightrange = 6.0f;
      float lightcolour[3];
      if(WORLDMAP_VEC(cJSON_GetObjectItemCaseSensitive(light, "colour"), lightcolour, 3))
      {
        block->lightr = lightcolour[0] / 255.0f;
        block->lightg = lightcolour[1] / 255.0f;
        block->lightb = lightcolour[2] / 255.0f;
        if(block->lightr < 0.0f) block->lightr = 0.0f;
        if(block->lightr > 1.0f) block->lightr = 1.0f;
        if(block->lightg < 0.0f) block->lightg = 0.0f;
        if(block->lightg > 1.0f) block->lightg = 1.0f;
        if(block->lightb < 0.0f) block->lightb = 0.0f;
        if(block->lightb > 1.0f) block->lightb = 1.0f;
      }
      cJSON *intensity = cJSON_GetObjectItemCaseSensitive(light, "intensity");
      if(intensity && cJSON_IsNumber(intensity) && isfinite(intensity->valuedouble))
      {
        block->lightintensity = (float)intensity->valuedouble;
        if(block->lightintensity < 0.0f) block->lightintensity = 0.0f;
        if(block->lightintensity > 4.0f) block->lightintensity = 4.0f;
      }
      cJSON *range = cJSON_GetObjectItemCaseSensitive(light, "range");
      if(range && cJSON_IsNumber(range) && isfinite(range->valuedouble))
      {
        block->lightrange = (float)range->valuedouble;
        if(block->lightrange < 0.5f) block->lightrange = 0.5f;
        if(block->lightrange > 30.0f) block->lightrange = 30.0f;
      }
    }
  }

  snprintf(block->id, sizeof(block->id), "%s", id->valuestring);

  cJSON *label = cJSON_GetObjectItemCaseSensitive(entry, "label");
  if(label && cJSON_IsString(label) && label->valuestring)
  {
    block->haslabel = TRUE;
    snprintf(block->label, sizeof(block->label), "%s", label->valuestring);
  }

  cJSON *script = cJSON_GetObjectItemCaseSensitive(entry, "script");
  if(script && cJSON_IsString(script) && script->valuestring && script->valuestring[0])
  {
    block->script = strdup(script->valuestring);
    if(!block->script)
    {
      free(meshvertices);
      free(meshnormals);
      free(meshuvs);
      free(meshindices);
      return FALSE;
    }
  }

  cJSON *fields = cJSON_GetObjectItemCaseSensitive(entry, "fields");
  if(fields && cJSON_IsObject(fields))
  {
    block->fieldsjson = cJSON_PrintUnformatted(fields);
    if(!block->fieldsjson)
    {
      free(block->script);
      block->script = NULL;
      free(meshvertices);
      free(meshnormals);
      free(meshuvs);
      free(meshindices);
      return FALSE;
    }
  }

  block->vertices = meshvertices;
  block->normals = meshnormals;
  block->uvs = meshuvs;
  block->indices = meshindices;
  block->vertexcount = meshvertexcount;
  block->indexcount = meshindexcount;

  block->used = TRUE;
  return TRUE;
}

WORLDMAP *WORLDMAP_PARSE(const char *json)
{
  if(!json)
  {
    return NULL;
  }
  cJSON *root = cJSON_Parse(json);
  if(!root || !cJSON_IsObject(root))
  {
    cJSON_Delete(root);
    return NULL;
  }

  WORLDMAP *v = (WORLDMAP *)calloc(1, sizeof(WORLDMAP));
  if(!v)
  {
    cJSON_Delete(root);
    return NULL;
  }

  /* Step 6: the sky is a top-level name, read even when
     the document carries no objects at all. */
  cJSON *sky = cJSON_GetObjectItemCaseSensitive(root, "sky");
  if(sky && cJSON_IsString(sky) && sky->valuestring)
  {
    if(strcmp(sky->valuestring, "space") == 0)
    {
      v->sky = WORLDMAPSKY_SPACE;
    }
    else if(strcmp(sky->valuestring, "daynight") != 0)
    {
      E("worldmap: unknown sky '%s', daynight used", sky->valuestring);
    }
  }

  /* Step 7a: the fog is a top-level wish beside the
     sky - a bare density number, the string "off", or
     an object with a "density" number. Anything else
     is ignored with one log line and the client's
     default serves (fogset stays FALSE). A density
     clamps to 0..0.2 like every other map number
     clamps to its documented range; "off" is stored
     as a negative density. */
  cJSON *fog = cJSON_GetObjectItemCaseSensitive(root, "fog");
  if(fog)
  {
    double density = 0.0;
    BOOL have = FALSE;
    BOOL off = FALSE;
    if(cJSON_IsNumber(fog) && isfinite(fog->valuedouble))
    {
      density = fog->valuedouble;
      have = TRUE;
    }
    else if(cJSON_IsString(fog) && fog->valuestring && strcmp(fog->valuestring, "off") == 0)
    {
      off = TRUE;
      have = TRUE;
    }
    else if(cJSON_IsObject(fog))
    {
      cJSON *inner = cJSON_GetObjectItemCaseSensitive(fog, "density");
      if(inner && cJSON_IsNumber(inner) && isfinite(inner->valuedouble))
      {
        density = inner->valuedouble;
        have = TRUE;
      }
    }
    if(have)
    {
      v->fogset = TRUE;
      if(off)
      {
        v->fogdensity = -1.0f;
      }
      else
      {
        if(density < 0.0) density = 0.0;
        if(density > 0.2) density = 0.2;
        v->fogdensity = (float)density;
      }
    }
    else
    {
      E("worldmap: fog value not understood - the default fog serves");
    }
  }

  cJSON *objects = cJSON_GetObjectItemCaseSensitive(root, "objects");
  if(!objects)
  {
    cJSON_Delete(root);
    return v; /* a map without objects: an empty scene, not an error */
  }
  if(!cJSON_IsArray(objects))
  {
    WORLDMAP_DESTROY(v);
    cJSON_Delete(root);
    return NULL;
  }

  int entries = cJSON_GetArraySize(objects);
  if(entries > 0)
  {
    v->blocks = (WORLDMAPBLOCK *)calloc((size_t)entries, sizeof(WORLDMAPBLOCK));
    if(!v->blocks)
    {
      WORLDMAP_DESTROY(v);
      cJSON_Delete(root);
      return NULL;
    }
  }
  cJSON *entry = NULL;
  cJSON_ArrayForEach(entry, objects)
  {
    if(!entry || !cJSON_IsObject(entry))
    {
      continue;
    }
    if(WORLDMAP_PARSEBLOCK(entry, &v->blocks[v->count]))
    {
      v->count++;
    }
    else
    {
      cJSON *id = cJSON_GetObjectItemCaseSensitive(entry, "id");
      E("worldmap: block '%s' skipped (unknown type or missing fields)",
        id && cJSON_IsString(id) && id->valuestring ? id->valuestring : "?");
    }
  }

  cJSON_Delete(root);
  return v;
}

void WORLDMAP_DESTROY(WORLDMAP *v)
{
  if(!v)
  {
    return;
  }
  for(int i = 0; i < v->count; i++)
  {
    free(v->blocks[i].script);
    free(v->blocks[i].fieldsjson);
    free(v->blocks[i].vertices);
    free(v->blocks[i].normals);
    free(v->blocks[i].uvs);
    free(v->blocks[i].indices);
  }
  free(v->blocks);
  free(v);
}

WORLDMAPBLOCK *WORLDMAP_FINDBLOCK(WORLDMAP *v, const char *id)
{
  if(!v || !id)
  {
    return NULL;
  }
  for(int i = 0; i < v->count; i++)
  {
    if(v->blocks[i].used && strcmp(v->blocks[i].id, id) == 0)
    {
      return &v->blocks[i];
    }
  }
  return NULL;
}
