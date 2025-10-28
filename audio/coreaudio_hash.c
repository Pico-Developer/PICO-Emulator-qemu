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

#include "qemu/osdep.h"

#include <stdint.h>

#include "audio/coreaudio_hash.h"
#include "qemu/bytedance/bytedance-glib.h"

/*
 * The bucket size.
 */
static const unsigned int kBucketSize = 10;

static unsigned int hash(void *key)
{
    return ((uintptr_t)key) % kBucketSize;
}

CoreAudioHashSet *coreaudio_create_set()
{
    CoreAudioHashSet *set = g_new(CoreAudioHashSet, 1);
    set->buckets = g_new(CoreAudioHashNode*, kBucketSize);
    for (unsigned int i = 0; i < kBucketSize; i++) {
        set->buckets[(int) i] = NULL;
    }
    set->n_items = 0;
    return set;
}

void coreaudio_destroy_set(CoreAudioHashSet *set)
{
    if (!set) {
        return;
    }
    for (unsigned int i = 0; i != kBucketSize; i++) {
        CoreAudioHashNode *node = set->buckets[i];
        while (node) {
            CoreAudioHashNode *temp = node;
            node = node->next;
            g_free(temp);
        }
    }
    set->n_items = 0;
    g_free(set->buckets);
    g_free(set);
}

bool coreaudio_insert_to_set(CoreAudioHashSet *set, void *key)
{
    if (!key || !set) {
        return false;
    }
    unsigned int index = hash(key);
    CoreAudioHashNode *node = set->buckets[index];
    while (node) {
        if (node->key == key) {
            return false;
        }
        node = node->next;
    }

    CoreAudioHashNode *new_node = g_new(CoreAudioHashNode, 1);
    new_node->key = key;
    new_node->next = set->buckets[index];
    set->buckets[index] = new_node;
    set->n_items += 1;
    return true;
}

static CoreAudioHashNode *coreaudio_lookup_impl(CoreAudioHashSet *set,
                                                void *key)
{
    if (!set || !key) {
        return NULL;
    }
    unsigned int index = hash(key);

    CoreAudioHashNode *node = set->buckets[index];
    while (node) {
        if (node->key == key) {
            return node;
        }
        node = node->next;
    }
     return NULL;
}

bool coreaudio_has_item_in_set(CoreAudioHashSet *set, void *key)
{
    return (coreaudio_lookup_impl(set, key) != NULL);
}

bool coreaudio_remove_from_set(CoreAudioHashSet *set, void *key)
{
    CoreAudioHashNode *node = coreaudio_lookup_impl(set, key);
    if (!node) {
        return false;
    }
    unsigned int index = hash(key);
    CoreAudioHashNode *head = set->buckets[index];
    CoreAudioHashNode *second = head->next;

    if (node != head) {
        void *tmp = node->key;
        node->key = head->key;
        head->key = tmp;
    }
    set->buckets[index] = second;
    head->next = NULL;
    g_free(head);
    set->n_items -= 1;
    return true;
}
