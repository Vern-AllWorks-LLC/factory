/* Factory: the native half of com.vernallworks.factory.Program.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include <jni.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/factory.h"

#define METHOD(type, name) JNIEXPORT type JNICALL Java_com_vernallworks_factory_Program_##name

static factory_program *program(jlong handle) { return (factory_program *)(intptr_t)handle; }

/* UTF-8 crosses as bytes, because Java's own C strings are not quite UTF-8. */
static char *text_in(JNIEnv *env, jbyteArray a) {
    jsize n = (*env)->GetArrayLength(env, a);
    char *s = malloc((size_t)n + 1);
    if (!s) abort();
    (*env)->GetByteArrayRegion(env, a, 0, n, (jbyte *)s);
    s[n] = 0;
    return s;
}

static jbyteArray text_out(JNIEnv *env, const char *s) {
    jsize n = (jsize)strlen(s);
    jbyteArray a = (*env)->NewByteArray(env, n);
    if (a) (*env)->SetByteArrayRegion(env, a, 0, n, (const jbyte *)s);
    return a;
}

METHOD(jbyteArray, nativeVersion)(JNIEnv *env, jclass c) { return (void)c, text_out(env, factory_version()); }

METHOD(jlong, loadFile)(JNIEnv *env, jclass c, jbyteArray path) {
    char *p = text_in(env, path);
    factory_program *r = factory_load_file(p);
    (void)c;
    free(p);
    return (jlong)(intptr_t)r;
}

METHOD(jlong, loadText)(JNIEnv *env, jclass c, jbyteArray name, jbyteArray text, jbyteArray modules) {
    char *n = text_in(env, name), *t = text_in(env, text), *m = text_in(env, modules);
    factory_program *r = factory_load_text(n, t, m);
    (void)c;
    free(n);
    free(t);
    free(m);
    return (jlong)(intptr_t)r;
}

METHOD(void, unload)(JNIEnv *env, jclass c, jlong h) { (void)env, (void)c, factory_unload(program(h)); }
METHOD(jboolean, ok)(JNIEnv *env, jclass c, jlong h) { return (void)env, (void)c, factory_ok(program(h)) ? JNI_TRUE : JNI_FALSE; }
METHOD(jbyteArray, diagnostics)(JNIEnv *env, jclass c, jlong h) { return (void)c, text_out(env, factory_diagnostics(program(h))); }
METHOD(jbyteArray, schema)(JNIEnv *env, jclass c, jlong h) { return (void)c, text_out(env, factory_schema(program(h))); }

/* The context names the thread in factory_call, and callbacks run on it. */
typedef struct {
    JNIEnv *env;
    jclass cls;
    jobject host;
} Context;

static void answer(void *ctx, const char *function, const char *arguments, factory_reply *reply) {
    Context *c = ctx;
    JNIEnv *env = c->env;
    if ((*env)->PushLocalFrame(env, 16) != 0) {
        (*env)->ExceptionClear(env);
        factory_reply_error(reply, "Java is out of memory");
        return;
    }
    jmethodID call = (*env)->GetStaticMethodID(env, c->cls, "answer", "(Lcom/vernallworks/factory/Host;[B[B)[B");
    jbyteArray r = call ? (*env)->CallStaticObjectMethod(env, c->cls, call, c->host, text_out(env, function), text_out(env, arguments)) : NULL;
    jthrowable t = (*env)->ExceptionOccurred(env);
    if (t) {
        (*env)->ExceptionClear(env);
        jmethodID describe = (*env)->GetStaticMethodID(env, c->cls, "describe", "(Ljava/lang/Throwable;)[B");
        r = describe ? (*env)->CallStaticObjectMethod(env, c->cls, describe, t) : NULL;
        (*env)->ExceptionClear(env);
    }
    char *s = r ? text_in(env, r) : NULL;
    if (s && !t) factory_reply_ok(reply, s);
    else factory_reply_error(reply, s ? s : "the host failed");
    free(s);
    (*env)->PopLocalFrame(env, NULL);
}

METHOD(jbyteArray, call)(JNIEnv *env, jclass c, jlong h, jbyteArray function, jbyteArray arguments, jbyteArray options, jobject host) {
    char *f = text_in(env, function), *a = text_in(env, arguments), *o = text_in(env, options);
    Context ctx = {env, c, host};
    char *r = factory_call_with(program(h), f, a, o, host ? answer : NULL, &ctx);
    jbyteArray out = text_out(env, r);
    factory_free(r);
    free(f);
    free(a);
    free(o);
    return out;
}
