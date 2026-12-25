#include "commons.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <math.h>

BOOL COMMONS_PARSEFLOAT(const char *str, float *out)
{
    if(str == NULL || *str == '\0' || out == NULL)
    {
        return FALSE;
    }

    errno = 0;
    char *endptr = NULL;
    float val = strtof(str, &endptr);

    // Overflow or underflow (note: underflow sets ERANGE and returns a subnormal/0 float)
    if(errno == ERANGE)
    {
        return FALSE;
    }

    // Ensure at least one valid character was consumed and nothing trailing remains
    if(endptr == str || *endptr != '\0')
    {
        return FALSE;
    }

    // Reject NaN or Inf unless you explicitly want to allow them
    if(!isfinite(val))
    {
        return FALSE;
    }

    *out = val;
    return TRUE;
}

BOOL COMMONS_PARSEINT(const char *str, int *out)
{
    if(str == NULL || *str == '\0' || out == NULL)
    {
        return FALSE;
    }

    errno = 0;
    char *endptr = NULL;
    long val = strtol(str, &endptr, 10); // base 10

    // Check for overflow/underflow
    if(errno == ERANGE || val < INT_MIN || val > INT_MAX)
    {
        return FALSE;
    }

    // Ensure at least one digit was parsed and no trailing characters exist
    if(endptr == str || *endptr != '\0')
    {
        return FALSE;
    }

    *out = (int)val;
    return TRUE;
}

const char *COMMONS_GETENVIROMENTOR(const char *name, const char *default_value)
{
    const char *value = getenv(name);
    return (value != NULL) ? value : default_value;
}

BOOL COMMONS_POINTINFRONT(float camerapx, float camerapy, float camerapz,
                          float targetx, float targety, float targetz,
                          float pointx, float pointy, float pointz)
{
    float forwardx = targetx - camerapx;
    float forwardy = targety - camerapy;
    float forwardz = targetz - camerapz;
    float toanchorx = pointx - camerapx;
    float toanchory = pointy - camerapy;
    float toanchorz = pointz - camerapz;
    float dot = forwardx * toanchorx + forwardy * toanchory + forwardz * toanchorz;
    return (dot > 0.0f) ? TRUE : FALSE;
}

unsigned char *COMMONS_MESHCOLOURS(int vertexcount)
{
    if(vertexcount <= 0)
    {
        return NULL;
    }
    unsigned char *colours = (unsigned char *)malloc((size_t)vertexcount * 4u);
    if(!colours)
    {
        return NULL;
    }
    memset(colours, 0xff, (size_t)vertexcount * 4u);
    return colours;
}
