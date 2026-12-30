#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void copy_str(char *dst, int dst_size, const char *src)
{
    if (!dst || dst_size <= 0) return;
    if (!src) src = "";
    snprintf(dst, (size_t)dst_size, "%s", src);
}

static void set_str(char *dst, int dst_size, const char *value)
{
    if (value && *value) copy_str(dst, dst_size, value);
}

static void apply(CONFIG *v, const char *key, const char *value)
{
    if (!key || !value) return;
    if (strcmp(key, "axonurl") == 0) set_str(v->axonurl, (int)sizeof(v->axonurl), value);
    else if (strcmp(key, "apibaseurl") == 0) set_str(v->apibaseurl, (int)sizeof(v->apibaseurl), value);
    else if (strcmp(key, "apikey") == 0) set_str(v->apikey, (int)sizeof(v->apikey), value);
    else if (strcmp(key, "userid") == 0) set_str(v->userid, (int)sizeof(v->userid), value);
    else if (strcmp(key, "worldid") == 0)
    {
        long long worldid = strtoll(value, NULL, 10);
        if (worldid > 0) v->worldid = worldid;
    }
}

static void apply_env(CONFIG *v, const char *key)
{
    char envname[64];
    snprintf(envname, sizeof(envname), "SUBWORLDS_%s", key);
    for (char *p = envname; *p; p++)
    {
        if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 'a' + 'A');
    }
    const char *value = getenv(envname);
    if (value && *value) apply(v, key, value);
}

CONFIG *CONFIG_CREATE(const char *path)
{
    CONFIG *v = (CONFIG *)calloc(1, sizeof(CONFIG));
    if (!v) return NULL;

    if (path) copy_str(v->path, (int)sizeof(v->path), path);

    /* defaults: Dirk's local Axon (his local stack runs Axon
       on 17903, not the design default), no credentials (the
       Upworld still opens; entering a world refuses politely
       until apikey and userid are filled in), and world 1 -
       the family home of the Subworlds design round. */
    copy_str(v->axonurl, (int)sizeof(v->axonurl), "ws://127.0.0.1:17903");
    copy_str(v->apibaseurl, (int)sizeof(v->apibaseurl), "http://127.0.0.1:17901");
    v->worldid = 1;

    /* config file: key=value lines, # starts a comment */
    if (path)
    {
        FILE *file = fopen(path, "r");
        if (file)
        {
            char line[1024];
            while (fgets(line, (int)sizeof(line), file))
            {
                char *hash = strchr(line, '#');
                if (hash) *hash = '\0';
                char *eq = strchr(line, '=');
                if (!eq) continue;
                *eq = '\0';
                char *key = line;
                char *value = eq + 1;
                while (*key == ' ' || *key == '\t') key++;
                char *end = key + strlen(key);
                while (end > key && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n')) *--end = '\0';
                while (*value == ' ' || *value == '\t') value++;
                end = value + strlen(value);
                while (end > value && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n')) *--end = '\0';
                apply(v, key, value);
            }
            fclose(file);
        }
    }

    /* environment wins over the file */
    const char *keys[] = {"axonurl", "apibaseurl", "apikey", "userid", "worldid", NULL};
    for (int i = 0; keys[i]; i++) apply_env(v, keys[i]);

    return v;
}

void CONFIG_DESTROY(CONFIG *v)
{
    if (!v) return;
    free(v);
}
