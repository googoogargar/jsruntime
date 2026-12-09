/* Registers the precompiled node:zlib/iter builtin module. */
#include "zlib_iter/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_zlib_iter_qbc[];
extern const uint32_t jsrt_zlib_iter_qbc_size;

int jsrt_zlib_iter_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:zlib/iter",
                                      jsrt_zlib_iter_qbc,
                                      jsrt_zlib_iter_qbc_size);
}
