/* Registers the precompiled node:perf_hooks builtin module. */
#include "perf_hooks/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_perf_hooks_qbc[];
extern const uint32_t jsrt_perf_hooks_qbc_size;

int jsrt_perf_hooks_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:perf_hooks", jsrt_perf_hooks_qbc,
                                      jsrt_perf_hooks_qbc_size);
}
