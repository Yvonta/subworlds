#define _POSIX_C_SOURCE 199309L

#include "smartscript.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* QuickJS's header inlines trip -Wextra's unused-parameter
   in any includer; the noise is the vendored header's, not
   this file's, so it is silenced around the include only. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wcast-function-type"
#include "quickjs.h"
#pragma GCC diagnostic pop

#include "log.h"

#define SMARTSCRIPT_MEMORYLIMIT (16 * 1024 * 1024)

static double SMARTSCRIPT_NOW(void)
{
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (double)ts.tv_sec + (double)ts.tv_nsec / 1000000000.0;
}

/* QuickJS calls this while a script runs; past the call's
   deadline it answers 1 and QuickJS raises an interrupt
   exception in the script - the while (true) {} case lands
   here, not in a hung frame loop. */
static int SMARTSCRIPT_INTERRUPT(JSRuntime *rt, void *opaque)
{
  (void)rt;
  SMARTSCRIPTBLOCK *script = (SMARTSCRIPTBLOCK *)opaque;
  if(!script)
  {
    return 0;
  }
  return SMARTSCRIPT_NOW() > script->deadline ? 1 : 0;
}

static WORLDMAPBLOCK *SMARTSCRIPT_BLOCK(JSContext *ctx)
{
  return (WORLDMAPBLOCK *)JS_GetContextOpaque(ctx);
}

/* ---- the script API ------------------------------------- */

static JSValue SMARTSCRIPT_GETCOLOUR(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
  (void)this_val; (void)argc; (void)argv;
  WORLDMAPBLOCK *block = SMARTSCRIPT_BLOCK(ctx);
  JSValue array = JS_NewArray(ctx);
  if(!block)
  {
    return array;
  }
  JS_SetPropertyUint32(ctx, array, 0, JS_NewInt32(ctx, block->r));
  JS_SetPropertyUint32(ctx, array, 1, JS_NewInt32(ctx, block->g));
  JS_SetPropertyUint32(ctx, array, 2, JS_NewInt32(ctx, block->b));
  return array;
}

static JSValue SMARTSCRIPT_SETCOLOUR(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
  (void)this_val;
  WORLDMAPBLOCK *block = SMARTSCRIPT_BLOCK(ctx);
  if(block && argc >= 3)
  {
    int32_t channels[3] = {0, 0, 0};
    for(int i = 0; i < 3; i++)
    {
      JS_ToInt32(ctx, &channels[i], argv[i]);
      if(channels[i] < 0) channels[i] = 0;
      if(channels[i] > 255) channels[i] = 255;
    }
    block->r = channels[0];
    block->g = channels[1];
    block->b = channels[2];
  }
  return JS_UNDEFINED;
}

static JSValue SMARTSCRIPT_GETLABEL(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
  (void)this_val; (void)argc; (void)argv;
  WORLDMAPBLOCK *block = SMARTSCRIPT_BLOCK(ctx);
  return JS_NewString(ctx, block ? block->label : "");
}

static JSValue SMARTSCRIPT_SETLABEL(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
  (void)this_val;
  WORLDMAPBLOCK *block = SMARTSCRIPT_BLOCK(ctx);
  if(block && argc >= 1)
  {
    const char *text = JS_ToCString(ctx, argv[0]);
    if(text)
    {
      snprintf(block->label, sizeof(block->label), "%s", text);
      block->haslabel = TRUE;
      JS_FreeCString(ctx, text);
    }
  }
  return JS_UNDEFINED;
}

static JSValue SMARTSCRIPT_GETPOSITION(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
  (void)this_val; (void)argc; (void)argv;
  WORLDMAPBLOCK *block = SMARTSCRIPT_BLOCK(ctx);
  JSValue array = JS_NewArray(ctx);
  if(!block)
  {
    return array;
  }
  JS_SetPropertyUint32(ctx, array, 0, JS_NewFloat64(ctx, block->px));
  JS_SetPropertyUint32(ctx, array, 1, JS_NewFloat64(ctx, block->py));
  JS_SetPropertyUint32(ctx, array, 2, JS_NewFloat64(ctx, block->pz));
  return array;
}

