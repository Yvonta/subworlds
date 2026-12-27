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

void COMMONS_NORMALFROMHEIGHT(const float *heights, int width, int rows, float strength, unsigned char *rgb)
{
    if(!heights || !rgb || width <= 0 || rows <= 0)
    {
        return;
    }
    for(int y = 0; y < rows; y++)
    {
        int yup = (y + rows - 1) % rows;
        int ydown = (y + 1) % rows;
        for(int x = 0; x < width; x++)
        {
            int xleft = (x + width - 1) % width;
            int xright = (x + 1) % width;
            /* Sobel: the weighted difference across each
               axis. The wrap keeps a tiling field
               seamless. */
            float dx = (heights[yup * width + xright] + 2.0f * heights[y * width + xright] + heights[ydown * width + xright])
                     - (heights[yup * width + xleft] + 2.0f * heights[y * width + xleft] + heights[ydown * width + xleft]);
            float dy = (heights[ydown * width + xleft] + 2.0f * heights[ydown * width + x] + heights[ydown * width + xright])
                     - (heights[yup * width + xleft] + 2.0f * heights[yup * width + x] + heights[yup * width + xright]);
            float nx = -dx * strength * 0.25f;
            float ny = dy * strength * 0.25f;
            float nz = 1.0f;
            float length = sqrtf(nx * nx + ny * ny + nz * nz);
            nx /= length;
            ny /= length;
            nz /= length;
            unsigned char *out = rgb + ((size_t)y * (size_t)width + (size_t)x) * 3u;
            out[0] = (unsigned char)((nx * 0.5f + 0.5f) * 255.0f + 0.5f);
            out[1] = (unsigned char)((ny * 0.5f + 0.5f) * 255.0f + 0.5f);
            out[2] = (unsigned char)((nz * 0.5f + 0.5f) * 255.0f + 0.5f);
        }
    }
}
