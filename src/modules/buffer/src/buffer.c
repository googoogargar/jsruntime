/* Registers the precompiled node:buffer builtin module. */
#include "buffer/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_buffer_qbc[];
extern const uint32_t jsrt_buffer_qbc_size;

int jsrt_buffer_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:buffer", jsrt_buffer_qbc,
                                      jsrt_buffer_qbc_size);
}
