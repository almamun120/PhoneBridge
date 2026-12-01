#include <jni.h>
#include "rnnoise.h"

extern "C" {
JNIEXPORT jlong JNICALL Java_dev_phonebridge_RnNoise_create(JNIEnv*, jclass) {
    return (jlong)rnnoise_create(nullptr);
}
JNIEXPORT void JNICALL Java_dev_phonebridge_RnNoise_destroy(JNIEnv*, jclass, jlong h) {
    rnnoise_destroy((DenoiseState*)h);
}
// 480 samples (10 ms @ 48 kHz), 16-bit mono, processed in place
JNIEXPORT void JNICALL Java_dev_phonebridge_RnNoise_process(JNIEnv* env, jclass, jlong h, jshortArray arr) {
    jshort* p = env->GetShortArrayElements(arr, nullptr);
    float f[480];
    for (int i = 0; i < 480; i++) f[i] = p[i];
    rnnoise_process_frame((DenoiseState*)h, f, f);
    for (int i = 0; i < 480; i++) {
        float v = f[i];
        p[i] = (jshort)(v > 32767.f ? 32767 : (v < -32768.f ? -32768 : v));
    }
    env->ReleaseShortArrayElements(arr, p, 0);
}
}
