#pragma once

/*
 * streambuffer - turns the websocket byte stream back into
 * whole buspackages.
 *
 * A buspackage is a fixed 4112-byte frame, but a websocket
 * delivers bytes, not frames: libwebsockets may hand the
 * client half a package, exactly one, or several glued
 * together, depending on how the sender and the network
 * chunked them. Step 1's receive path demanded that one
 * callback carry exactly one package and closed the
 * connection when it did not - a chunking fact, not a
 * protocol error. This buffer is the step 1.1 fix: append
 * whatever arrives, and every complete, valid package in
 * the buffer is dispatched, in wire order. A frame that
 * fails validation is dropped one byte at a time until the
 * fixed header magic lines up again, so garbage on the wire
 * costs bytes, never the connection.
 */

#include "buspackage.h"

/* Room for at least four whole packages; complete packages
   are drained on every append, so the slack is headroom
   for a partial package plus resync, not a queue. */
#define STREAMBUFFER_CAPACITY (6 * sizeof(BUSPACKAGE))

/* Called once per complete, validated package, in wire
   order, while the package is still the buffer's own copy -
   copy out what must outlive the call. */
typedef void (*STREAMBUFFERHANDLER)(void *user, BUSPACKAGE *bp);

typedef struct {
    unsigned char data[STREAMBUFFER_CAPACITY];
    size_t used;   /* bytes currently held */
} STREAMBUFFER;

void STREAMBUFFER_INIT(STREAMBUFFER *v);
/* Append bytes and dispatch every complete, valid package
   they contain to handler(user, bp). Returns how many
   packages were dispatched. Chunk shapes never fail this:
   a package may arrive split over any number of appends,
   and several packages may arrive in one append. */
int STREAMBUFFER_APPEND(STREAMBUFFER *v, const unsigned char *data, size_t len,
                        STREAMBUFFERHANDLER handler, void *user);
