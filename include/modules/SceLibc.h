#ifndef SCE_LIBC_H
#define SCE_LIBC_H

#include <stdint.h>

/*
 * Registers a loaded module's TLS block: the initialised data the block starts
 * with, its size, and the segments that contain the module's own statics.
 * Called by the loader; the guest's __tls_get_addr resolves an access through
 * the address of the pair it was handed.
 */
void SceLibc_register_tls_module(const void *init, uint32_t filesz, uint32_t memsz,
                                 const uintptr_t *lo, const uintptr_t *hi, int count);

#endif