static JSValue SMARTSCRIPT_GETOFFSET(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
  (void)this_val; (void)argc; (void)argv;
  WORLDMAPBLOCK *block = SMARTSCRIPT_BLOCK(ctx);
  JSValue array = JS_NewArray(ctx);
  if(!block)
  {
    return array;
  }
  JS_SetPropertyUint32(ctx, array, 0, JS_NewFloat64(ctx, block->offx));
  JS_SetPropertyUint32(ctx, array, 1, JS_NewFloat64(ctx, block->offy));
  JS_SetPropertyUint32(ctx, array, 2, JS_NewFloat64(ctx, block->offz));
  return array;
}

static JSValue SMARTSCRIPT_SETOFFSET(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
  (void)this_val;
  WORLDMAPBLOCK *block = SMARTSCRIPT_BLOCK(ctx);
  if(block && argc >= 3)
  {
    double offset[3] = {0, 0, 0};
    for(int i = 0; i < 3; i++)
    {
      JS_ToFloat64(ctx, &offset[i], argv[i]);
    }
    block->offx = (float)offset[0];
    block->offy = (float)offset[1];
    block->offz = (float)offset[2];
  }
  return JS_UNDEFINED;
}

static JSValue SMARTSCRIPT_GETROTATION(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
  (void)this_val; (void)argc; (void)argv;
  WORLDMAPBLOCK *block = SMARTSCRIPT_BLOCK(ctx);
  JSValue array = JS_NewArray(ctx);
  if(!block)
  {
    return array;
  }
  JS_SetPropertyUint32(ctx, array, 0, JS_NewFloat64(ctx, block->rotx));
  JS_SetPropertyUint32(ctx, array, 1, JS_NewFloat64(ctx, block->roty));
  JS_SetPropertyUint32(ctx, array, 2, JS_NewFloat64(ctx, block->rotz));
  return array;
}

static JSValue SMARTSCRIPT_SETROTATION(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
  (void)this_val;
  WORLDMAPBLOCK *block = SMARTSCRIPT_BLOCK(ctx);
  if(block && argc >= 3)
  {
    double rotation[3] = {0, 0, 0};
    for(int i = 0; i < 3; i++)
    {
      JS_ToFloat64(ctx, &rotation[i], argv[i]);
    }
    block->rotx = (float)rotation[0];
    block->roty = (float)rotation[1];
    block->rotz = (float)rotation[2];
  }
  return JS_UNDEFINED;
}

/* Step 6: the block as a point light, driven from a
   script - setLight(r, g, b) turns the block into a
   light of that colour (0-255, like setColour) at the
   default strength; two optional arguments follow the
   map's own shape: setLight(r, g, b, intensity, range),
   intensity 0-4 (0 switches the light off) and range in
   metres. Values clamp exactly like the map parser's,
   so a script and a map entry can never disagree about
   what a number means. */
static JSValue SMARTSCRIPT_SETLIGHT(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
  (void)this_val;
  WORLDMAPBLOCK *block = SMARTSCRIPT_BLOCK(ctx);
  if(block && argc >= 3)
  {
    int32_t channels[3] = {0, 0, 0};
    for(int i = 0; i < 3; i++)
    {
      JS_ToInt32(ctx, &channels[i], argv[i]);
      if(channels[i] < 0) channels[i] = 0;
      if(channels[i] > 255) channels[i] = 255;
    }
    block->lightr = (float)channels[0] / 255.0f;
    block->lightg = (float)channels[1] / 255.0f;
    block->lightb = (float)channels[2] / 255.0f;
    block->lightintensity = 1.0f;
    block->lightrange = 6.0f;
    block->haslight = TRUE;
    if(argc >= 4)
    {
      double intensity = 0;
      JS_ToFloat64(ctx, &intensity, argv[3]);
      if(isfinite(intensity))
      {
        if(intensity < 0.0) intensity = 0.0;
        if(intensity > 4.0) intensity = 4.0;
        block->lightintensity = (float)intensity;
      }
    }
    if(argc >= 5)
    {
      double range = 0;
      JS_ToFloat64(ctx, &range, argv[4]);
      if(isfinite(range))
      {
        if(range < 0.5) range = 0.5;
        if(range > 30.0) range = 30.0;
        block->lightrange = (float)range;
      }
    }
  }
  return JS_UNDEFINED;
}

