/* Registers the precompiled node:dgram builtin module. */
#include "dgram/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_dgram_qbc[];
extern const uint32_t jsrt_dgram_qbc_size;

int jsrt_dgram_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:dgram", jsrt_dgram_qbc,
                                      jsrt_dgram_qbc_size);
}
