/* Registers the precompiled node:punycode builtin module. */
#include "punycode/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_punycode_qbc[];
extern const uint32_t jsrt_punycode_qbc_size;

int jsrt_punycode_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:punycode", jsrt_punycode_qbc,
                                      jsrt_punycode_qbc_size);
}
