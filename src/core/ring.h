#ifndef DISKPULSE_CORE_RING_H
#define DISKPULSE_CORE_RING_H

#include <stddef.h>
#include <windows.h>
#include "core/snapshot.h"

typedef struct RingBuffer RingBuffer;

RingBuffer *ring_create(size_t capacity);
void        ring_destroy(RingBuffer *rb);
void        ring_clear(RingBuffer *rb);
BOOL        ring_resize(RingBuffer *rb, size_t new_capacity);
void        ring_push(RingBuffer *rb, Snapshot *owned_snap);
size_t      ring_count(const RingBuffer *rb);
size_t      ring_capacity(const RingBuffer *rb);
BOOL        ring_copy_all(const RingBuffer *rb,
                          Snapshot ***out_snaps,
                          size_t *out_count);
void        ring_free_copied(Snapshot **snaps, size_t count);

#endif
