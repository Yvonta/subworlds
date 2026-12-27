#define _POSIX_C_SOURCE 199309L /* clock_gettime, for the step 1.2 timing */

#include "websocketclient.h"
#include "raylib.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>

#define WS_RINGBUFFER 1024

struct WEBSOCKETCLIENT {
    WEBSOCKETCLIENTCONFIG config;
    struct lws_context *context;
    struct lws *wsi;
    int is_connected;
    int force_exit;
    
    // Internal send buffer, to guarantee the LWS_PRE padding
    unsigned char send_buf[LWS_PRE + 4096];
    size_t pending_send_len;
    
    STREAMBUFFER stream;

    /* Step 1.2 diagnostics, accumulated by the callback and
       read + zeroed via WEBSOCKETCLIENT_TAKESTATS. */
    WEBSOCKETCLIENTSTATS stats;

    PACKAGERING *rb;
    BUSPACKAGE storage[WS_RINGBUFFER];
};

/* Monotonic milliseconds for the step 1.2 diagnostics: the
   wall clock can jump, a measured duration may not. */
static double WEBSOCKETCLIENT_NOWMS(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

/* The streambuffer hands over one whole, validated package;
   the app's receive callback keeps the shape it always had. */
static void WEBSOCKETCLIENT_DISPATCH(void *user, BUSPACKAGE *bp)
{
    struct lws *wsi = (struct lws *)user;
    WEBSOCKETCLIENT *v = (WEBSOCKETCLIENT *)lws_context_user(lws_get_context(wsi));
    if(v && v->config.onreceivefun)
    {
        v->config.onreceivefun(wsi, bp);
    }
}

// Internal libwebsockets callback
static int WEBSOCKETCLIENT_CALLBACK(struct lws *wsi, enum lws_callback_reasons reason,
                              void *user, void *in, size_t len)
{
    WEBSOCKETCLIENT *v = (WEBSOCKETCLIENT *)lws_context_user(lws_get_context(wsi));
    (void)user;

    // The client instance comes in through the context user data:
    // this setup stores the client pointer there (set below), rather
    // than in the per-protocol wsi user data.
    
    switch (reason) {
        case LWS_CALLBACK_CLIENT_ESTABLISHED:
            if(v)
            {
                v->stats.established++;
                E("[LWS Client] Connection established");
                // Mark connected first: SENDHELLO refuses to queue
                // on a connection that is not live yet, which is
                // why the hello was never sent before this fix.
                v->is_connected = 1;
                if (v->config.apikey && v->config.apikey[0] && v->config.userid && v->config.userid[0])
                {
                    WEBSOCKETCLIENT_SENDHELLO(v, (char *)v->config.apikey, (char *)v->config.userid);
                }
                else
                {
                    // Empty credentials = do not connect (Aura
                    // design 6.2). Never send a hello with empty
                    // strings; Axon would refuse it anyway.
                    E("[LWS Client] No apikey/userid configured (aura.conf), hello not sent");
                }
                if (v->config.on_connect)
                {
                    v->config.on_connect(v->config.user_data);
                }
            }
            break;

        case LWS_CALLBACK_CLIENT_RECEIVE:
            if (v && v->config.onreceivefun)
            {
                // Step 1.2: count the call and its bytes, and
                // time the dispatch, so a slow service call can
                // be blamed on this path or cleared of it.
                double receivestart = WEBSOCKETCLIENT_NOWMS();
                v->stats.receivecalls++;
                v->stats.receivebytes += (long long)len;
                // The streambuffer reassembles whole packages
                // from whatever chunks libwebsockets delivers:
                // a package split over callbacks and several
                // packages in one callback both come out whole,
                // and a bad frame costs a resync, never the
                // connection (step 1.1; step 1 demanded exactly
                // one package per callback and closed the
                // connection when the chunking differed).
                STREAMBUFFER_APPEND(&v->stream, (const unsigned char *)in, len,
                                    WEBSOCKETCLIENT_DISPATCH, wsi);
                v->stats.receivems += WEBSOCKETCLIENT_NOWMS() - receivestart;
            }
            break;

        case LWS_CALLBACK_CLIENT_WRITEABLE:
            if(v)
            {
              v->stats.writablecalls++;
            }
            if(!v || !v->rb) 
            {
              break;
            }
            {
              // Step 1.2: time the send path (ring read +
              // lws_write) the same way as the receive path.
              // The send-failure return happens after the
              // timing is booked, so behaviour is unchanged.
              double writablestart = WEBSOCKETCLIENT_NOWMS();
              int sendfailed = 0;
              size_t available = PACKAGERING_AVAILABLEREAD(v->rb);
              if(available > 0)
              {
                 BUSPACKAGE bp; 
                 PACKAGERING_READ(v->rb, &bp);
                 if(WEBSOCKETCLIENT_SEND(v, &bp) < 0) 
                 {
                    sendfailed = 1;
                 }
                 else if(available > 1)
                 {
                   lws_callback_on_writable(wsi);
                 }  
              }
              v->stats.writablems += WEBSOCKETCLIENT_NOWMS() - writablestart;
              if(sendfailed)
              {
                return -1; // Close the connection on a write error
              }
            }
            break;

        case LWS_CALLBACK_CLIENT_CONNECTION_ERROR:
            E("[LWS Client] Connection error: %s", (in ? (char *)in : "(no reason)"));
            if(v)
            {
              v->stats.connerrors++;
              v->is_connected = 0;
            }
            break;

        case LWS_CALLBACK_CLIENT_CLOSED:
            if(v) 
            {
                v->stats.closed++;
                v->is_connected = 0;
                E("[LWS Client] Connection closed");
                if(v->config.on_close) 
                {
                  v->config.on_close(v->config.user_data);
                }
            }
            break;
       case LWS_CALLBACK_EVENT_WAIT_CANCELLED:
          if(v && v->wsi && v->is_connected) 
          {
              if(PACKAGERING_AVAILABLEREAD(v->rb) > 0) 
              {
                  lws_callback_on_writable(v->wsi);
              }
          }
          break;     
        default:
            break;
    }

    return 0;
}

static struct lws_protocols protocols[] = {
    {
        "persona-protocol",
        WEBSOCKETCLIENT_CALLBACK,
        0,
        sizeof(BUSPACKAGE),
        0, NULL, 0
    },
    { NULL, NULL, 0, 0, 0, NULL, 0 } // Terminator
};


void WEBSOCKETCLIENT_LOGEMIT(int level, const char *line)
{
  if(!line)
  {
    return;
  }
  int len = strcspn(line, "\r\n");
  E("personaclient (%i): %.*s", level, len, line);
}

WEBSOCKETCLIENT *WEBSOCKETCLIENT_CREATE(const WEBSOCKETCLIENTCONFIG *config)
{
    if(!config)
    {
      return NULL;
    }
    
    WEBSOCKETCLIENT *client = (WEBSOCKETCLIENT *)calloc(1, sizeof(WEBSOCKETCLIENT));
    if(!client)
    {
      return NULL;
    }
    memset(client, 0, sizeof(WEBSOCKETCLIENT));
    memcpy(&client->config, config, sizeof(WEBSOCKETCLIENTCONFIG));
    
       

    
    STREAMBUFFER_INIT(&client->stream);

    client->rb = PACKAGERING_CREATE(client->storage, WS_RINGBUFFER);
    

    struct lws_context_creation_info info;
    memset(&info, 0, sizeof(info));

    info.port = CONTEXT_PORT_NO_LISTEN; // We do not listen; we are the client
    info.protocols = protocols;
    info.gid = -1;
    info.uid = -1;
    info.user = client; // Attach the client struct to the context user data
    info.options |= LWS_SERVER_OPTION_DO_SSL_GLOBAL_INIT;
    
#if defined(PLATFORM_ANDROID)    
int ca_size = 0;
unsigned char *ca_raw = LoadFileData("cacert.pem", &ca_size);
if (!ca_raw) 
{
  free(client);
  E("ERROR: cacert.pem missing in assets!");
  return NULL;
}

// mbedTLS wants a PEM string with a terminating NUL
unsigned char *ca_pem = malloc(ca_size + 1);
memcpy(ca_pem, ca_raw, ca_size);
ca_pem[ca_size] = '\0';
UnloadFileData(ca_raw);

info.client_ssl_ca_mem     = ca_pem;
info.client_ssl_ca_mem_len = ca_size + 1;   // including the NUL
#endif    
    

    // In WEBSOCKETCLIENT_CREATE, just before lws_create_context(&info):
    lws_set_log_level(LLL_ERR | LLL_WARN /*| LLL_NOTICE | LLL_INFO | LLL_CLIENT*/, WEBSOCKETCLIENT_LOGEMIT); 

    client->context = lws_create_context(&info);
    if(!client->context) 
    {
        E("[LWS Client] Could not create the LWS context\n");
        free(client);
        return NULL;
    }

    struct lws_client_connect_info ccinfo;
    memset(&ccinfo, 0, sizeof(ccinfo));

    ccinfo.context = client->context;
    ccinfo.address = client->config.host;
    ccinfo.port = client->config.port;
    ccinfo.path = client->config.path;
    ccinfo.host = ccinfo.address;
    ccinfo.origin = ccinfo.address;
    ccinfo.protocol = protocols[0].name;
    
    if(client->config.use_ssl == 1) 
    {
        ccinfo.ssl_connection = LCCSCF_USE_SSL;
    } 
    else if(client->config.use_ssl == 2) 
    {
        // Handy for local development with self-signed certificates
        ccinfo.ssl_connection = LCCSCF_USE_SSL | LCCSCF_ALLOW_SELFSIGNED | LCCSCF_SKIP_SERVER_CERT_HOSTNAME_CHECK;
    } 
    else 
    {
        ccinfo.ssl_connection = 0;
    }

    // Step 1.2: name the target in the (timestamped) log, so
    // a freeze's terminal lines show where the client was
    // headed. Host and port only - never the credentials.
    E("[LWS Client] Connecting to %s:%d",
      client->config.host ? client->config.host : "(no host)",
      client->config.port);

    client->wsi = lws_client_connect_via_info(&ccinfo);
    if(!client->wsi)
    {
        E("[LWS Client] Initial connection setup failed\n");
        // The context stays alive; the connection can be retried later
    }

    return client;
}

void WEBSOCKETCLIENT_DESTROY(WEBSOCKETCLIENT *v)
{
    if(!v)
    {
      return;
    }

    // Normal shutdown: say bye (type 6, empty payload)
    // before the socket goes away. SENDBYE writes it
    // directly with lws_write, so the bytes are handed
    // over the moment it returns - no servicing is
    // needed to flush it, and teardown must NOT service
    // the socket: on Dirk's libwebsockets build a service
    // call with a short timeout can wait for an event
    // instead of returning when the timeout lapses (the
    // step 1.1 lesson - one lws_service(..., 0) call once
    // blocked 24,985 ms), and once the peer has closed
    // there may be no event left to wake it. A flush loop
    // of ten such calls here froze the client on leaving
    // a world (2026-12-27: the map teardown and the
    // "[LWS Client] Connection closed" line printed, then
    // the window hung in this loop). lws_context_destroy
    // closes the connection on its own.
    if(v->is_connected && v->wsi)
    {
      WEBSOCKETCLIENT_SENDBYE(v);
      v->is_connected = 0;
    }

    if(v->context)
    {
      lws_context_destroy(v->context);
    }
    
    PACKAGERING_DESTROY(v->rb);
    v->rb = NULL;
    
    free(v);
}

int WEBSOCKETCLIENT_SERVICE(WEBSOCKETCLIENT *v, int timeout_ms)
{
    if(!v || !v->context)
    {
      return -1;
    }
    return lws_service(v->context, timeout_ms);
}

void WEBSOCKETCLIENT_TAKESTATS(WEBSOCKETCLIENT *v, WEBSOCKETCLIENTSTATS *out)
{
    if(!v || !out)
    {
      return;
    }
    *out = v->stats;
    memset(&v->stats, 0, sizeof(v->stats));
}

bool WEBSOCKETCLIENT_ISCONNECTED(WEBSOCKETCLIENT *v)
{
    return v ? v->is_connected : false;
}

int WEBSOCKETCLIENT_SEND(WEBSOCKETCLIENT *v, BUSPACKAGE *bp)
{
    if (!v || !bp || !v->wsi || !v->is_connected) return -1;

    // 1. Make a buffer with room for the LWS_PRE headers + our BUSPACKAGE
    unsigned char send_buf[LWS_PRE + sizeof(BUSPACKAGE)];
    memset(send_buf, 0, sizeof(send_buf));

    // 2. Copy the package directly after the LWS_PRE room in the buffer
    memcpy(&send_buf[LWS_PRE], bp, sizeof(BUSPACKAGE));

    // 3. Send it away as a binary WebSocket package
    int n = lws_write(v->wsi, &send_buf[LWS_PRE], sizeof(BUSPACKAGE), LWS_WRITE_BINARY);

    if (n < 0) {
        E("Error sending a package over the WebSocket!");
        return -1;
    }

    return n; // Returns the number of bytes sent
}

int WEBSOCKETCLIENT_SENDCHAT(WEBSOCKETCLIENT *v, char *msg)
{
    if (!v || !msg || !v->is_connected || !v->rb) return -1;

    size_t available = PACKAGERING_AVAILABLEWRITE(v->rb); 
    if(available <= 0)
    {
      return -1;
    }

    BUSPACKAGE *bp = BUSPACKAGE_CREATE();
    
    if(!bp)
    {
    	return -1;
    }
    
    memset(bp, 0, sizeof(BUSPACKAGE));
    bp->fixed = BUSPACKAGE_FIXED;
    bp->type = BUSPACKAGEMT_CHAT;
    bp->payloadlen = strlen(msg);

    if(bp->payloadlen > sizeof(bp->payload))
    {
      BUSPACKAGE_DESTROY(bp);
      return -1;
    }  
    memcpy(bp->payload, msg, bp->payloadlen);

    //int ret = WEBSOCKETCLIENT_SEND(v, bp);
    PACKAGERING_WRITE(v->rb, bp); 
    
    BUSPACKAGE_DESTROY(bp);
    
    lws_callback_on_writable(v->wsi);
    lws_cancel_service(v->context);
    
    return sizeof(BUSPACKAGE);
}

int WEBSOCKETCLIENT_SENDPCM(WEBSOCKETCLIENT *v, const int16_t *pcm, int samples)
{
    if (!v || !pcm || !v->wsi || !v->is_connected || !v->rb) return -1;

    size_t available = PACKAGERING_AVAILABLEWRITE(v->rb);
    if(available <= 0)
    {
      return -1;
    }

    BUSPACKAGE *bp = BUSPACKAGE_CREATE();

    if(!bp)
    {
      return -1;
    }

    /* Client -> server PCM is raw samples, no speaker
       header; BUSPACKAGE_BUILDPCM owns that shape. */
    if(!BUSPACKAGE_BUILDPCM(bp, pcm, samples))
    {
      BUSPACKAGE_DESTROY(bp);
      return -1;
    }

    PACKAGERING_WRITE(v->rb, bp);

    BUSPACKAGE_DESTROY(bp);

    lws_callback_on_writable(v->wsi);
    lws_cancel_service(v->context);

    return sizeof(BUSPACKAGE);
}

int WEBSOCKETCLIENT_SENDEND(WEBSOCKETCLIENT *v)
{
    if(!v || !v->is_connected || !v->rb)
    {
      return -1;
    }
    
    size_t available = PACKAGERING_AVAILABLEWRITE(v->rb); 
    if(available <= 0)
    {
      return -1;
    }

    BUSPACKAGE *bp = BUSPACKAGE_CREATE();
    if(!bp)
    {
    	return -1;
    }
    
    memset(bp, 0, sizeof(BUSPACKAGE));
    bp->fixed = BUSPACKAGE_FIXED;
    bp->type = BUSPACKAGEMT_ENDSTREAM;
    bp->payloadlen = 0;

    PACKAGERING_WRITE(v->rb, bp); 
    
    BUSPACKAGE_DESTROY(bp);
    
    lws_callback_on_writable(v->wsi);
    lws_cancel_service(v->context);
    
    return sizeof(BUSPACKAGE);
}

int WEBSOCKETCLIENT_SENDMOVEMENT(WEBSOCKETCLIENT *v, float inputx, float inputz, float heading, int state, bool jump)
{
    if (!v || !v->wsi || !v->is_connected || !v->rb) return -1;

    size_t available = PACKAGERING_AVAILABLEWRITE(v->rb);
    if(available <= 0)
    {
      return -1;
    }

    BUSPACKAGE *bp = BUSPACKAGE_CREATE();

    if(!bp)
    {
      return -1;
    }

    memset(bp, 0, sizeof(BUSPACKAGE));
    bp->fixed = BUSPACKAGE_FIXED;
    bp->type = (uint16_t)BUSPACKAGEMT_MOVEMENT;
    bp->payloadlen = sizeof(BUSPACKAGEMOVEINPUT);

    if(bp->payloadlen > sizeof(bp->payload))
    {
      E("Error: Payload to big!");
      BUSPACKAGE_DESTROY(bp);
      return -1;
      //bp->payloadlen = sizeof(bp->payload);
    }

    // Movement intent only: Axon owns the position and
    // integrates this steering input on its 10 Hz tick.
    // The jump flag rides in reserved[0] (buspackage.h):
    // set only in the first intent after the jump key
    // went down; Axon latches it until its tick consumes
    // it. An older Axon ignores the byte entirely.
    BUSPACKAGEMOVEINPUT movement;
    memset(&movement, 0, sizeof(BUSPACKAGEMOVEINPUT));
    movement.inputx = inputx;
    movement.inputz = inputz;
    movement.heading = heading;
    movement.state = (uint8_t)state;
    if (jump)
    {
        movement.reserved[0] |= BUSPACKAGEINPUTFLAG_JUMP;
    }

    memcpy(bp->payload, &movement, bp->payloadlen);

    PACKAGERING_WRITE(v->rb, bp); 
    
    BUSPACKAGE_DESTROY(bp);
    
    lws_callback_on_writable(v->wsi);
    lws_cancel_service(v->context);
    
    return sizeof(BUSPACKAGE);
}

int WEBSOCKETCLIENT_SENDHELLO(WEBSOCKETCLIENT *v, char* apikey, char* userid)
{
    if (!v || !apikey || !userid || !v->wsi || !v->is_connected || !v->rb) return -1;

    size_t available = PACKAGERING_AVAILABLEWRITE(v->rb);
    if(available <= 0)
    {
      return -1;
    }

    BUSPACKAGE *bp = BUSPACKAGE_CREATE();

    if(!bp)
    {
      return -1;
    }

    memset(bp, 0, sizeof(BUSPACKAGE));
    bp->fixed = BUSPACKAGE_FIXED;
    bp->type = (uint16_t)BUSPACKAGEMT_HELLO;
    bp->payloadlen = sizeof(BUSPACKAGEHELLO);

    if(bp->payloadlen > sizeof(bp->payload))
    {
      E("Error: Payload to big!");
      BUSPACKAGE_DESTROY(bp);
      return -1;
      //bp->payloadlen = sizeof(bp->payload);
    }

    // Copy at most 127 bytes per field so the fixed fields
    // stay NUL-padded, as Axon reads them as C strings.
    BUSPACKAGEHELLO hello;
    memset(&hello, 0, sizeof(BUSPACKAGEHELLO));
    memcpy(hello.apikey, apikey, strlen(apikey) > 127 ? 127 : strlen(apikey));
    memcpy(hello.userid, userid, strlen(userid) > 127 ? 127 : strlen(userid));

    memcpy(bp->payload, &hello, bp->payloadlen);

    PACKAGERING_WRITE(v->rb, bp); 
    
    BUSPACKAGE_DESTROY(bp);
    
    lws_callback_on_writable(v->wsi);
    lws_cancel_service(v->context);
    
    return sizeof(BUSPACKAGE);
}


int WEBSOCKETCLIENT_SENDBYE(WEBSOCKETCLIENT *v)
{
    if (!v || !v->wsi || !v->is_connected) return -1;

    // Bye is written directly instead of through the ring
    // buffer, so DESTROY can send it during shutdown when
    // nobody services the ring anymore.
    BUSPACKAGE bp;
    BUSPACKAGE_INIT(&bp, BUSPACKAGEMT_BYE, 0, NULL, 0);

    return WEBSOCKETCLIENT_SEND(v, &bp);
}
