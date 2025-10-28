/*
 * Hash set for coreaudio only
 *
 * Copyright (c) 2024 ByteDance Ltd.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#ifndef COREAUDIO_HASH_H
#define COREAUDIO_HASH_H

#include <stdbool.h>
#include <sys/types.h>

typedef struct CoreAudioHashNode {
    void *key;
    struct CoreAudioHashNode *next;
} CoreAudioHashNode;

typedef struct CoreAudioHashSet {
    CoreAudioHashNode **buckets;
    ssize_t n_items;
} CoreAudioHashSet;

/*
 * Creates an empty Hash Set of void* objects.
 *
 * We don't support re-hashing, re-sizing, etc.
 * This is very simple hash set with the fixed-
 * sized buckets.
 */
CoreAudioHashSet *coreaudio_create_set();
void coreaudio_destroy_set(CoreAudioHashSet *set);

/*
 * Inserts a key-value pair into the hash set.
 *
 * Returns true if newly added. If the key existed or !set or !key, returns
 * false.
 */
bool coreaudio_insert_to_set(CoreAudioHashSet *set, void *key);

bool coreaudio_has_item_in_set(CoreAudioHashSet *set, void *key);

/*
 * Removes from the set if key exists.
 *
 * Returns true if the key was exists. The function makes sure that the key is
 * removed.
 */
bool coreaudio_remove_from_set(CoreAudioHashSet *set, void *key);

#endif
/* end of COREAUDIO_HASH_H */
