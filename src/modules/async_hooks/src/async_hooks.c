/* Registers the precompiled node:async_hooks builtin module. */
#include "async_hooks/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_async_hooks_qbc[];
extern const uint32_t jsrt_async_hooks_qbc_size;

int jsrt_async_hooks_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:async_hooks",
                                      jsrt_async_hooks_qbc,
                                      jsrt_async_hooks_qbc_size);
}
