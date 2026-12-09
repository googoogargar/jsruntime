/* Registers the precompiled node:assert builtin module. */
#include "assert/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_assert_qbc[];
extern const uint32_t jsrt_assert_qbc_size;

int jsrt_assert_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:assert", jsrt_assert_qbc,
                                      jsrt_assert_qbc_size);
}
