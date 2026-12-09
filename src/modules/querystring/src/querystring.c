/* Registers the precompiled node:querystring builtin module. */
#include "querystring/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_querystring_qbc[];
extern const uint32_t jsrt_querystring_qbc_size;

int jsrt_querystring_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:querystring", jsrt_querystring_qbc,
                                      jsrt_querystring_qbc_size);
}
