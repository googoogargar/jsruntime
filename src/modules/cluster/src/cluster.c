/* Registers the precompiled node:cluster builtin module. */
#include "cluster/module.h"
#include "internal/builtin_module.h"
extern const uint8_t jsrt_cluster_qbc[];
extern const uint32_t jsrt_cluster_qbc_size;
int jsrt_cluster_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:cluster", jsrt_cluster_qbc,
                                      jsrt_cluster_qbc_size);
}
