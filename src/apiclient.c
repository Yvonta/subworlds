#include "apiclient.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <curl/curl.h>
#include <cjson/cJSON.h>

#define APICLIENT_MAXRESPONSE 65536
/* A map document may run to the API's own 2 MB geometry
   limit, scripts included; the envelope around it is small. */
#define APICLIENT_MAXMAPRESPONSE 4194304

typedef struct {
    char *data;
    size_t len;
    size_t cap;
    size_t max;
} APICLIENTRESPONSE;

static void APICLIENT_CLEAR(APICLIENT *v)
{
  if(v)
  {
    memset(v, 0, sizeof(APICLIENT));
  }
}

static void APICLIENT_SETERROR(APICLIENT *v, int code, const char *message)
{
  if(!v)
  {
    return;
  }
  v->code = code;
  snprintf(v->message, sizeof(v->message), "%s", message ? message : "");
}

static void APICLIENT_COPYSTRING(cJSON *json, const char *name, char *out, size_t outsize)
{
  cJSON *item = cJSON_GetObjectItemCaseSensitive(json, name);
  if(!out || outsize == 0)
  {
    return;
  }
  out[0] = '\0';
  if(item && cJSON_IsString(item) && item->valuestring)
  {
    snprintf(out, outsize, "%s", item->valuestring);
  }
}

/* Reads the envelope the built API actually returns:
   {"jsonrpc":"2.0","result":{"code":N,"message":"...",
   "data":{...}},"error":null,"id":...}. The result object
   is EgoLink's own envelope shape; a bare {code,message,
   data} object is accepted too, for the test fixtures that
   quote the result on its own. On an API error, code and
   message land in v and NULL is returned. */
static cJSON *APICLIENT_RESULTDATA(APICLIENT *v, cJSON *root)
{
  cJSON *result = cJSON_GetObjectItemCaseSensitive(root, "result");
  if(!result || !cJSON_IsObject(result))
  {
    result = root;
  }

  cJSON *codeitem = cJSON_GetObjectItemCaseSensitive(result, "code");
  cJSON *messageitem = cJSON_GetObjectItemCaseSensitive(result, "message");
  if(!codeitem || !cJSON_IsNumber(codeitem))
  {
    cJSON *error = cJSON_GetObjectItemCaseSensitive(root, "error");
    if(error && cJSON_IsObject(error))
    {
      cJSON *errorcode = cJSON_GetObjectItemCaseSensitive(error, "code");
      cJSON *errormessage = cJSON_GetObjectItemCaseSensitive(error, "message");
      APICLIENT_SETERROR(v,
                         errorcode && cJSON_IsNumber(errorcode) ? (int)errorcode->valuedouble : -1,
                         errormessage && cJSON_IsString(errormessage) ? errormessage->valuestring : "API answer could not be read");
    }
    else
    {
      APICLIENT_SETERROR(v, -1, "API answer could not be read");
    }
    return NULL;
  }

  APICLIENT_SETERROR(v, (int)codeitem->valuedouble,
                     messageitem && cJSON_IsString(messageitem) ? messageitem->valuestring : "");
  if(v->code != 0)
  {
    return NULL;
  }

  cJSON *data = cJSON_GetObjectItemCaseSensitive(result, "data");
  if(!data || !cJSON_IsObject(data))
  {
    APICLIENT_SETERROR(v, -1, "API answer has no data");
    return NULL;
  }
  return data;
}

