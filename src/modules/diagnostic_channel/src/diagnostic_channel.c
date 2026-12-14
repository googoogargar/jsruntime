/* Registers the precompiled node:diagnostic_channel builtin module. */
#include "diagnostic_channel/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_diagnostic_channel_qbc[];
extern const uint32_t jsrt_diagnostic_channel_qbc_size;

int jsrt_diagnostic_channel_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:diagnostic_channel",
                                    jsrt_diagnostic_channel_qbc,
                                    jsrt_diagnostic_channel_qbc_size);
}
