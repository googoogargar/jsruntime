/* Registers the precompiled node:async_context builtin module. */
#include "async_context/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_async_context_qbc[];
extern const uint32_t jsrt_async_context_qbc_size;

int jsrt_async_context_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:async_context",
                                      jsrt_async_context_qbc,
                                      jsrt_async_context_qbc_size);
}