BOOL APICLIENT_PARSELOGINRESPONSE(APICLIENT *v, const char *json)
{
  if(!v || !json)
  {
    return FALSE;
  }
  v->stage = APICLIENT_STAGELOGIN;

  cJSON *root = cJSON_Parse(json);
  if(!root)
  {
    APICLIENT_SETERROR(v, -1, "API answer could not be read");
    return FALSE;
  }

  BOOL ok = FALSE;
  cJSON *data = APICLIENT_RESULTDATA(v, root);
  if(data)
  {
    cJSON *userid = cJSON_GetObjectItemCaseSensitive(data, "userid");
    char sessionid[sizeof(v->sessionid)];
    APICLIENT_COPYSTRING(data, "sessionid", sessionid, sizeof(sessionid));
    if(userid && cJSON_IsNumber(userid) && userid->valuedouble > 0 && sessionid[0])
    {
      v->accountid = (long long)userid->valuedouble;
      snprintf(v->sessionid, sizeof(v->sessionid), "%s", sessionid);
      APICLIENT_COPYSTRING(data, "email", v->email, sizeof(v->email));
      APICLIENT_COPYSTRING(data, "name", v->name, sizeof(v->name));
      APICLIENT_COPYSTRING(data, "role", v->role, sizeof(v->role));
      ok = TRUE;
    }
    else
    {
      APICLIENT_SETERROR(v, -1, "API login answer has no session");
    }
  }

  cJSON_Delete(root);
  return ok;
}

BOOL APICLIENT_PARSEUSERIDRESPONSE(APICLIENT *v, const char *json)
{
  if(!v || !json)
  {
    return FALSE;
  }
  v->stage = APICLIENT_STAGEUSERIDISSUE;

  cJSON *root = cJSON_Parse(json);
  if(!root)
  {
    APICLIENT_SETERROR(v, -1, "API answer could not be read");
    return FALSE;
  }

  BOOL ok = FALSE;
  cJSON *data = APICLIENT_RESULTDATA(v, root);
  if(data)
  {
    char userid[sizeof(v->userid)];
    APICLIENT_COPYSTRING(data, "userid", userid, sizeof(userid));
    cJSON *targetid = cJSON_GetObjectItemCaseSensitive(data, "targetid");
    BOOL targetok = !targetid || !cJSON_IsNumber(targetid) ||
                    (long long)targetid->valuedouble == v->accountid;
    if(userid[0] && targetok)
    {
      snprintf(v->userid, sizeof(v->userid), "%s", userid);
      ok = TRUE;
    }
    else
    {
      APICLIENT_SETERROR(v, -1, "API userid answer has no userid");
    }
  }

  cJSON_Delete(root);
  return ok;
}

static size_t APICLIENT_WRITECALLBACK(void *contents, size_t size, size_t nmemb, void *user)
{
  APICLIENTRESPONSE *response = (APICLIENTRESPONSE *)user;
  size_t bytes = size * nmemb;
  size_t max = response->max ? response->max : APICLIENT_MAXRESPONSE;
  if(response->len + bytes > max)
  {
    return 0;
  }
  if(response->len + bytes + 1 > response->cap)
  {
    size_t newcap = (response->len + bytes + 1) * 2;
    char *newdata = (char *)realloc(response->data, newcap);
    if(!newdata)
    {
      return 0;
    }
    response->data = newdata;
    response->cap = newcap;
  }
  memcpy(response->data + response->len, contents, bytes);
  response->len += bytes;
  response->data[response->len] = '\0';
  return bytes;
}

/* One JSON-RPC POST with a caller-chosen response cap.
   The request and response both carry credentials at
   different steps, so neither is ever logged; the request
   buffer is wiped before it is freed. */
