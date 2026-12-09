/* Registers the precompiled node:events builtin module. */
#include "events/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_events_qbc[];
extern const uint32_t jsrt_events_qbc_size;

int jsrt_events_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:events", jsrt_events_qbc,
                                      jsrt_events_qbc_size);
}
