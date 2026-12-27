#pragma once

/*
 * config - runtime configuration for the Subworlds client.
 *
 * Loaded the same way as the Yvonta API's, Axon's and Brains'
 * config (shared mechanism, decided 2026-12-15): built-in
 * defaults first, then a simple key=value file (see
 * subworlds.conf.example), then overridden by environment
 * variables of the same name in capitals with a SUBWORLDS_
 * prefix (SUBWORLDS_AXONURL, SUBWORLDS_APIKEY, ...). The
 * config file path comes from the --config argument, with a
 * SUBWORLDS_CONFIG environment fallback and a plain
 * subworlds.conf in the working directory as the default
 * (handled in main.c).
 *
 * The apikey is the application's maintainer Api-Token. The
 * API requires it on every call, login included, and Axon
 * requires it in the hello. Step 2 normally obtains the
 * player's userid login token by logging in; a userid in
 * this file is only the step-1 fallback pair with apikey.
 * Login passwords and issued userids are never stored in
 * this file by the client. Keep a filled-in file at 0600;
 * credential values are never logged.
 */

typedef struct {
    char path[512];     /* the config file's own path, as given (step 6: the external-texture lookup searches beside it) */
    char axonurl[512];  /* Axon WebSocket endpoint, ws:// or wss:// */
    char apibaseurl[512]; /* Yvonta API base URL; /appapi/v2 is appended */
    char apikey[512];   /* application Api-Token for API calls and the Axon hello */
    char userid[512];   /* fallback userid login token; normally issued after login */
    long long worldid;  /* the world the Upworld doors start on: it preselects a door after a login (and is the single door's world until a login lists the account's worlds). Stepping through a door sets the API account's worldid to the door's world first (worldset), so the landing follows the choice; the map drawn is the landed world's */
} CONFIG;

/* Reads the file at path (may be NULL or missing), then the
 * environment, on top of the built-in defaults. Always returns
 * a config. */
CONFIG *CONFIG_CREATE(const char *path);
void CONFIG_DESTROY(CONFIG *v);
