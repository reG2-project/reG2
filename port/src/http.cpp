#include "http.hpp"
#include "naett.h"
#include <SDL3/SDL.h>
#if defined(SDL_PLATFORM_ANDROID)
#include <jni.h>
#endif

bool port_HttpInit()
{
#if defined(SDL_PLATFORM_ANDROID)
    // naett's Android client is Java's, reached through the app's VM.
    JavaVM* pVm = NULL;
    JNIEnv* pEnv = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    if (!pEnv || pEnv->GetJavaVM(&pVm) != JNI_OK || !pVm)
    {
        return false;
    }
    naettInit(pVm);
#else
    naettInit(NULL);
#endif
    return true;
}
