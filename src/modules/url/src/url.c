/* Registers node:url: installs the ada-backed native bridge, then the module. */
#include "url/module.h"

#include "internal/builtin_module.h"
#include "url_native.h"

extern const uint8_t jsrt_url_qbc[];
extern const uint32_t jsrt_url_qbc_size;

int jsrt_url_install(jsrt_context_t *context) {
  if (jsrt_url_native_install(context) != 0) {
    return -1;
  }
  return jsrt_builtin_module_register(context, "node:url", jsrt_url_qbc,
                                      jsrt_url_qbc_size);
}
