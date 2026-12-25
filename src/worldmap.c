#define _POSIX_C_SOURCE 200809L

#include "worldmap.h"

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

/* Fills one block from one objects entry. Returns FALSE
   when the entry misses a required field or names a type
   this client does not know; the caller skips it. */
static BOOL WORLDMAP_PARSEBLOCK(cJSON *entry, WORLDMAPBLOCK *block)
{
  memset(block, 0, sizeof(WORLDMAPBLOCK));
  block->a = 255;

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
  else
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

  cJSON *colour = cJSON_GetObjectItemCaseSensitive(entry, "colour");
  if(!colour || !cJSON_IsArray(colour) || cJSON_GetArraySize(colour) < 3)
  {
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
      return FALSE;
    }
    channels[i] = WORLDMAP_CLAMPCOLOUR(part->valuedouble);
  }
  block->r = channels[0];
  block->g = channels[1];
  block->b = channels[2];
  block->a = channels[3];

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
      return FALSE;
    }
  }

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
