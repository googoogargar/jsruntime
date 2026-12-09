/* Registers the precompiled node:stream/consumers builtin module. */
#include "stream_consumers/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_stream_consumers_qbc[];
extern const uint32_t jsrt_stream_consumers_qbc_size;

int jsrt_stream_consumers_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:stream/consumers",
                                      jsrt_stream_consumers_qbc, jsrt_stream_consumers_qbc_size);
}
