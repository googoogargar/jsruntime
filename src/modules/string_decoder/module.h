/* node:string_decoder builtin module (internal install hook). */
#ifndef JSRT_MODULES_STRING_DECODER_H
#define JSRT_MODULES_STRING_DECODER_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

JSRT_INTERNAL_API int jsrt_string_decoder_install(jsrt_context_t *context);

#ifdef __cplusplus
}
#endif

#endif
