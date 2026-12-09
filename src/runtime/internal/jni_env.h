/*
 * JNI environment helpers shared by modules that call Java/ART APIs.
 */
#ifndef JSRT_INTERNAL_JNI_ENV_H
#define JSRT_INTERNAL_JNI_ENV_H

#include <stdbool.h>

#include <jni.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The JavaVM registered by JNI_OnLoad, or NULL when running without a VM. */
JSRT_INTERNAL_API JavaVM *jsrt_java_vm_get(void);

/* JNIEnv for the calling thread, attaching it when necessary. Returns NULL
 * when no JavaVM is registered or the attachment failed. */
JSRT_INTERNAL_API JNIEnv *jsrt_jni_env_get(void);

/* Detach the calling thread (used by pool workers at shutdown or when the
 * caller attached temporarily). Safe when the thread is not attached. */
JSRT_INTERNAL_API void jsrt_jni_env_detach(void);

#ifdef __cplusplus
}
#endif

#endif /* JSRT_INTERNAL_JNI_ENV_H */
