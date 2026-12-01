#ifndef VITA2NATIVE_IMPORT_TRACE_H
#define VITA2NATIVE_IMPORT_TRACE_H

#include <stdint.h>

/*
 * VITA2NATIVE_DEBUG_TRACE_IMPORTS interposes every resolved import stub with a
 * thunk that records the NID and the guest call site before jumping to the real
 * implementation. A title that goes quiet is then traceable at the API level
 * without a debugger: the last calls before the silence name the subsystem that
 * never answers.
 *
 * The guest runs natively here, so the thunks are hand-assembled ARM (import
 * stubs are ARM in this loader's modules) and live in one shared RWX page.
 */

/* Returns the thunk to place in the stub, or `target` when tracing is off. */
uintptr_t import_trace_wrap(uint32_t nid, uintptr_t target);

/* Same, for an import the loader could not resolve: traces the call and then
   returns `error`. Returns 0 when tracing is off. */
uintptr_t import_trace_wrap_missing(uint32_t nid, uint32_t error);

/* True when tracing is enabled; callers use it to skip building thunks. */
int import_trace_enabled(void);

#endif
