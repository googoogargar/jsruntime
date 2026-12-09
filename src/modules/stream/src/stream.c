/* Registers the precompiled node:stream builtin module. */
#include "stream/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_stream_qbc[];
extern const uint32_t jsrt_stream_qbc_size;

int jsrt_stream_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:stream", jsrt_stream_qbc,
                                      jsrt_stream_qbc_size);
}
