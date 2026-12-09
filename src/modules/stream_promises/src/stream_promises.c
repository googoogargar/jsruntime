/* Registers the precompiled node:stream/promises builtin module. */
#include "stream_promises/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_stream_promises_qbc[];
extern const uint32_t jsrt_stream_promises_qbc_size;

int jsrt_stream_promises_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:stream/promises",
                                      jsrt_stream_promises_qbc, jsrt_stream_promises_qbc_size);
}