/* getLight() -> [r, g, b, intensity, range], the colour
   back in 0-255 like getColour gives it. A block that
   is not a light answers an empty array. */
static JSValue SMARTSCRIPT_GETLIGHT(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
  (void)this_val; (void)argc; (void)argv;
  WORLDMAPBLOCK *block = SMARTSCRIPT_BLOCK(ctx);
  JSValue array = JS_NewArray(ctx);
  if(!block || !block->haslight)
  {
    return array;
  }
  JS_SetPropertyUint32(ctx, array, 0, JS_NewInt32(ctx, (int)(block->lightr * 255.0f + 0.5f)));
  JS_SetPropertyUint32(ctx, array, 1, JS_NewInt32(ctx, (int)(block->lightg * 255.0f + 0.5f)));
  JS_SetPropertyUint32(ctx, array, 2, JS_NewInt32(ctx, (int)(block->lightb * 255.0f + 0.5f)));
  JS_SetPropertyUint32(ctx, array, 3, JS_NewFloat64(ctx, block->lightintensity));
  JS_SetPropertyUint32(ctx, array, 4, JS_NewFloat64(ctx, block->lightrange));
  return array;
}

/* Step 6: the local time of day as a number - hours in
   [0, 24), 18.5 for half past six in the evening. The
   world's time is the family timezone (the machine's
   local time, decision 37), the same clock daylight.c
   drives the sun with, so a script that switches its
   lamp on when timeOfDay() passes 18 agrees with the
   sky outside. now() cannot serve this: it counts
   seconds since the world was entered. */
static JSValue SMARTSCRIPT_TIMEOFDAY(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
  (void)this_val; (void)argc; (void)argv;
  (void)ctx;
  time_t now = time(NULL);
  struct tm local;
  localtime_r(&now, &local);
  double hours = (double)local.tm_hour + (double)local.tm_min / 60.0 + (double)local.tm_sec / 3600.0;
  return JS_NewFloat64(ctx, hours);
}

static JSValue SMARTSCRIPT_NOWFUNCTION(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
  (void)this_val; (void)argc; (void)argv;
  SMARTSCRIPTBLOCK *script = (SMARTSCRIPTBLOCK *)JS_GetRuntimeOpaque(JS_GetRuntime(ctx));
  SMARTSCRIPTS *v = script ? (SMARTSCRIPTS *)script->owner : NULL;
  return JS_NewFloat64(ctx, v ? v->clock : 0.0);
}

static JSValue SMARTSCRIPT_LOG(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
  (void)this_val;
  WORLDMAPBLOCK *block = SMARTSCRIPT_BLOCK(ctx);
  if(block && argc >= 1)
  {
    const char *text = JS_ToCString(ctx, argv[0]);
    if(text)
    {
      E("script %s: %s", block->id, text);
      JS_FreeCString(ctx, text);
    }
  }
  return JS_UNDEFINED;
}

/* ---- pausing -------------------------------------------- */

/* Reads the pending exception as one short line. */
static void SMARTSCRIPT_EXCEPTIONTEXT(JSContext *ctx, char *out, int outsize)
{
  JSValue exception = JS_GetException(ctx);
  const char *text = NULL;
  if(JS_IsError(ctx, exception))
  {
    JSValue message = JS_GetPropertyStr(ctx, exception, "message");
    if(JS_IsString(message))
    {
      text = JS_ToCString(ctx, message);
      if(text)
      {
        snprintf(out, (size_t)outsize, "%s", text);
        JS_FreeCString(ctx, text);
      }
    }
    JS_FreeValue(ctx, message);
  }
  if(!text)
  {
    text = JS_ToCString(ctx, exception);
    if(text)
    {
      snprintf(out, (size_t)outsize, "%s", text);
      JS_FreeCString(ctx, text);
    }
    else
    {
      snprintf(out, (size_t)outsize, "unknown script error");
    }
  }
  JS_FreeValue(ctx, exception);
}