static char *APICLIENT_POSTSIZED(APICLIENT *v, const char *method, cJSON *params, size_t maxresponse)
{
  cJSON *request = cJSON_CreateObject();
  if(!request)
  {
    return NULL;
  }
  cJSON_AddStringToObject(request, "jsonrpc", "2.0");
  cJSON_AddStringToObject(request, "method", method);
  cJSON_AddItemToObject(request, "params", params);
  cJSON_AddNumberToObject(request, "id", 1);
  char *body = cJSON_PrintUnformatted(request);
  cJSON_Delete(request);
  if(!body)
  {
    return NULL;
  }

  APICLIENTRESPONSE response;
  memset(&response, 0, sizeof(response));
  response.max = maxresponse;
  char *answer = NULL;

  CURL *curl = curl_easy_init();
  if(curl)
  {
    struct curl_slist *headers = NULL;
    char apikeyheader[560];
    char cookieheader[192];
    snprintf(apikeyheader, sizeof(apikeyheader), "Api-Token: %s", v->apikey);
    headers = curl_slist_append(headers, "Content-Type: application/json");
    headers = curl_slist_append(headers, apikeyheader);
    if(v->sessionid[0])
    {
      snprintf(cookieheader, sizeof(cookieheader), "sessionid=%s", v->sessionid);
      curl_easy_setopt(curl, CURLOPT_COOKIE, cookieheader);
    }

    curl_easy_setopt(curl, CURLOPT_URL, v->endpoint);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)strlen(body));
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, APICLIENT_WRITECALLBACK);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 3L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

    CURLcode rc = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    if(rc == CURLE_OK && status == 200 && response.data)
    {
      answer = response.data;
      response.data = NULL;
    }
    else if(rc != CURLE_OK)
    {
      APICLIENT_SETERROR(v, -1, "Cannot reach the API");
    }
    else
    {
      APICLIENT_SETERROR(v, -1, "The API gave no usable answer");
    }

    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
  }
  else
  {
    APICLIENT_SETERROR(v, -1, "Cannot reach the API");
  }

  memset(body, 0, strlen(body));
  free(body);
  if(response.data)
  {
    memset(response.data, 0, response.len);
    free(response.data);
  }
  return answer;
}

static char *APICLIENT_POST(APICLIENT *v, const char *method, cJSON *params)
{
  return APICLIENT_POSTSIZED(v, method, params, APICLIENT_MAXRESPONSE);
}

APICLIENT *APICLIENT_CREATE(const char *apibaseurl, const char *apikey)
{
  APICLIENT *v = (APICLIENT *)calloc(1, sizeof(APICLIENT));
  if(!v)
  {
    return NULL;
  }

  curl_global_init(CURL_GLOBAL_DEFAULT);

  const char *base = apibaseurl && apibaseurl[0] ? apibaseurl : "http://127.0.0.1:17901";
  size_t baselen = strlen(base);
  while(baselen > 0 && base[baselen - 1] == '/')
  {
    baselen--;
  }
  if(baselen >= sizeof(v->endpoint))
  {
    baselen = sizeof(v->endpoint) - 1;
  }
  if(baselen > 10 && strcmp(base + baselen - 10, "/appapi/v2") == 0)
  {
    snprintf(v->endpoint, sizeof(v->endpoint), "%.*s", (int)baselen, base);
  }
  else
  {
    snprintf(v->endpoint, sizeof(v->endpoint), "%.*s/appapi/v2", (int)baselen, base);
  }
  snprintf(v->apikey, sizeof(v->apikey), "%s", apikey ? apikey : "");
  return v;
}

void APICLIENT_DESTROY(APICLIENT *v)
{
  if(!v)
  {
    return;
  }
  APICLIENT_CLEAR(v);
  free(v);
}

BOOL APICLIENT_LOGIN(APICLIENT *v, const char *email, const char *password)
{
  if(!v || !email || !password)
  {
    return FALSE;
  }

  v->sessionid[0] = '\0';
  v->userid[0] = '\0';
  v->accountid = 0;

  v->stage = APICLIENT_STAGELOGIN;
  cJSON *loginparams = cJSON_CreateObject();
  if(!loginparams)
  {
    APICLIENT_SETERROR(v, -1, "Cannot reach the API");
    return FALSE;
  }
  cJSON_AddStringToObject(loginparams, "email", email);
  cJSON_AddStringToObject(loginparams, "password", password);
  char *loginanswer = APICLIENT_POST(v, "login", loginparams);
  if(!loginanswer)
  {
    if(v->code == 0)
    {
      APICLIENT_SETERROR(v, -1, "Cannot reach the API");
    }
    return FALSE;
  }
  BOOL loginok = APICLIENT_PARSELOGINRESPONSE(v, loginanswer);
  memset(loginanswer, 0, strlen(loginanswer));
  free(loginanswer);
  if(!loginok)
  {
    return FALSE;
  }

  v->stage = APICLIENT_STAGEUSERIDISSUE;
  cJSON *issueparams = cJSON_CreateObject();
  if(!issueparams)
  {
    APICLIENT_SETERROR(v, -1, "Cannot reach the API");
    return FALSE;
  }
  cJSON_AddNumberToObject(issueparams, "targetid", (double)v->accountid);
  char *issueanswer = APICLIENT_POST(v, "useridissue", issueparams);
  if(!issueanswer)
  {
    if(v->code == 0)
    {
      APICLIENT_SETERROR(v, -1, "Cannot reach the API");
    }
    v->stage = APICLIENT_STAGEUSERIDISSUE;
    return FALSE;
  }
  BOOL issueok = APICLIENT_PARSEUSERIDRESPONSE(v, issueanswer);
  memset(issueanswer, 0, strlen(issueanswer));
  free(issueanswer);
  return issueok;
}

