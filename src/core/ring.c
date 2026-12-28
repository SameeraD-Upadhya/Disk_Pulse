#include "core/ring.h"

#include <stdint.h>
#include <stdlib.h>

struct RingBuffer {
    Snapshot **items;
    size_t     capacity;
    size_t     head;
    size_t     count;
};

RingBuffer *ring_create(size_t capacity)
{
    if (capacity == 0 || capacity > SIZE_MAX / sizeof(Snapshot *)) {
        return NULL;
    }
    RingBuffer *rb = (RingBuffer *)calloc(1, sizeof(RingBuffer));
    if (rb == NULL) {
        return NULL;
    }
    rb->items = (Snapshot **)calloc(capacity, sizeof(Snapshot *));
    if (rb->items == NULL) {
        free(rb);
        return NULL;
    }
    rb->capacity = capacity;
    rb->head     = 0;
    rb->count    = 0;
    return rb;
}

void ring_destroy(RingBuffer *rb)
{
    if (rb == NULL) {
        return;
    }
    ring_clear(rb);
    free(rb->items);
    rb->items    = NULL;
    rb->capacity = 0;
    free(rb);
}

void ring_clear(RingBuffer *rb)
{
    if (rb == NULL) {
        return;
    }
    for (size_t i = 0; i < rb->capacity; ++i) {
        if (rb->items[i] != NULL) {
            snapshot_destroy(rb->items[i]);
            rb->items[i] = NULL;
        }
    }
    rb->head  = 0;
    rb->count = 0;
}

BOOL ring_resize(RingBuffer *rb, size_t new_capacity)
{
    if (rb == NULL || new_capacity == 0 || new_capacity > SIZE_MAX / sizeof(Snapshot *)) {
        return FALSE;
    }
    if (new_capacity == rb->capacity) {
        return TRUE;
    }

    Snapshot **new_items = (Snapshot **)calloc(new_capacity, sizeof(Snapshot *));
    if (new_items == NULL) {
        return FALSE;
    }

    size_t keep = (rb->count <= new_capacity) ? rb->count : new_capacity;
    size_t drop = rb->count - keep;

    for (size_t i = 0; i < drop; ++i) {
        size_t idx = (rb->head + i) % rb->capacity;
        snapshot_destroy(rb->items[idx]);
        rb->items[idx] = NULL;
    }
    for (size_t i = 0; i < keep; ++i) {
        size_t idx = (rb->head + drop + i) % rb->capacity;
        new_items[i] = rb->items[idx];
        rb->items[idx] = NULL;
    }

    free(rb->items);
    rb->items    = new_items;
    rb->capacity = new_capacity;
    rb->head     = 0;
    rb->count    = keep;
    return TRUE;
}

void ring_push(RingBuffer *rb, Snapshot *owned_snap)
{
    if (rb == NULL || owned_snap == NULL || rb->capacity == 0) {
        snapshot_destroy(owned_snap);
        return;
    }
    if (rb->count < rb->capacity) {
        size_t tail = (rb->head + rb->count) % rb->capacity;
        rb->items[tail] = owned_snap;
        rb->count++;
    } else {
        snapshot_destroy(rb->items[rb->head]);
        rb->items[rb->head] = owned_snap;
        rb->head = (rb->head + 1) % rb->capacity;
    }
}

size_t ring_count(const RingBuffer *rb)
{
    return (rb != NULL) ? rb->count : 0;
}

size_t ring_capacity(const RingBuffer *rb)
{
    return (rb != NULL) ? rb->capacity : 0;
}

void ring_free_copied(Snapshot **snaps, size_t count)
{
    if (snaps == NULL) {
        return;
    }
    for (size_t i = 0; i < count; ++i) {
        snapshot_destroy(snaps[i]);
    }
    free(snaps);
}

BOOL ring_copy_all(const RingBuffer *rb,
                   Snapshot ***out_snaps,
                   size_t *out_count)
{
    if (out_snaps != NULL) {
        *out_snaps = NULL;
    }
    if (out_count != NULL) {
        *out_count = 0;
    }
    if (rb == NULL || out_snaps == NULL || out_count == NULL) {
        return FALSE;
    }
    if (rb->count == 0) {
        return TRUE;
    }
    if (rb->count > SIZE_MAX / sizeof(Snapshot *)) {
        return FALSE;
    }

    Snapshot **arr = (Snapshot **)calloc(rb->count, sizeof(Snapshot *));
    if (arr == NULL) {
        return FALSE;
    }

    for (size_t i = 0; i < rb->count; ++i) {
        size_t idx = (rb->head + i) % rb->capacity;
        arr[i] = snapshot_clone_full(rb->items[idx]);
        if (arr[i] == NULL) {
            ring_free_copied(arr, i);
            return FALSE;
        }
    }

    *out_snaps = arr;
    *out_count = rb->count;
    return TRUE;
}