/* The one door every script failure leaves through: the
   block is marked paused and never called again, the
   reason is logged and kept for the app's debug line.
   In the design's words the owner still has to be
   notified; in this client slice the log + debug line are
   that notice (server-side notification is a later slice). */
static void SMARTSCRIPT_PAUSE(SMARTSCRIPTS *v, SMARTSCRIPTBLOCK *script, const char *reason)
{
  WORLDMAPBLOCK *block = script->block;
  if(block->scriptpaused)
  {
    return;
  }
  block->scriptpaused = TRUE;
  v->pausedcount++;
  snprintf(v->lasterror, sizeof(v->lasterror), "block %.40s: %.200s", block->id, reason);
  E("script paused: %s", v->lasterror);
}

/* ---- calling events ------------------------------------- */

/* Calls one global event function under the budget. Any
   failure - interrupt, throw - pauses the script. */
static void SMARTSCRIPT_CALL(SMARTSCRIPTS *v, SMARTSCRIPTBLOCK *script,
                             const char *name, int argc, JSValue *argv)
{
  if(!script->loaded || script->block->scriptpaused)
  {
    return;
  }
  JSContext *ctx = (JSContext *)script->context;
  JSRuntime *rt = (JSRuntime *)script->runtime;
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue function = JS_GetPropertyStr(ctx, global, name);
  if(!JS_IsFunction(ctx, function))
  {
    JS_FreeValue(ctx, function);
    JS_FreeValue(ctx, global);
    return;
  }

  script->deadline = SMARTSCRIPT_NOW() + v->budgetms / 1000.0;
  JS_SetInterruptHandler(rt, SMARTSCRIPT_INTERRUPT, script);
  JSValue result = JS_Call(ctx, function, global, argc, argv);
  JS_SetInterruptHandler(rt, NULL, NULL);
  if(JS_IsException(result))
  {
    char reason[224];
    SMARTSCRIPT_EXCEPTIONTEXT(ctx, reason, (int)sizeof(reason));
    SMARTSCRIPT_PAUSE(v, script, reason);
  }
  JS_FreeValue(ctx, result);
  JS_FreeValue(ctx, function);
  JS_FreeValue(ctx, global);
}

/* ---- create / destroy ----------------------------------- */

static void SMARTSCRIPT_REGISTERAPI(JSContext *ctx)
{
  JSValue global = JS_GetGlobalObject(ctx);
  JS_SetPropertyStr(ctx, global, "getColour",
                    JS_NewCFunction(ctx, SMARTSCRIPT_GETCOLOUR, "getColour", 0));
  JS_SetPropertyStr(ctx, global, "setColour",
                    JS_NewCFunction(ctx, SMARTSCRIPT_SETCOLOUR, "setColour", 3));
  JS_SetPropertyStr(ctx, global, "getLabel",
                    JS_NewCFunction(ctx, SMARTSCRIPT_GETLABEL, "getLabel", 0));
  JS_SetPropertyStr(ctx, global, "setLabel",
                    JS_NewCFunction(ctx, SMARTSCRIPT_SETLABEL, "setLabel", 1));
  JS_SetPropertyStr(ctx, global, "getPosition",
                    JS_NewCFunction(ctx, SMARTSCRIPT_GETPOSITION, "getPosition", 0));
  JS_SetPropertyStr(ctx, global, "getOffset",
                    JS_NewCFunction(ctx, SMARTSCRIPT_GETOFFSET, "getOffset", 0));
  JS_SetPropertyStr(ctx, global, "setOffset",
                    JS_NewCFunction(ctx, SMARTSCRIPT_SETOFFSET, "setOffset", 3));
  JS_SetPropertyStr(ctx, global, "getRotation",
                    JS_NewCFunction(ctx, SMARTSCRIPT_GETROTATION, "getRotation", 0));
  JS_SetPropertyStr(ctx, global, "setRotation",
                    JS_NewCFunction(ctx, SMARTSCRIPT_SETROTATION, "setRotation", 3));
  JS_SetPropertyStr(ctx, global, "setLight",
                    JS_NewCFunction(ctx, SMARTSCRIPT_SETLIGHT, "setLight", 3));
  JS_SetPropertyStr(ctx, global, "getLight",
                    JS_NewCFunction(ctx, SMARTSCRIPT_GETLIGHT, "getLight", 0));
  JS_SetPropertyStr(ctx, global, "timeOfDay",
                    JS_NewCFunction(ctx, SMARTSCRIPT_TIMEOFDAY, "timeOfDay", 0));
  JS_SetPropertyStr(ctx, global, "now",
                    JS_NewCFunction(ctx, SMARTSCRIPT_NOWFUNCTION, "now", 0));
  JS_SetPropertyStr(ctx, global, "log",
                    JS_NewCFunction(ctx, SMARTSCRIPT_LOG, "log", 1));
  JS_FreeValue(ctx, global);
}