BOOL APICLIENT_PARSEMAPRESPONSE(APICLIENT *v, const char *json, char **mapjson)
{
  if(!v || !json || !mapjson)
  {
    return FALSE;
  }
  *mapjson = NULL;
  v->stage = APICLIENT_STAGEMAPGET;

  cJSON *root = cJSON_Parse(json);
  if(!root)
  {
    APICLIENT_SETERROR(v, -1, "API answer could not be read");
    return FALSE;
  }

  BOOL ok = FALSE;
  cJSON *data = APICLIENT_RESULTDATA(v, root);
  if(data)
  {
    cJSON *map = cJSON_GetObjectItemCaseSensitive(data, "map");
    cJSON *version = cJSON_GetObjectItemCaseSensitive(data, "version");
    if(map && cJSON_IsObject(map))
    {
      *mapjson = cJSON_PrintUnformatted(map);
      if(*mapjson)
      {
        v->mapversion = version && cJSON_IsNumber(version) ? (long long)version->valuedouble : 0;
        ok = TRUE;
      }
      else
      {
        APICLIENT_SETERROR(v, -1, "API map answer could not be read");
      }
    }
    else
    {
      APICLIENT_SETERROR(v, -1, "API map answer has no map");
    }
  }

  cJSON_Delete(root);
  return ok;
}

BOOL APICLIENT_MAPGET(APICLIENT *v, long long worldid, char **mapjson)
{
  if(!v || !mapjson)
  {
    return FALSE;
  }
  *mapjson = NULL;
  v->stage = APICLIENT_STAGEMAPGET;

  cJSON *params = cJSON_CreateObject();
  if(!params)
  {
    APICLIENT_SETERROR(v, -1, "Cannot reach the API");
    return FALSE;
  }
  cJSON_AddNumberToObject(params, "worldid", (double)worldid);
  char *answer = APICLIENT_POSTSIZED(v, "mapget", params, APICLIENT_MAXMAPRESPONSE);
  if(!answer)
  {
    if(v->code == 0)
    {
      APICLIENT_SETERROR(v, -1, "Cannot reach the API");
    }
    v->stage = APICLIENT_STAGEMAPGET;
    return FALSE;
  }
  BOOL ok = APICLIENT_PARSEMAPRESPONSE(v, answer, mapjson);
  free(answer);
  return ok;
}

BOOL APICLIENT_PARSEWORLDLISTRESPONSE(APICLIENT *v, const char *json,
                                      APICLIENTWORLD *worlds, int maxworlds, int *count)
{
  if(count)
  {
    *count = 0;
  }
  if(!v || !json || !worlds || maxworlds <= 0 || !count)
  {
    return FALSE;
  }
  v->stage = APICLIENT_STAGEWORLDLIST;

  cJSON *root = cJSON_Parse(json);
  if(!root)
  {
    APICLIENT_SETERROR(v, -1, "API answer could not be read");
    return FALSE;
  }

  BOOL ok = FALSE;
  cJSON *data = APICLIENT_RESULTDATA(v, root);
  if(data)
  {
    cJSON *list = cJSON_GetObjectItemCaseSensitive(data, "worlds");
    if(list && cJSON_IsArray(list))
    {
      int found = 0;
      cJSON *entry = NULL;
      cJSON_ArrayForEach(entry, list)
      {
        if(found >= maxworlds)
        {
          break;
        }
        cJSON *id = cJSON_GetObjectItemCaseSensitive(entry, "id");
        if(!id || !cJSON_IsNumber(id))
        {
          continue;
        }
        worlds[found].worldid = (long long)id->valuedouble;
        APICLIENT_COPYSTRING(entry, "name", worlds[found].name, sizeof(worlds[found].name));
        cJSON *ispublic = cJSON_GetObjectItemCaseSensitive(entry, "public");
        worlds[found].ispublic = ispublic && cJSON_IsNumber(ispublic) && ispublic->valuedouble != 0
                                 ? TRUE : FALSE;
        found++;
      }
      *count = found;
      ok = TRUE;
    }
    else
    {
      APICLIENT_SETERROR(v, -1, "API worldlist answer has no worlds");
    }
  }

  cJSON_Delete(root);
  return ok;
}

