/* Registers the precompiled node:stream/web builtin module. */
#include "stream_web/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_stream_web_qbc[];
extern const uint32_t jsrt_stream_web_qbc_size;

int jsrt_stream_web_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:stream/web",
                                      jsrt_stream_web_qbc,
                                      jsrt_stream_web_qbc_size);
}
