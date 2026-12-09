/* Registers the precompiled node:stream/iter builtin module. */
#include "stream_iter/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_stream_iter_qbc[];
extern const uint32_t jsrt_stream_iter_qbc_size;

int jsrt_stream_iter_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:stream/iter",
                                      jsrt_stream_iter_qbc, jsrt_stream_iter_qbc_size);
}
