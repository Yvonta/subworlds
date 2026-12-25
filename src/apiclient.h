#pragma once

/*
 * apiclient - the small Yvonta API login client for step 2.
 *
 * It follows the flow EgoLink proved against the built API:
 * every JSON-RPC call goes to <apibaseurl>/appapi/v2 with
 * the application Api-Token in the Api-Token header; login
 * returns a sessionid in result.data, and that sessionid is
 * then sent as a cookie next to the same header on the
 * useridissue call for the logged-in account. The issued
 * data.userid is the participant login token for Axon's
 * hello. A maintainer row cannot receive one: the API's
 * useridissue answers 1403 for it.
 *
 * The sessionid, the issued userid and the caller's
 * password are credentials. They live only in this struct's
 * memory, are wiped when it is destroyed, and are never
 * logged or written to a file.
 */

#include "commons.h"

#define APICLIENT_STAGELOGIN 1
#define APICLIENT_STAGEUSERIDISSUE 2
#define APICLIENT_STAGEMAPGET 3

typedef struct {
    char endpoint[640];  /* apibaseurl + /appapi/v2 */
    char apikey[512];    /* application Api-Token, memory only */
    char sessionid[128]; /* login session, memory only */
    char userid[512];    /* issued participant login token, memory only */
    long long accountid; /* numeric users.id from login data.userid */
    long long mapversion; /* map version of the last mapget, 0 = none */
    char email[254];
    char name[128];
    char role[32];
    int code;            /* API result code of the last call, 0 = ok */
    char message[256];   /* API result message of the last call */
    int stage;           /* APICLIENT_STAGE* of the call that failed */
} APICLIENT;

/* Creates a client for an API base URL (for example
   http://127.0.0.1:17901) and an application Api-Token.
   The token may be empty, in which case the API itself
   will refuse the calls with 1401, exactly as it does for
   EgoLink without a token. */
APICLIENT *APICLIENT_CREATE(const char *apibaseurl, const char *apikey);
void APICLIENT_DESTROY(APICLIENT *v);

/* Logs in with email + password and then issues the userid
   token for that same account, in one flow. Returns TRUE
   only when both calls succeeded and v->userid is filled.
   On FALSE, v->code, v->message and v->stage describe the
   API answer that stopped the flow. The password is used
   for the request body only and is not retained. */
BOOL APICLIENT_LOGIN(APICLIENT *v, const char *email, const char *password);

/* Response parsers, separate from the transport so the
   protocol test can pin them to the API's real shapes.
   Each returns TRUE and fills the matching fields when the
   JSON-RPC envelope carries result.code == 0 and the data
   the API source promises; on an API error it returns
   FALSE with v->code and v->message set. */
BOOL APICLIENT_PARSELOGINRESPONSE(APICLIENT *v, const char *json);
BOOL APICLIENT_PARSEUSERIDRESPONSE(APICLIENT *v, const char *json);

/* Fetches a world's current map (step 3): the JSON-RPC
   mapget the API gained for this, on the same endpoint,
   with this client's Api-Token and - when it logged in -
   its session cookie. On TRUE, *mapjson is a malloc'd
   JSON text of data.map (the map document; the caller
   frees it) and v->mapversion names the published version
   it came from. On FALSE, v->code and v->message carry the
   API's answer - 1404 when the world has no published map,
   1403 when this client may not read it. Uses the session
   APICLIENT_LOGIN left in the client; a client that never
   logged in calls with the Api-Token alone, which the API
   accepts for the token maintainer's own worlds. */
BOOL APICLIENT_MAPGET(APICLIENT *v, long long worldid, char **mapjson);

/* The mapget response parser, separate from the transport
   for the protocol test, same contract as APICLIENT_MAPGET
   minus the call itself. */
BOOL APICLIENT_PARSEMAPRESPONSE(APICLIENT *v, const char *json, char **mapjson);
