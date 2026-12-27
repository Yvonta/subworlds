#pragma once

#include "config.h"
#include "commons.h"
#include "linkedlist.h"
#include "log.h"

#include <libwebsockets.h>
#include <stdbool.h>
#include <stddef.h>

#include "buspackage.h"
#include "packagering.h"
#include "streambuffer.h"


// Callback functions for events
typedef void (*lws_client_connect_cb)(void *user_data);
typedef void (*lws_client_close_cb)(void *user_data);

typedef struct {
    const char *host;
    int port;
    const char *path;
    int use_ssl; // 0 = no SSL, 1 = SSL/WSS, 2 = SSL, ignore a self-signed certificate
    const char *apikey; // Hello credentials (aura.conf: PERSONACLIENT_APIKEY)
    const char *userid; // Hello credentials (aura.conf: PERSONACLIENT_USERID)
    void *user_data;
    
    lws_client_connect_cb on_connect;
    lws_client_close_cb on_close;
    void (*onreceivefun)(struct lws *wsi, BUSPACKAGE *bp);
} WEBSOCKETCLIENTCONFIG;

typedef struct WEBSOCKETCLIENT WEBSOCKETCLIENT;

/* Step 1.2 diagnostics: what the lws callback did since the
   last WEBSOCKETCLIENT_TAKESTATS. Receive and writable carry
   both a count and the milliseconds spent inside them
   (CLOCK_MONOTONIC), and the connection lifecycle events are
   counted, so APP can tell whether a slow service call spent
   its time in our receive dispatch, in our send path, or in
   neither - inside libwebsockets' own waiting. */
typedef struct {
    int receivecalls;       /* CLIENT_RECEIVE invocations */
    long long receivebytes; /* bytes they carried, in total */
    double receivems;       /* time in the stream dispatch */
    int writablecalls;      /* CLIENT_WRITEABLE invocations */
    double writablems;      /* time in the send path */
    int established;        /* CLIENT_ESTABLISHED events */
    int closed;             /* CLIENT_CLOSED events */
    int connerrors;         /* CLIENT_CONNECTION_ERROR events */
} WEBSOCKETCLIENTSTATS;

// API functions
WEBSOCKETCLIENT *WEBSOCKETCLIENT_CREATE(const WEBSOCKETCLIENTCONFIG *config);
void WEBSOCKETCLIENT_DESTROY(WEBSOCKETCLIENT *client);

// Run the service loop (blocking, or call it per iteration with timeout_ms)
int WEBSOCKETCLIENT_SERVICE(WEBSOCKETCLIENT *client, int timeout_ms);

// Copy the diagnostics counters to out and zero them,
// so every take covers the window since the previous one.
void WEBSOCKETCLIENT_TAKESTATS(WEBSOCKETCLIENT *v, WEBSOCKETCLIENTSTATS *out);

// Send data over the websocket

//int WEBSOCKETCLIENT_SEND(WEBSOCKETCLIENT *client, const unsigned char *data, size_t len, enum lws_write_protocol protocol);
int WEBSOCKETCLIENT_SEND(WEBSOCKETCLIENT *v, BUSPACKAGE *bp);
int WEBSOCKETCLIENT_SENDCHAT(WEBSOCKETCLIENT *v, char *msg);
int WEBSOCKETCLIENT_SENDPCM(WEBSOCKETCLIENT *v, const int16_t *pcm, int samples);
int WEBSOCKETCLIENT_SENDEND(WEBSOCKETCLIENT *v);
int WEBSOCKETCLIENT_SENDMOVEMENT(WEBSOCKETCLIENT *v, float inputx, float inputz, float heading, int state, bool jump);
int WEBSOCKETCLIENT_SENDHELLO(WEBSOCKETCLIENT *v, char* apikey, char* userid);
int WEBSOCKETCLIENT_SENDBYE(WEBSOCKETCLIENT *v);

bool WEBSOCKETCLIENT_ISCONNECTED(WEBSOCKETCLIENT *client);



