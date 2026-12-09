/* fs.watch support (inotify + epoll), installed into the fs native object. */
#ifndef JSRT_FS_WATCH_H
#define JSRT_FS_WATCH_H

#include "context.h"
#include "quickjs.h"

#ifdef __cplusplus
extern "C" {
#endif

void jsrt_fs_watch_install(jsrt_context_t *context, JSContext *ctx,
                           JSValueConst native);

#ifdef __cplusplus
}
#endif

#endif
