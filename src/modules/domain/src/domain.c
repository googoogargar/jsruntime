/* Registers the precompiled node:domain builtin module. */
#include "domain/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_domain_qbc[];
extern const uint32_t jsrt_domain_qbc_size;

int jsrt_domain_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:domain", jsrt_domain_qbc,
                                      jsrt_domain_qbc_size);
}
