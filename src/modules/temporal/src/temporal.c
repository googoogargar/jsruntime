/* Registers the precompiled temporal bundle. */
#include "temporal/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_temporal_qbc[];
extern const uint32_t jsrt_temporal_qbc_size;

int jsrt_temporal_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:temporal", jsrt_temporal_qbc,
                                      jsrt_temporal_qbc_size);
}
