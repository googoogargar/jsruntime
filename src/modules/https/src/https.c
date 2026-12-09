/* Registers the precompiled node:https builtin module. */
#include "https/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_https_qbc[];
extern const uint32_t jsrt_https_qbc_size;

int jsrt_https_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:https", jsrt_https_qbc,
                                      jsrt_https_qbc_size);
}
