/* Registers the precompiled node:worker_threads builtin module. */
#include "worker_threads/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_worker_threads_qbc[];
extern const uint32_t jsrt_worker_threads_qbc_size;

int jsrt_worker_threads_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:worker_threads",
                                      jsrt_worker_threads_qbc,
                                      jsrt_worker_threads_qbc_size);
}
