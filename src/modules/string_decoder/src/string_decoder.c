/* Registers the precompiled node:string_decoder builtin module. */
#include "string_decoder/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_string_decoder_qbc[];
extern const uint32_t jsrt_string_decoder_qbc_size;

int jsrt_string_decoder_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:string_decoder", jsrt_string_decoder_qbc,
                                      jsrt_string_decoder_qbc_size);
}
