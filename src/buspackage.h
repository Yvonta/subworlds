#pragma once

#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>
#include <signal.h>
#include <time.h>
#include <libwebsockets.h>

#include "config.h"
#include "commons.h"
#include "linkedlist.h"
#include "log.h"

#define BUSPACKAGE_FIXED 0xDEADBEEF
#define BUSPACKAGE_VERSION 1
#define BUSPACKAGE_MAXPAYLOAD 4096

/* Shared package types, byte-for-byte the same as Axon, EgoLink
   and Brains; do not renumber. Types 7 and up are control
   messages with JSON payloads (decided 2026-12-14); audio and
   movement stay binary. */
typedef enum {
    BUSPACKAGEMT_NONE = 0,
    BUSPACKAGEMT_CHAT = 1,
    BUSPACKAGEMT_PCM = 2,
    BUSPACKAGEMT_ENDSTREAM = 3,
    BUSPACKAGEMT_MOVEMENT = 4,
    BUSPACKAGEMT_HELLO = 5,
    BUSPACKAGEMT_BYE = 6,
    BUSPACKAGEMT_WELCOME = 7,
    BUSPACKAGEMT_ERROR = 8,
    BUSPACKAGEMT_PRESENCE = 9,
    BUSPACKAGEMT_SPEAKING = 10,
    BUSPACKAGEMT_STATE = 11,
    BUSPACKAGEMT_PING = 12,
    BUSPACKAGEMT_PONG = 13,
    BUSPACKAGEMT_RECORDING = 14
} BUSPACKAGEMT;

typedef struct __attribute__((packed)) buspackage {
    uint32_t fixed;         // Offset 0
    uint16_t version;       // Offset 4
    uint16_t type;          // Offset 6
    uint32_t serial;        // Offset 8
    uint32_t payloadlen;    // Offset 12
    uint8_t  payload[4096]; // Offset 16
} BUSPACKAGE;

/* Type 5, client -> server: exactly 256 bytes. The userid is
   the login token for a user/clone row within the maintainer's
   app (field renamed from creatureid, decided 2026-12-13); it
   is never a session id. Strings are NUL-padded to the fixed
   fields. */
typedef struct __attribute__((packed)) buspackagehello {
  uint8_t apikey[128];
  uint8_t userid[128];
} BUSPACKAGEHELLO;

/* Type 4, client -> server: movement intent ("go left 1,
   top 1") - a desired steering input, never a position.
   Axon validates the payload as exactly this size. */
typedef struct __attribute__((packed)) buspackagemoveinput {
  float inputx;      /* strafe intent, -1..1 (left/right)   */
  float inputz;      /* forward intent, -1..1 (top/bottom)  */
  float heading;     /* desired facing, radians             */
  uint8_t state;     /* requested state: idle/walk/run/sit  */
  uint8_t reserved[3];
} BUSPACKAGEMOVEINPUT;

/* Movement intent flags, carried in
   BUSPACKAGEMOVEINPUT.reserved[0]. JUMP is set only in
   the intent that follows the jump key going down (the
   Subworlds client latches the keypress and sets it in
   the next intent it sends). Senders that predate the
   flag zero reserved, so their participants simply never
   jump; receivers that predate it ignore the byte. The
   remaining reserved bits and bytes stay zero. */
#define BUSPACKAGEINPUTFLAG_JUMP 0x01

/* Type 4, server -> client: a nearby update is a uint32 count
   followed by that many of these states, nearest first. */
typedef struct __attribute__((packed)) buspackagemovestate {
  uint32_t participant; /* participant id in the reality */
  float px, py, pz;  /* position, meters                    */
  float heading;     /* facing direction, radians           */
  float speed;       /* current speed, m/s                  */
  float acceleration;/* current acceleration, m/s^2         */
  uint8_t state;     /* animation / player-or-clone state   */
  uint8_t room;      /* room index, 0 = outdoors/no room    */
  uint16_t reserved;
} BUSPACKAGEMOVESTATE;

/* Animation / participant states carried in the movement
   structs (requested by the participant, integrated/relayed
   by Axon, never decided by Axon). */