BOOL APICLIENT_WORLDLIST(APICLIENT *v, APICLIENTWORLD *worlds, int maxworlds, int *count)
{
  if(count)
  {
    *count = 0;
  }
  if(!v || !worlds || maxworlds <= 0 || !count)
  {
    return FALSE;
  }
  v->stage = APICLIENT_STAGEWORLDLIST;

  cJSON *params = cJSON_CreateObject();
  if(!params)
  {
    APICLIENT_SETERROR(v, -1, "Cannot reach the API");
    return FALSE;
  }
  char *answer = APICLIENT_POST(v, "worldlist", params);
  if(!answer)
  {
    if(v->code == 0)
    {
      APICLIENT_SETERROR(v, -1, "Cannot reach the API");
    }
    v->stage = APICLIENT_STAGEWORLDLIST;
    return FALSE;
  }
  BOOL ok = APICLIENT_PARSEWORLDLISTRESPONSE(v, answer, worlds, maxworlds, count);
  free(answer);
  return ok;
}

int APICLIENT_WORLDFINDINDEX(const APICLIENTWORLD *worlds, int count, long long worldid)
{
  if(!worlds)
  {
    return -1;
  }
  for(int i = 0; i < count; i++)
  {
    if(worlds[i].worldid == worldid)
    {
      return i;
    }
  }
  return -1;
}

BOOL APICLIENT_PARSEWORLDSETRESPONSE(APICLIENT *v, const char *json, long long *worldid)
{
  if(worldid)
  {
    *worldid = 0;
  }
  if(!v || !json || !worldid)
  {
    return FALSE;
  }
  v->stage = APICLIENT_STAGEWORLDSET;

  cJSON *root = cJSON_Parse(json);
  if(!root)
  {
    APICLIENT_SETERROR(v, -1, "API answer could not be read");
    return FALSE;
  }

  BOOL ok = FALSE;
  cJSON *data = APICLIENT_RESULTDATA(v, root);
  if(data)
  {
    cJSON *item = cJSON_GetObjectItemCaseSensitive(data, "worldid");
    if(item && cJSON_IsNumber(item) && item->valuedouble > 0)
    {
      *worldid = (long long)item->valuedouble;
      ok = TRUE;
    }
    else
    {
      APICLIENT_SETERROR(v, -1, "API worldset answer has no worldid");
    }
  }

  cJSON_Delete(root);
  return ok;
}

BOOL APICLIENT_WORLDSET(APICLIENT *v, long long worldid)
{
  if(!v)
  {
    return FALSE;
  }
  v->stage = APICLIENT_STAGEWORLDSET;

  cJSON *params = cJSON_CreateObject();
  if(!params)
  {
    APICLIENT_SETERROR(v, -1, "Cannot reach the API");
    return FALSE;
  }
  cJSON_AddNumberToObject(params, "worldid", (double)worldid);
  char *answer = APICLIENT_POST(v, "worldset", params);
  if(!answer)
  {
    if(v->code == 0)
    {
      APICLIENT_SETERROR(v, -1, "Cannot reach the API");
    }
    v->stage = APICLIENT_STAGEWORLDSET;
    return FALSE;
  }
  long long confirmed = 0;
  BOOL ok = APICLIENT_PARSEWORLDSETRESPONSE(v, answer, &confirmed);
  free(answer);
  return ok;
}