SMARTSCRIPTS *SMARTSCRIPTS_CREATE(WORLDMAP *map)
{
  SMARTSCRIPTS *v = (SMARTSCRIPTS *)calloc(1, sizeof(SMARTSCRIPTS));
  if(!v)
  {
    return NULL;
  }
  v->map = map;
  v->budgetms = SMARTSCRIPTS_DEFAULTBUDGETMS;
  if(!map)
  {
    return v;
  }

  int scripted = 0;
  for(int i = 0; i < map->count; i++)
  {
    if(map->blocks[i].used && map->blocks[i].script)
    {
      scripted++;
    }
  }
  if(scripted == 0)
  {
    return v;
  }
  v->scripts = (SMARTSCRIPTBLOCK *)calloc((size_t)scripted, sizeof(SMARTSCRIPTBLOCK));
  if(!v->scripts)
  {
    free(v);
    return NULL;
  }

  for(int i = 0; i < map->count; i++)
  {
    WORLDMAPBLOCK *block = &map->blocks[i];
    if(!block->used || !block->script)
    {
      continue;
    }
    SMARTSCRIPTBLOCK *script = &v->scripts[v->count++];
    script->block = block;
    script->owner = v;

    JSRuntime *rt = JS_NewRuntime();
    if(!rt)
    {
      SMARTSCRIPT_PAUSE(v, script, "no memory for a script runtime");
      continue;
    }
    script->runtime = rt;
    JS_SetMemoryLimit(rt, SMARTSCRIPT_MEMORYLIMIT);
    JS_SetMaxStackSize(rt, 256 * 1024);
    JS_SetRuntimeOpaque(rt, script);

    JSContext *ctx = JS_NewContext(rt);
    if(!ctx)
    {
      SMARTSCRIPT_PAUSE(v, script, "no memory for a script context");
      continue;
    }
    script->context = ctx;
    JS_SetContextOpaque(ctx, block);
    SMARTSCRIPT_REGISTERAPI(ctx);

    /* the block's fields from the map, as a plain object */
    JSValue fields = block->fieldsjson
      ? JS_ParseJSON(ctx, block->fieldsjson, strlen(block->fieldsjson), block->id)
      : JS_NewObject(ctx);
    if(JS_IsException(fields))
    {
      char reason[224];
      SMARTSCRIPT_EXCEPTIONTEXT(ctx, reason, (int)sizeof(reason));
      JS_FreeValue(ctx, fields);
      fields = JS_NewObject(ctx);
      E("script %s: fields could not be read (%s); empty fields used", block->id, reason);
    }
    JSValue global = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, global, "fields", fields);
    JS_FreeValue(ctx, global);

    script->deadline = SMARTSCRIPT_NOW() + v->budgetms / 1000.0;
    JS_SetInterruptHandler(rt, SMARTSCRIPT_INTERRUPT, script);
    JSValue result = JS_Eval(ctx, block->script, strlen(block->script),
                             block->id, JS_EVAL_TYPE_GLOBAL);
    JS_SetInterruptHandler(rt, NULL, NULL);
    if(JS_IsException(result))
    {
      char reason[224];
      SMARTSCRIPT_EXCEPTIONTEXT(ctx, reason, (int)sizeof(reason));
      SMARTSCRIPT_PAUSE(v, script, reason);
    }
    else
    {
      script->loaded = TRUE;
    }
    JS_FreeValue(ctx, result);
  }
  return v;
}

