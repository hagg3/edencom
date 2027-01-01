// NetAndroid_native.cpp — NetBackend_native.h on Android, over HttpURLConnection (ROADMAP AND.7).
//
// The transfer itself is Java (native/android/.../Http.java), so that the system's TLS, proxy and
// cleartext rules apply and no HTTP or TLS library is cross-built. This file is the JNI between the
// two: one blocking call down, and three callbacks up on the same thread.
//
// THREADS. A request runs on Net_native.cpp's worker, which Java has never seen: it attaches for the
// length of the call and detaches. FindClass on such a thread sees only system classes, so the class
// is looked up once from eden_net_backend_available(), which Net_native.cpp calls on the engine's
// main thread before it starts any worker.
#include "NetBackend_native.h"

#include <SDL3/SDL_system.h>
#include <jni.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace {

JavaVM* g_vm = nullptr;      // these three are written once, under g_once, before any worker exists
jclass g_http = nullptr;
jmethodID g_run = nullptr;
std::once_flag g_once;

void look_up() {
    JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    if (!env || env->GetJavaVM(&g_vm) != JNI_OK) return;
    jclass c = env->FindClass("io/github/hagg3/emod/Http");
    if (c) g_run = env->GetStaticMethodID(c, "run", "([B[B[BJ[I)Ljava/lang/String;");
    if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); }
    if (g_run) g_http = static_cast<jclass>(env->NewGlobalRef(c));
    if (c) env->DeleteLocalRef(c);
}

jbyteArray bytes(JNIEnv* env, const char* s) {
    if (!s) return nullptr;
    const jsize n = static_cast<jsize>(std::strlen(s));
    jbyteArray a = env->NewByteArray(n);
    if (a) env->SetByteArrayRegion(a, 0, n, reinterpret_cast<const jbyte*>(s));
    return a;
}

const EdenNetCallbacks* callbacks(jlong request) {
    return reinterpret_cast<const EdenNetCallbacks*>(static_cast<intptr_t>(request));
}

// GET when contentType is null; otherwise POST the file at bodyPath.
int run(const char* url, const char* contentType, const char* bodyPath, const EdenNetCallbacks* cb, int* httpStatus,
        char* err, int errcap) {
    *httpStatus = 0;
    std::snprintf(err, errcap, "could not start a transfer");
    if (!g_http) return 0;
    JNIEnv* env = nullptr;
    bool attached = false;
    if (g_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
        if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return 0;
        attached = true;
    }
    int ok = 0;
    if (env->PushLocalFrame(8) == 0) {
        jbyteArray u = bytes(env, url), type = bytes(env, contentType), body = bytes(env, bodyPath);
        jintArray status = env->NewIntArray(1);
        if (u && status && (!contentType || (type && body))) {
            jstring why = static_cast<jstring>(env->CallStaticObjectMethod(
                g_http, g_run, u, type, body, static_cast<jlong>(reinterpret_cast<intptr_t>(cb)), status));
            if (!env->ExceptionCheck()) {
                jint code = 0;
                env->GetIntArrayRegion(status, 0, 1, &code);
                *httpStatus = code;
                ok = why ? 0 : 1;
                if (why) {
                    if (const char* s = env->GetStringUTFChars(why, nullptr)) {
                        std::snprintf(err, errcap, "%s", s);
                        env->ReleaseStringUTFChars(why, s);
                    }
                }
            }
        }
        if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); }
        env->PopLocalFrame(nullptr);
    } else {
        env->ExceptionClear();
    }
    if (attached) g_vm->DetachCurrentThread();
    return ok;
}

}  // namespace

extern "C" JNIEXPORT void JNICALL Java_io_github_hagg3_emod_Http_nativeTotal(JNIEnv*, jclass, jlong request, jlong total) {
    const EdenNetCallbacks* cb = callbacks(request);
    if (cb->on_total) cb->on_total(cb->ctx, total);
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_hagg3_emod_Http_nativeData(JNIEnv* env, jclass, jlong request,
                                                                                jbyteArray data, jint count) {
    const EdenNetCallbacks* cb = callbacks(request);
    jbyte* p = env->GetByteArrayElements(data, nullptr);
    if (!p) return JNI_FALSE;
    const int ok = cb->on_data(cb->ctx, p, static_cast<size_t>(count));
    env->ReleaseByteArrayElements(data, p, JNI_ABORT);   // read only
    return ok ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_hagg3_emod_Http_nativeCancelled(JNIEnv*, jclass, jlong request) {
    const EdenNetCallbacks* cb = callbacks(request);
    return cb->cancelled && cb->cancelled(cb->ctx) ? JNI_TRUE : JNI_FALSE;
}

extern "C" int eden_net_backend_available(void) {
    std::call_once(g_once, look_up);
    return g_http ? 1 : 0;
}

extern "C" int eden_net_backend_fetch(const char* url, const EdenNetCallbacks* cb, int* httpStatus,
                                      char* err, int errcap) {
    return run(url, nullptr, nullptr, cb, httpStatus, err, errcap);
}

extern "C" int eden_net_backend_post_file(const char* url, const char* contentType, const char* bodyPath,
                                          const EdenNetCallbacks* cb, int* httpStatus, char* err, int errcap) {
    return run(url, contentType, bodyPath, cb, httpStatus, err, errcap);
}
