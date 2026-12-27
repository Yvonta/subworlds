#pragma once

#include <stddef.h>
#include <string.h>
#include <stdlib.h>


#include "buspackage.h"

typedef struct {
    BUSPACKAGE *buffer;
    size_t sizesamples; // Total number of packages in the buffer
    size_t writeptr;
    size_t readptr;
    int channels;
} PACKAGERING;

PACKAGERING *PACKAGERING_CREATE(BUSPACKAGE *storage, size_t sizesamples);
void PACKAGERING_DESTROY(PACKAGERING *rb);

// How many packages are available to read?
size_t PACKAGERING_AVAILABLEREAD(PACKAGERING *rb);

// How much room (packages) is still free to write?
size_t PACKAGERING_AVAILABLEWRITE(PACKAGERING *rb);

// Write a package to the buffer. Returns the number of packages written.
size_t PACKAGERING_WRITE(PACKAGERING *rb, BUSPACKAGE *data);

// Read a package from the buffer. Returns the number of packages read.
size_t PACKAGERING_READ(PACKAGERING *rb, BUSPACKAGE *data);

// Remove the oldest package of the given type. TRUE when one was dropped.
BOOL PACKAGERING_DROPOLDEST(PACKAGERING *rb, uint16_t type);
