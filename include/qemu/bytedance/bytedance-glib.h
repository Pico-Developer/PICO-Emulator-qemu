/*
 * Temporary old glib supplement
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

#ifndef BYTEDANCE_GLIB_H
#define BYTEDANCE_GLIB_H

#include <stdio.h>
#include <stdlib.h>

/**
 * @file
 *
 * The glib-2.0 in the emulator code base is outdated. Thus, it is missing
 * a few crucial but relatively new APIs such as g_autofree or g_autoptr
 *
 * Until we rebase our code to use a sufficiently new glib-2.0, we define
 * a small subset of glib features.
 *
 *
 * TODO(kyoungwon.kim@): remove the file entirely once glib-2.0 is updated.
 *
 * example:
 *
 * static void deleter(CustomType*);
 * G_DEFINE_CLEANUP_FUNC(CustomType, deleter)
 *
 * void any_function()
 * {
 *      g_autofree int *i = g_new(int, 5);
 *      g_autoptr(CustomType) c = g_new(CustomType, 1)
 *      init_custom_type(c);
 * }
 */

#ifndef g_autoptr
#undef G_DEFINE_CLEANUP_FUNC
/**
 * The type of func is void (*)(T*)
 */
#define G_DEFINE_AUTOPTR_CLEANUP_FUNC(T, func)         \
    static void g_autoptr_clean_up_##T(void *ptr) \
    {                                          \
        T **typed_ptr = (T **)ptr;             \
        if (!typed_ptr || !*typed_ptr) {       \
            return;                            \
        }                                      \
        func(*typed_ptr);                      \
        *typed_ptr = NULL;                     \
    }
/* note that func in cleanup(func) is given the address of a pointer variable
 * after being type-casted to void*
 */
#define g_autoptr(T) __attribute__((cleanup(g_autoptr_clean_up_##T))) T *
#endif

#ifndef g_auto
#undef G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC
#define G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(T, func)  \
    static void g_auto_clean_up_clear_##T(T * ptr) \
    {                                              \
        if (!ptr) {                                \
            return;                                \
        }                                          \
        func(ptr);                                 \
    }
#define g_auto(T) __attribute__((cleanup(g_auto_clean_up_clear_##T))) T
#endif

#ifndef g_autofree
/**
 * call g_free() on the *ptr_var_address
 *
 * \param[in,out] ptr_var_address The address of the given pointer variable
 *                                where the pointer variable keeps the address
 *                                of the object to be deleted
 */
static void generic_free(void *ptr_var_address)
{
    if (!ptr_var_address) {
        return;
    }
    void *ptr = *((void **)ptr_var_address);
    g_free(ptr);
}
#define g_autofree __attribute__((cleanup(generic_free)))
#endif

#endif /* BYTEDANCE_GLIB_H */