#define BUSPACKAGESTATE_IDLE 0
#define BUSPACKAGESTATE_WALK 1
#define BUSPACKAGESTATE_RUN 2
#define BUSPACKAGESTATE_SIT 3

/* Fixed sub-header at the start of server -> client chat, PCM
   and (usually) endstream payloads, so the receiver knows who
   is speaking and can order/jitter-buffer per speaker.
   Client -> server chat and PCM carry no header. */
typedef struct __attribute__((packed)) buspackagespeakerheader {
  uint32_t participant; /* speaker participant id */
  uint32_t sequence;    /* per-speaker sequence   */
} BUSPACKAGESPEAKERHEADER;

/* Parsed type 7 (welcome) control payload, as sent by Axon. */
typedef struct {
  uint32_t participant;
  long long id;
  char type[32];
  char name[128];
  long long worldid;
  int mapversion;
  BOOL canspeak;
  BOOL canmove;
  int tickrate;
  float spawnx;
  float spawny;
  float spawnz;
  float spawnheading;
} BUSPACKAGECONTROLWELCOME;

/* Parsed type 8 (error) control payload, as sent by Axon. */
typedef struct {
  int code;
  char message[256];
} BUSPACKAGECONTROLERROR;

/* Parsed type 9 (presence) control payload, as sent by Axon. */
typedef struct {
  uint32_t participant;
  char type[32];
  char name[128];
  BOOL joined;
} BUSPACKAGECONTROLPRESENCE;

/* Parsed type 10 (speaking) control payload, as sent by Axon. */
typedef struct {
  uint32_t participant;
  BOOL speaking;
} BUSPACKAGECONTROLSPEAKING;



BOOL BUSPACKAGE_TEST(BUSPACKAGE *bp);
BUSPACKAGE *BUSPACKAGE_CREATE();
void BUSPACKAGE_DESTROY(BUSPACKAGE *v);
void BUSPACKAGE_INIT(BUSPACKAGE *v, uint16_t type, uint32_t serial, const void *payload, uint32_t payloadlen);
/* Full client-side validation of one received (server ->
   client) package. Returns TRUE when the package may be
   dispatched to the receive handler. */
BOOL BUSPACKAGE_VALIDATE(BUSPACKAGE *bp);
/* Splits a server -> client chat/PCM/endstream package into
   its speaker header and the data behind it. Returns TRUE
   when the package carries a complete speaker header. */
BOOL BUSPACKAGE_SPEAKER(BUSPACKAGE *bp, uint32_t *participant, uint32_t *sequence, const uint8_t **data, uint32_t *datalen);
/* Builds a client -> server PCM package: raw 16000 Hz mono
   int16 samples and NO speaker header - Axon's human PCM
   path reads the payload as samples directly (Axon app.c
   APP_PCMFROMHUMAN). At most BUSPACKAGE_MAXPAYLOAD/2 samples
   fit. Returns FALSE for an empty or oversize chunk. */
BOOL BUSPACKAGE_BUILDPCM(BUSPACKAGE *bp, const int16_t *pcm, int samples);
/* Nearby movement updates (type 4, server -> client). */
int BUSPACKAGE_MOVEMENTCOUNT(BUSPACKAGE *bp);
BOOL BUSPACKAGE_MOVEMENTSTATE(BUSPACKAGE *bp, int index, BUSPACKAGEMOVESTATE *out);
/* JSON control payload parsers (types 7-10). Each returns
   TRUE and fills out when the payload matches Axon's shape. */
BOOL BUSPACKAGE_CONTROLWELCOME(BUSPACKAGE *bp, BUSPACKAGECONTROLWELCOME *out);
BOOL BUSPACKAGE_CONTROLERROR(BUSPACKAGE *bp, BUSPACKAGECONTROLERROR *out);
BOOL BUSPACKAGE_CONTROLPRESENCE(BUSPACKAGE *bp, BUSPACKAGECONTROLPRESENCE *out);
BOOL BUSPACKAGE_CONTROLSPEAKING(BUSPACKAGE *bp, BUSPACKAGECONTROLSPEAKING *out);