void SMARTSCRIPTS_DESTROY(SMARTSCRIPTS *v)
{
  if(!v)
  {
    return;
  }
  for(int i = 0; i < v->count; i++)
  {
    SMARTSCRIPTBLOCK *script = &v->scripts[i];
    if(script->context)
    {
      JS_FreeContext((JSContext *)script->context);
    }
    if(script->runtime)
    {
      JS_FreeRuntime((JSRuntime *)script->runtime);
    }
  }
  free(v->scripts);
  free(v);
}

void SMARTSCRIPTS_SETBUDGET(SMARTSCRIPTS *v, double budgetms)
{
  if(v && budgetms > 0)
  {
    v->budgetms = budgetms;
  }
}

/* ---- per-frame work ------------------------------------- */

void SMARTSCRIPTS_TICK(SMARTSCRIPTS *v, float dt, float px, float py, float pz)
{
  (void)py;
  if(!v)
  {
    return;
  }
  v->clock += dt;
  const double radius2 = (double)SMARTSCRIPT_APPROACHRADIUS * (double)SMARTSCRIPT_APPROACHRADIUS;

  for(int i = 0; i < v->count; i++)
  {
    SMARTSCRIPTBLOCK *script = &v->scripts[i];
    WORLDMAPBLOCK *block = script->block;
    if(!script->loaded || block->scriptpaused)
    {
      continue;
    }
    double dx = (double)px - (double)block->px;
    double dz = (double)pz - (double)block->pz;
    BOOL near = (dx * dx + dz * dz) <= radius2;
    if(near && !block->near)
    {
      block->near = TRUE;
      SMARTSCRIPT_CALL(v, script, "onApproach", 0, NULL);
    }
    else if(!near && block->near)
    {
      block->near = FALSE;
      SMARTSCRIPT_CALL(v, script, "onLeave", 0, NULL);
    }
    if(block->scriptpaused)
    {
      continue;
    }
    JSContext *ctx = (JSContext *)script->context;
    JSValue dtvalue = JS_NewFloat64(ctx, dt);
    SMARTSCRIPT_CALL(v, script, "onTick", 1, &dtvalue);
    JS_FreeValue(ctx, dtvalue);
  }
}

BOOL SMARTSCRIPTS_USE(SMARTSCRIPTS *v, float px, float py, float pz)
{
  (void)py;
  if(!v)
  {
    return FALSE;
  }
  const double radius2 = (double)SMARTSCRIPT_APPROACHRADIUS * (double)SMARTSCRIPT_APPROACHRADIUS;
  SMARTSCRIPTBLOCK *best = NULL;
  double bestdistance2 = radius2;
  for(int i = 0; i < v->count; i++)
  {
    SMARTSCRIPTBLOCK *script = &v->scripts[i];
    WORLDMAPBLOCK *block = script->block;
    if(!script->loaded || block->scriptpaused)
    {
      continue;
    }
    double dx = (double)px - (double)block->px;
    double dz = (double)pz - (double)block->pz;
    double distance2 = dx * dx + dz * dz;
    if(distance2 <= bestdistance2)
    {
      best = script;
      bestdistance2 = distance2;
    }
  }
  if(!best)
  {
    return FALSE;
  }
  SMARTSCRIPT_CALL(v, best, "onUse", 0, NULL);
  return TRUE;
}
