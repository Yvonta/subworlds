#include "streambuffer.h"

#include <string.h>

#include "log.h"

void STREAMBUFFER_INIT(STREAMBUFFER *v)
{
  if(!v)
  {
    return;
  }
  memset(v, 0, sizeof(STREAMBUFFER));
}

/* Is the fixed header magic readable at offset? Fewer than
   four bytes left in the buffer means "not yet", not "no". */
static BOOL STREAMBUFFER_MAGICAT(STREAMBUFFER *v, size_t offset)
{
  uint32_t fixed = 0;
  if(offset + sizeof(fixed) > v->used)
  {
    return FALSE;
  }
  memcpy(&fixed, v->data + offset, sizeof(fixed));
  return fixed == BUSPACKAGE_FIXED ? TRUE : FALSE;
}

static void STREAMBUFFER_DROP(STREAMBUFFER *v, size_t count)
{
  if(count >= v->used)
  {
    v->used = 0;
    return;
  }
  memmove(v->data, v->data + count, v->used - count);
  v->used -= count;
}

/* Dispatch every complete, valid package the buffer holds
   and return how many that was. Bytes before the next
   header magic are not a package and go; a whole frame that
   fails validation loses one byte and the search starts
   over, so the stream resyncs on the next real frame. */
static int STREAMBUFFER_DRAIN(STREAMBUFFER *v, STREAMBUFFERHANDLER handler, void *user)
{
  int dispatched = 0;
  for(;;)
  {
    size_t offset = 0;
    BOOL found = FALSE;
    while(offset + sizeof(uint32_t) <= v->used)
    {
      if(STREAMBUFFER_MAGICAT(v, offset))
      {
        found = TRUE;
        break;
      }
      offset++;
    }
    if(!found)
    {
      /* No magic in sight: keep only the last three bytes,
         which may be the start of a magic split over two
         chunks. */
      if(v->used > 3)
      {
        STREAMBUFFER_DROP(v, v->used - 3);
      }
      break;
    }
    if(offset > 0)
    {
      STREAMBUFFER_DROP(v, offset);
      continue;
    }

    /* Magic at the front, but the frame is not whole yet. */
    if(v->used < sizeof(BUSPACKAGE))
    {
      break;
    }

    BUSPACKAGE bp;
    memcpy(&bp, v->data, sizeof(BUSPACKAGE));
    if(BUSPACKAGE_VALIDATE(&bp))
    {
      if(handler)
      {
        handler(user, &bp);
      }
      dispatched++;
      STREAMBUFFER_DROP(v, sizeof(BUSPACKAGE));
    }
    else
    {
      E("streambuffer: invalid package (type %i, payloadlen %u), resyncing.",
        (int)bp.type, (unsigned int)bp.payloadlen);
      STREAMBUFFER_DROP(v, 1);
    }
  }
  return dispatched;
}

int STREAMBUFFER_APPEND(STREAMBUFFER *v, const unsigned char *data, size_t len,
                        STREAMBUFFERHANDLER handler, void *user)
{
  if(!v || !data)
  {
    return 0;
  }
  int dispatched = 0;
  size_t offset = 0;
  while(offset < len)
  {
    size_t room = sizeof(v->data) - v->used;
    if(room == 0)
    {
      /* The drain runs on every append and a full buffer
         always yields or drops bytes, so this cannot be
         reached in practice; never let a full buffer wedge
         the stream anyway. */
      STREAMBUFFER_DROP(v, 1);
      room = 1;
    }
    size_t take = len - offset;
    if(take > room)
    {
      take = room;
    }
    memcpy(v->data + v->used, data + offset, take);
    v->used += take;
    offset += take;
    dispatched += STREAMBUFFER_DRAIN(v, handler, user);
  }
  return dispatched;
}
