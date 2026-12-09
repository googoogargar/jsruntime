/* Registers the precompiled node:webcrypto builtin module. */
#include "webcrypto/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_webcrypto_qbc[];
extern const uint32_t jsrt_webcrypto_qbc_size;

int jsrt_webcrypto_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:webcrypto",
                                      jsrt_webcrypto_qbc,
                                      jsrt_webcrypto_qbc_size);
}
