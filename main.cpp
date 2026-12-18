#include <mod/amlmod.h>
#include <mod/logger.h>
#include <mod/config.h>

#ifdef USE_INMEMORY_DEX
#include "mouse_dex.h"
#endif

#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <chrono>
#include <mutex>
#include <string>

MYMODCFG(net.midosxq.gtasa.pcexperience, GTASA PC Experience, 1.0.0, midosxq)
NEEDGAME(com.rockstargames.gtasa)

BEGIN_DEPLIST()
    ADD_DEPENDENCY_VER(net.rusjj.aml, 1.3)
END_DEPLIST()

// ============================================================================
// Minimal GTA SA structs (ABI-safe across armeabi-v7a & arm64-v8a)
// Verified against GTASA 2.00 32-bit CPad::UpdateMouse (0x3f83cd):
//   0x00 lmb, 0x01 rmb, 0x02 mmb, 0x03 wheelUp, 0x04 wheelDown,
//   0x05 bmx1, 0x06 bmx2, 0x07 pad, 0x08 Z, 0x0C X, 0x10 Y  (total 20 bytes)
// ============================================================================
struct CRGBA {
    uint8_t r, g, b, a;
};

struct CRect {
    float left, bottom, right, top;
};

struct CMouseControllerState {
    uint8_t lmb;
    uint8_t rmb;
    uint8_t mmb;
    uint8_t wheelUp;
    uint8_t wheelDown;
    uint8_t bmx1;
    uint8_t bmx2;
    uint8_t pad;
    float   Z;
    float   X;
    float   Y;
};
static_assert(sizeof(CMouseControllerState) == 20, "CMouseControllerState must be 20 bytes");

// ============================================================================
// File logger fallback
// ============================================================================
static FILE* g_LogFile = nullptr;
static void LogLine(const char* msg) {
    logger->Info("%s", msg);
    if (!g_LogFile) {
        g_LogFile = fopen("/sdcard/Android_unprotected/data/com.rockstargames.gtasa/GTASA_PCExperience.log", "a");
    }
    if (g_LogFile) {
        fprintf(g_LogFile, "%s\n", msg);
        fflush(g_LogFile);
    }
}

// ============================================================================
// Config entries (GTASA_PCExperience.ini)
// ============================================================================
static ConfigEntry* cfgEnablePCCheats       = nullptr;
static ConfigEntry* cfgDisableAndroidCheats = nullptr;
static ConfigEntry* cfgInstantHelpBoxes     = nullptr;
static ConfigEntry* cfgFlatMenuSystem       = nullptr;
static ConfigEntry* cfgEnableKeyboardMouse  = nullptr;
static ConfigEntry* cfgMouseSensX           = nullptr;
static ConfigEntry* cfgMouseSensY           = nullptr;
static ConfigEntry* cfgMouseDeltaScale      = nullptr;
static ConfigEntry* cfgInvertMouseY         = nullptr;
static ConfigEntry* cfgFixMouseSens         = nullptr;
static ConfigEntry* cfgForceLookFallback    = nullptr;
static ConfigEntry* cfgStreamMemoryMB       = nullptr;
static ConfigEntry* cfgFPSLimit             = nullptr;
static ConfigEntry* cfgCustomFOV            = nullptr;
static ConfigEntry* cfgDrawDistScale        = nullptr;
static ConfigEntry* cfgNoMotionBlur         = nullptr;
static ConfigEntry* cfgNoHeatHaze           = nullptr;
static ConfigEntry* cfgNoMoneyZeros         = nullptr;
static ConfigEntry* cfgWheelTurnBack        = nullptr;
static ConfigEntry* cfgCrouchAnyWeapon      = nullptr;
static ConfigEntry* cfgNoFlippedCarExplode  = nullptr;
static ConfigEntry* cfgHostileGangs         = nullptr;
static ConfigEntry* cfgSkipIntro            = nullptr;

// ============================================================================
// Game handles & symbol pointers
// ============================================================================
static uintptr_t g_GTASA  = 0;
static void*     g_hGTASA = nullptr;

static bool g_InMenuSystem      = false;
static bool g_InHelpText        = false;
static int  g_KeyLogCount       = 0;
static bool g_LoggedFirstLoop   = false;
static bool g_CursorLocked      = false;
static bool g_InPauseMenu       = false;
static bool g_IsAML14Plus       = false;
static bool g_AllowOrigCheat    = false;

static std::atomic<bool> g_PendingEscapeToggle{false};
static std::chrono::steady_clock::time_point g_LastEscTime{};

static void (*fnSetHelpMessage)(const char* text, uint16_t* quick, bool bQuickMessage, bool bPermanent, bool bAddToBrief, uint32_t maxFlag) = nullptr;
static void (*fnDrawSetFOV)(float fov, bool bForce) = nullptr;
static char (*fnKeyboardGetChar)(int osKey, int flags) = nullptr;
static void (*fnRsMouseSetVisibility)(int visible) = nullptr;
static void (*fnPsMouseSetVisibility)(int visible) = nullptr;

static uint32_t* pCheatHashKeys   = nullptr;
static void**    pCheatFunctions  = nullptr;
static uint8_t*  pCheatsActive    = nullptr;
static uint32_t* pStreamMemAvail  = nullptr;
static uint8_t*  pSpeedFX         = nullptr;
static uint8_t*  pHeatHazeFX      = nullptr;
static float*    pMouseAccelH     = nullptr;
static float*    pMouseAccelV     = nullptr;
static uint8_t*  pLockPointer     = nullptr;
static void*     pMobileMenu      = nullptr;
static CMouseControllerState* pNewMouseState    = nullptr;
static CMouseControllerState* pPCTempMouseState = nullptr;
static float*    pVecMouseDelta   = nullptr;
static float*    pVecLastMouse    = nullptr;

static void (*CCheat_AddToCheatString)(char ch) = nullptr;
static void (*MobileMenu_InitForPause)(void* self) = nullptr;
static void (*MobileMenu_Exit)(void* self) = nullptr;
static void (*fnMenuPauseGame)(bool pause) = nullptr;
static void (*fnBackPressed)() = nullptr;

// ============================================================================
// Nezuko-style Mouse & Key State (fed by modified NvEventQueueActivity JNI)
// ============================================================================
static std::mutex g_MouseMutex;
static float g_PendingDX      = 0.0f;
static float g_PendingDY      = 0.0f;
static float g_RawDX          = 0.0f;
static float g_RawDY          = 0.0f;
static float g_PendingWheel   = 0.0f;
static float g_CursorPosX     = 0.0f;
static float g_CursorPosY     = 0.0f;
static uint8_t g_MouseBtnDown[5] = {0}; // 0=LMB, 1=RMB, 2=MMB, 3=X1, 4=X2
static uint8_t g_KeyStates[512]  = {0};
static std::atomic<bool> g_IsPointerCaptured{false};

static bool  g_LoggedMouse    = false;
static float g_FrameDX        = 0.0f;
static float g_FrameDY        = 0.0f;
static bool  g_LmbDown        = false;
static bool  g_PrevLmbDown    = false;
static bool  g_RmbDown        = false;
static bool  g_PrevRmbDown    = false;
static bool  g_MmbDown        = false;

static std::mutex g_CheatMutex;
static std::string g_PendingCheatChars;

static void ResetAccumulatedMouseDelta() {
    std::lock_guard<std::mutex> lk(g_MouseMutex);
    g_PendingDX    = 0.0f;
    g_PendingDY    = 0.0f;
    g_RawDX        = 0.0f;
    g_RawDY        = 0.0f;
    g_PendingWheel = 0.0f;
}

static void RequestEscapeToggle() {
    auto now = std::chrono::steady_clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - g_LastEscTime).count();
    if (ms < 180) return;
    g_LastEscTime = now;
    g_PendingEscapeToggle.store(true);
}

// ============================================================================
// Direct JNI Exports matching libNezukoSA-MP.so signature
// Called straight from modified com.nvidia.devtech.NvEventQueueActivity
// ============================================================================
extern "C" {

JNIEXPORT void JNICALL
Java_com_nvidia_devtech_NvEventQueueActivity_mouseMoveEvent(JNIEnv*, jobject, jfloat dx, jfloat dy) {
    if (!g_IsPointerCaptured.load()) return;

    float scale = cfgMouseDeltaScale ? cfgMouseDeltaScale->GetFloat() : 0.25f;
    std::lock_guard<std::mutex> lk(g_MouseMutex);
    g_RawDX      = dx;
    g_RawDY      = dy;
    g_PendingDX += dx * scale;
    g_PendingDY += dy * scale;

    if (!g_LoggedMouse && (dx != 0.0f || dy != 0.0f)) {
        g_LoggedMouse = true;
        LogLine("Nezuko-style mouseMoveEvent active -> CPad::UpdateMouse post-hook.");
    }
}

JNIEXPORT void JNICALL
Java_com_nvidia_devtech_NvEventQueueActivity_updateCursorPos(JNIEnv*, jobject, jfloat x, jfloat y) {
    std::lock_guard<std::mutex> lk(g_MouseMutex);
    g_CursorPosX = x;
    g_CursorPosY = y;
}

JNIEXPORT void JNICALL
Java_com_nvidia_devtech_NvEventQueueActivity_mouseButtonEvent(JNIEnv*, jobject, jint button, jint action) {
    if (button < 0 || button >= 5) return;
    std::lock_guard<std::mutex> lk(g_MouseMutex);
    g_MouseBtnDown[button] = (action != 0) ? 1 : 0;
}

JNIEXPORT void JNICALL
Java_com_nvidia_devtech_NvEventQueueActivity_onCaptureStatusChanged(JNIEnv*, jobject, jboolean captured) {
    bool newState = (captured != JNI_FALSE);
    bool prevState = g_IsPointerCaptured.exchange(newState);

    // Match Nezuko: zero accumulated delta on false -> true transition to prevent camera snap
    if (newState && !prevState) {
        ResetAccumulatedMouseDelta();
        LogLine("Pointer capture acquired (delta reset).");
    } else if (!newState && prevState) {
        ResetAccumulatedMouseDelta();
        std::lock_guard<std::mutex> lk(g_MouseMutex);
        memset(g_MouseBtnDown, 0, sizeof(g_MouseBtnDown));
        LogLine("Pointer capture released.");
    }
    g_CursorLocked = newState;
}

JNIEXPORT void JNICALL
Java_com_nvidia_devtech_NvEventQueueActivity_onNativeKeyEvent(JNIEnv*, jobject, jint keyCode, jint action, jint metaState) {
    bool down = (action != 0);
    if (keyCode >= 0 && keyCode < 512) {
        g_KeyStates[keyCode] = down ? 1 : 0;
    }
    if (down && keyCode == 111) { // KEYCODE_ESCAPE
        RequestEscapeToggle();
    } else if (down && keyCode >= 29 && keyCode <= 54) { // A..Z
        char c = static_cast<char>('A' + (keyCode - 29));
        std::lock_guard<std::mutex> lk(g_CheatMutex);
        if (g_PendingCheatChars.size() < 64) {
            g_PendingCheatChars.push_back(c);
        }
    }
    (void)metaState;
}

} // extern "C"

// ============================================================================
// Windows GTA SA Cheat System (JAMCRC on reversed buffer)
// ============================================================================
static char g_CheatBuffer[32] = {0};

static uint32_t GTACRC32(const char* str, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        uint8_t c = static_cast<uint8_t>(std::toupper(static_cast<unsigned char>(str[i])));
        crc ^= c;
        for (int b = 0; b < 8; ++b) {
            if (crc & 1u) crc = (crc >> 1) ^ 0xEDB88320u;
            else          crc >>= 1;
        }
    }
    return crc; // JAMCRC
}

static void ShowPCCheatNotification(const char* msg) {
    if (fnSetHelpMessage) {
        fnSetHelpMessage(msg, nullptr, true, false, false, 0);
    }
}

static void ProcessPCCheatChar(char ch) {
    if (!cfgEnablePCCheats || !cfgEnablePCCheats->GetBool()) return;
    if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z'))) return;

    char upper = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    memmove(g_CheatBuffer + 1, g_CheatBuffer, 29);
    g_CheatBuffer[0] = upper;
    g_CheatBuffer[30] = '\0';

    if (!pCheatHashKeys) {
        if (CCheat_AddToCheatString) {
            g_AllowOrigCheat = true;
            CCheat_AddToCheatString(upper);
            g_AllowOrigCheat = false;
        }
        return;
    }

    for (int len = 4; len <= 20; ++len) {
        if (g_CheatBuffer[len - 1] == '\0') break;
        uint32_t h = GTACRC32(g_CheatBuffer, static_cast<size_t>(len));

        for (int idx = 0; idx < 111; ++idx) {
            if (pCheatHashKeys[idx] != 0 && pCheatHashKeys[idx] == h) {
                bool triggered = false;
                if (pCheatFunctions && pCheatFunctions[idx]) {
                    typedef void (*CheatFn)();
                    reinterpret_cast<CheatFn>(pCheatFunctions[idx])();
                    triggered = true;
                } else if (pCheatsActive) {
                    pCheatsActive[idx] = !pCheatsActive[idx];
                    triggered = true;
                }
                if (triggered) {
                    ShowPCCheatNotification("Cheat activated");
                    memset(g_CheatBuffer, 0, sizeof(g_CheatBuffer));
                    char buf[96];
                    snprintf(buf, sizeof(buf), "PC Cheat triggered: slot %d (hash 0x%08X)", idx, h);
                    LogLine(buf);
                    return;
                }
            }
        }
    }
}

static char KeyCodeToAscii(int keyCode, int flags) {
    char ch = 0;
    if (fnKeyboardGetChar) {
        ch = fnKeyboardGetChar(keyCode, flags);
    }
    if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z'))) {
        if (keyCode >= 29 && keyCode <= 54) {
            ch = static_cast<char>('A' + (keyCode - 29));
        } else if ((keyCode >= 'A' && keyCode <= 'Z') || (keyCode >= 'a' && keyCode <= 'z')) {
            ch = static_cast<char>(keyCode);
        }
    }
    return ch;
}

// ============================================================================
// Java pointer capture control (calls setPointerCapture(Z) on NvEventQueueActivity)
// Works on AML 1.3.0 via ActivityThread lookup without needing GetCurrentActivity()
// ============================================================================
static void LogAndClearJNIException(JNIEnv* env, const char* context) {
    if (!env || !env->ExceptionCheck()) return;
    jthrowable exc = env->ExceptionOccurred();
    env->ExceptionClear();
    if (exc) {
        jclass thrCls = env->FindClass("java/lang/Throwable");
        jmethodID toStr = thrCls ? env->GetMethodID(thrCls, "toString", "()Ljava/lang/String;") : nullptr;
        if (toStr) {
            jstring jmsg = static_cast<jstring>(env->CallObjectMethod(exc, toStr));
            if (jmsg) {
                const char* cmsg = env->GetStringUTFChars(jmsg, nullptr);
                if (cmsg) {
                    char buf[256];
                    snprintf(buf, sizeof(buf), "JNI (%s): %s", context, cmsg);
                    LogLine(buf);
                    env->ReleaseStringUTFChars(jmsg, cmsg);
                }
                env->DeleteLocalRef(jmsg);
            }
        }
        if (thrCls) env->DeleteLocalRef(thrCls);
        env->DeleteLocalRef(exc);
    }
}

static jobject FindForegroundActivityPureJNI(JNIEnv* env) {
    if (!env) return nullptr;

    jclass actBaseCls = env->FindClass("android/app/Activity");
    if (!actBaseCls) { LogAndClearJNIException(env, "FindClass Activity"); return nullptr; }

    jobject ctx = aml->GetCurrentContext();
    if (ctx && env->IsInstanceOf(ctx, actBaseCls)) {
        env->DeleteLocalRef(actBaseCls);
        return env->NewLocalRef(ctx);
    }

    jclass atCls = env->FindClass("android/app/ActivityThread");
    if (!atCls) { env->DeleteLocalRef(actBaseCls); LogAndClearJNIException(env, "FindClass ActivityThread"); return nullptr; }
    jmethodID curAt = env->GetStaticMethodID(atCls, "currentActivityThread", "()Landroid/app/ActivityThread;");
    if (!curAt) { env->DeleteLocalRef(atCls); env->DeleteLocalRef(actBaseCls); LogAndClearJNIException(env, "currentActivityThread mid"); return nullptr; }
    jobject at = env->CallStaticObjectMethod(atCls, curAt);
    if (!at || env->ExceptionCheck()) {
        LogAndClearJNIException(env, "currentActivityThread");
        env->DeleteLocalRef(atCls);
        env->DeleteLocalRef(actBaseCls);
        return nullptr;
    }

    jfieldID mActField = env->GetFieldID(atCls, "mActivities", "Landroid/util/ArrayMap;");
    env->DeleteLocalRef(atCls);
    if (!mActField || env->ExceptionCheck()) {
        LogAndClearJNIException(env, "mActivities");
        env->DeleteLocalRef(at);
        env->DeleteLocalRef(actBaseCls);
        return nullptr;
    }

    jobject map = env->GetObjectField(at, mActField);
    env->DeleteLocalRef(at);
    if (!map || env->ExceptionCheck()) {
        LogAndClearJNIException(env, "get mActivities");
        env->DeleteLocalRef(actBaseCls);
        return nullptr;
    }

    jclass mapCls = env->GetObjectClass(map);
    jmethodID sizeMid = env->GetMethodID(mapCls, "size", "()I");
    jmethodID valAtMid = env->GetMethodID(mapCls, "valueAt", "(I)Ljava/lang/Object;");
    env->DeleteLocalRef(mapCls);
    if (!sizeMid || !valAtMid) {
        env->DeleteLocalRef(map);
        env->DeleteLocalRef(actBaseCls);
        LogAndClearJNIException(env, "ArrayMap methods");
        return nullptr;
    }

    jobject foundAct = nullptr;
    jint n = env->CallIntMethod(map, sizeMid);
    for (jint i = 0; i < n; ++i) {
        jobject rec = env->CallObjectMethod(map, valAtMid, i);
        if (!rec || env->ExceptionCheck()) { LogAndClearJNIException(env, "valueAt"); continue; }
        jclass recCls = env->GetObjectClass(rec);
        jfieldID pausedFid = env->GetFieldID(recCls, "paused", "Z");
        jfieldID actFid = env->GetFieldID(recCls, "activity", "Landroid/app/Activity;");
        env->DeleteLocalRef(recCls);
        if (pausedFid && actFid) {
            jboolean paused = env->GetBooleanField(rec, pausedFid);
            jobject act = env->GetObjectField(rec, actFid);
            if (act && !paused) {
                foundAct = act;
                env->DeleteLocalRef(rec);
                break;
            }
            if (act && !foundAct) {
                foundAct = act;
            } else if (act) {
                env->DeleteLocalRef(act);
            }
        } else {
            LogAndClearJNIException(env, "ActivityClientRecord fields");
        }
        env->DeleteLocalRef(rec);
    }

    env->DeleteLocalRef(map);
    env->DeleteLocalRef(actBaseCls);
    return foundAct;
}

static jobject GetCurrentActivityCrossAML(JNIEnv* env, bool& outIsLocalRef) {
    outIsLocalRef = false;
    if (!env) return nullptr;
    if (g_IsAML14Plus) {
        jobject act = aml->GetCurrentActivity();
        if (act) return act;
    }
    jobject act = FindForegroundActivityPureJNI(env);
    if (act) outIsLocalRef = true;
    return act;
}


static std::atomic<bool> g_NativesRegistered{false};

static void EnsureNezukoNativesRegistered(JNIEnv* env, jobject act) {
    if (g_NativesRegistered.load() || !env || !act) return;
    jclass nvCls = env->FindClass("com/nvidia/devtech/NvEventQueueActivity");
    if (!nvCls) {
        env->ExceptionClear();
        nvCls = env->GetObjectClass(act);
    }
    if (!nvCls) return;

    static JNINativeMethod methods[] = {
        {"mouseMoveEvent",         "(FF)V",  reinterpret_cast<void*>(Java_com_nvidia_devtech_NvEventQueueActivity_mouseMoveEvent)},
        {"updateCursorPos",        "(FF)V",  reinterpret_cast<void*>(Java_com_nvidia_devtech_NvEventQueueActivity_updateCursorPos)},
        {"mouseButtonEvent",       "(II)V",  reinterpret_cast<void*>(Java_com_nvidia_devtech_NvEventQueueActivity_mouseButtonEvent)},
        {"onCaptureStatusChanged", "(Z)V",   reinterpret_cast<void*>(Java_com_nvidia_devtech_NvEventQueueActivity_onCaptureStatusChanged)},
        {"onNativeKeyEvent",       "(III)V", reinterpret_cast<void*>(Java_com_nvidia_devtech_NvEventQueueActivity_onNativeKeyEvent)},
    };
    if (env->RegisterNatives(nvCls, methods, 5) == 0) {
        g_NativesRegistered.store(true);
        LogLine("Registered Nezuko-style JNI natives on NvEventQueueActivity.");
    } else {
        LogAndClearJNIException(env, "RegisterNatives NvEventQueueActivity");
    }
    env->DeleteLocalRef(nvCls);
}

static void SetCursorCaptured(bool capture, bool force = false) {
    if (!force && g_CursorLocked == capture) return;
    if (capture && (!cfgEnableKeyboardMouse || !cfgEnableKeyboardMouse->GetBool())) return;

    if (capture != g_CursorLocked) {
        ResetAccumulatedMouseDelta();
    }
    g_CursorLocked = capture;
    g_IsPointerCaptured.store(capture);

    if (pLockPointer) *pLockPointer = capture ? 1 : 0;
    if (fnRsMouseSetVisibility) fnRsMouseSetVisibility(capture ? 0 : 1);
    if (fnPsMouseSetVisibility) fnPsMouseSetVisibility(capture ? 0 : 1);

    JNIEnv* env = aml->GetJNIEnvironment();
    bool isLocal = false;
    jobject act = GetCurrentActivityCrossAML(env, isLocal);
    if (env && act) {
        EnsureNezukoNativesRegistered(env, act);
        jclass actCls = env->GetObjectClass(act);
        jmethodID midSetCap = env->GetMethodID(actCls, "setPointerCapture", "(Z)V");
        if (midSetCap) {
            env->CallVoidMethod(act, midSetCap, capture ? JNI_TRUE : JNI_FALSE);
            if (env->ExceptionCheck()) {
                LogAndClearJNIException(env, "setPointerCapture");
            }
        } else {
            // Method not yet patched into APK smali
            env->ExceptionClear();
        }
        env->DeleteLocalRef(actCls);
        if (isLocal) env->DeleteLocalRef(act);
    }
}

static void ProcessPendingEscapeToggle() {
    if (!g_PendingEscapeToggle.exchange(false)) return;
    if (!g_InPauseMenu) {
        if (pMobileMenu && MobileMenu_InitForPause) {
            LogLine("ESC -> MobileMenu::InitForPause");
            g_InPauseMenu = true;
            SetCursorCaptured(false, true);
            MobileMenu_InitForPause(pMobileMenu);
        } else if (fnMenuPauseGame) {
            LogLine("ESC -> Menu_PauseGame(true)");
            g_InPauseMenu = true;
            SetCursorCaptured(false, true);
            fnMenuPauseGame(true);
        }
    } else {
        if (pMobileMenu && MobileMenu_Exit) {
            LogLine("ESC -> MobileMenu::Exit");
            MobileMenu_Exit(pMobileMenu);
            g_InPauseMenu = false;
            SetCursorCaptured(true, true);
        } else if (fnBackPressed) {
            LogLine("ESC -> BackPressed");
            fnBackPressed();
        } else if (fnMenuPauseGame) {
            fnMenuPauseGame(false);
        }
    }
}

// ============================================================================
// Hooks: Android MobileMenu (Pause) Detection + PC Cheats & Keyboard Input
// ============================================================================
void HookOf_MobileMenu_InitForPause(void* self) {
    g_InPauseMenu = true;
    SetCursorCaptured(false, true);
    MobileMenu_InitForPause(self);
}

DECL_HOOKv(MobileMenu_Update, void* self) {
    if (!g_InPauseMenu) {
        g_InPauseMenu = true;
        SetCursorCaptured(false, true);
    }
    ProcessPendingEscapeToggle();
    MobileMenu_Update(self);
}

void HookOf_MobileMenu_Exit(void* self) {
    MobileMenu_Exit(self);
    g_InPauseMenu = false;
    SetCursorCaptured(true, true);
}

DECL_HOOKv(MainMenuScreen_OnResume, void* self) {
    MainMenuScreen_OnResume(self);
    g_InPauseMenu = false;
    SetCursorCaptured(true, true);
}

void HookOf_CCheat_AddToCheatString(char ch) {
    if (g_AllowOrigCheat) {
        CCheat_AddToCheatString(ch);
        return;
    }
    if (cfgDisableAndroidCheats && cfgDisableAndroidCheats->GetBool()) {
        return;
    }
    CCheat_AddToCheatString(ch);
}

DECL_HOOKv(CCheat_DoCheats) {
    if (!g_LoggedFirstLoop) {
        g_LoggedFirstLoop = true;
        LogLine("Game loop active (CCheat::DoCheats reached).");
        SetCursorCaptured(true, true);
    }
    if (g_InPauseMenu) {
        g_InPauseMenu = false;
        SetCursorCaptured(true, true);
    }
    ProcessPendingEscapeToggle();
    {
        std::string pending;
        {
            std::lock_guard<std::mutex> lk(g_CheatMutex);
            if (!g_PendingCheatChars.empty()) {
                pending.swap(g_PendingCheatChars);
            }
        }
        for (char c : pending) {
            ProcessPCCheatChar(c);
        }
    }
    if (!g_InPauseMenu && !g_CursorLocked) {
        SetCursorCaptured(true, true);
    }
    CCheat_DoCheats();
}

// Physical keyboard hook: AND_KeyboardEvent(bool down, int osKeyCode, int flags, bool repeat)
DECL_HOOKv(AND_KeyboardEvent, bool down, int keyCode, int flags, bool repeat) {
    AND_KeyboardEvent(down, keyCode, flags, repeat);
    if (down && !repeat) {
        char ch = KeyCodeToAscii(keyCode, flags);
        if (g_KeyLogCount < 80) {
            g_KeyLogCount++;
            char buf[96];
            snprintf(buf, sizeof(buf), "AND_KeyboardEvent: key=%d flags=%d ch=%c", keyCode, flags, ch ? ch : '?');
            LogLine(buf);
        }
        if (keyCode == 111) {
            RequestEscapeToggle();
        } else if (ch) {
            ProcessPCCheatChar(ch);
        }
    }
}

// ============================================================================
// Hooks: Instant Help Boxes & Flat CMenuSystem
// ============================================================================
DECL_HOOKv(CHud_SetHelpMessage, const char* text, uint16_t* quick, bool bQuickMessage, bool bPermanent, bool bAddToBrief, uint32_t maxFlag) {
    if (cfgInstantHelpBoxes && cfgInstantHelpBoxes->GetBool()) {
        bQuickMessage = true;
    }
    CHud_SetHelpMessage(text, quick, bQuickMessage, bPermanent, bAddToBrief, maxFlag);
}

DECL_HOOKv(CHud_DrawHelpText) {
    g_InHelpText = (cfgInstantHelpBoxes && cfgInstantHelpBoxes->GetBool());
    CHud_DrawHelpText();
    g_InHelpText = false;
}

DECL_HOOKv(CMenuSystem_DisplayStandardMenu, uint8_t panelId, uint8_t bBrightFont) {
    g_InMenuSystem = (cfgFlatMenuSystem && cfgFlatMenuSystem->GetBool());
    CMenuSystem_DisplayStandardMenu(panelId, bBrightFont);
    g_InMenuSystem = false;
}

DECL_HOOKv(CMenuSystem_DisplayGridMenu, uint8_t panelId, uint8_t bBrightFont) {
    g_InMenuSystem = (cfgFlatMenuSystem && cfgFlatMenuSystem->GetBool());
    CMenuSystem_DisplayGridMenu(panelId, bBrightFont);
    g_InMenuSystem = false;
}

DECL_HOOKv(CSprite2d_DrawRectGrad, const CRect& rect, const CRGBA& c1, const CRGBA& c2, const CRGBA& c3, const CRGBA& c4) {
    if (g_InMenuSystem) {
        CRGBA flat = c1;
        CSprite2d_DrawRectGrad(rect, flat, flat, flat, flat);
        return;
    }
    if (g_InHelpText && c1.a > 0) {
        CRGBA s1 = c1, s2 = c2, s3 = c3, s4 = c4;
        s1.a = 210; s2.a = 210; s3.a = 210; s4.a = 210;
        CSprite2d_DrawRectGrad(rect, s1, s2, s3, s4);
        return;
    }
    CSprite2d_DrawRectGrad(rect, c1, c2, c3, c4);
}

DECL_HOOKv(CSprite2d_DrawRectXLU, const CRect& rect, const CRGBA& c1, const CRGBA& c2, const CRGBA& c3, const CRGBA& c4) {
    if (g_InMenuSystem) {
        CRGBA flat = c1;
        CSprite2d_DrawRectXLU(rect, flat, flat, flat, flat);
        return;
    }
    if (g_InHelpText && c1.a > 0) {
        CRGBA s1 = c1, s2 = c2, s3 = c3, s4 = c4;
        s1.a = 210; s2.a = 210; s3.a = 210; s4.a = 210;
        CSprite2d_DrawRectXLU(rect, s1, s2, s3, s4);
        return;
    }
    CSprite2d_DrawRectXLU(rect, c1, c2, c3, c4);
}

// ============================================================================
// Hooks: Nezuko-style CPad::UpdateMouse (POST-CALL override fixes RMB/LMB bug!)
// ============================================================================
DECL_HOOKv(CPad_UpdateMouse, void* self) {
    if (cfgEnableKeyboardMouse && !cfgEnableKeyboardMouse->GetBool()) {
        g_FrameDX = 0.0f;
        g_FrameDY = 0.0f;
        g_LmbDown = false;
        g_RmbDown = false;
        g_MmbDown = false;
        CPad_UpdateMouse(self);
        return;
    }

    float sx = cfgMouseSensX ? cfgMouseSensX->GetFloat() : 1.0f;
    float sy = cfgMouseSensY ? cfgMouseSensY->GetFloat() : 1.0f;
    if (pMouseAccelH && pMouseAccelV) {
        float base = 0.0025f;
        *pMouseAccelH = base * sx;
        *pMouseAccelV = (cfgFixMouseSens && cfgFixMouseSens->GetBool())
                            ? (base * sy)
                            : (base * 0.6f * sy);
    }

    // 1. Match Nezuko: zero CPad::vecMouseDelta BEFORE calling original UpdateMouse
    //    so stale OS/touch delta doesn't contaminate our frame.
    if (pVecMouseDelta) {
        pVecMouseDelta[0] = 0.0f;
        pVecMouseDelta[1] = 0.0f;
    }

    // 2. Call original CPad::UpdateMouse (this shifts New -> Old and overwrites Temp/New from OS)
    CPad_UpdateMouse(self);

    // 3. Drain our accumulated JNI mouse delta and button state
    float dx = 0.0f, dy = 0.0f, wheel = 0.0f;
    uint8_t lmb = 0, rmb = 0, mmb = 0;
    {
        std::lock_guard<std::mutex> lk(g_MouseMutex);
        dx    = g_PendingDX;    g_PendingDX    = 0.0f;
        dy    = g_PendingDY;    g_PendingDY    = 0.0f;
        wheel = g_PendingWheel; g_PendingWheel = 0.0f;
        lmb   = g_MouseBtnDown[0];
        rmb   = g_MouseBtnDown[1];
        mmb   = g_MouseBtnDown[2];
    }

    if (cfgInvertMouseY && cfgInvertMouseY->GetBool()) {
        dy = -dy;
    }

    // 4. Suppress game mouse input when paused or cursor is released
    if (g_InPauseMenu || !g_IsPointerCaptured.load()) {
        g_FrameDX = 0.0f;
        g_FrameDY = 0.0f;
        g_PrevLmbDown = g_LmbDown; g_LmbDown = false;
        g_PrevRmbDown = g_RmbDown; g_RmbDown = false;
        g_MmbDown = false;
        if (pNewMouseState) {
            pNewMouseState->lmb = 0;
            pNewMouseState->rmb = 0;
            pNewMouseState->mmb = 0;
            pNewMouseState->X   = 0.0f;
            pNewMouseState->Y   = 0.0f;
            pNewMouseState->Z   = 0.0f;
        }
        return;
    }

    g_FrameDX = dx * sx;
    g_FrameDY = dy * sy;
    g_PrevLmbDown = g_LmbDown; g_LmbDown = (lmb != 0);
    g_PrevRmbDown = g_RmbDown; g_RmbDown = (rmb != 0);
    g_MmbDown = (mmb != 0);

    // 5. POST-CALL OVERRIDE: write directly into CPad::NewMouseControllerState (0x959af4)
    //    This completely bypasses the GTA SA Android quirk that ORs button 0 & 1 into lmb!
    if (pNewMouseState) {
        pNewMouseState->lmb = lmb;
        pNewMouseState->rmb = rmb;
        pNewMouseState->mmb = mmb;
        pNewMouseState->X   = g_FrameDX;
        pNewMouseState->Y   = g_FrameDY;
        pNewMouseState->Z   = wheel;
    }
}

static inline int16_t ClampLookDelta(int32_t v) {
    if (v > 4096) return 4096;
    if (v < -4096) return -4096;
    return static_cast<int16_t>(v);
}

// Optional fallback only (disabled by default to prevent double-counting delta)
DECL_HOOK(int16_t, CPad_LookAroundLeftRight, void* self) {
    int16_t orig = CPad_LookAroundLeftRight(self);
    if (cfgForceLookFallback && cfgForceLookFallback->GetBool() &&
        !g_InPauseMenu && g_IsPointerCaptured.load() && g_FrameDX != 0.0f) {
        return ClampLookDelta(static_cast<int32_t>(orig) + static_cast<int32_t>(g_FrameDX * 4.0f));
    }
    return orig;
}

DECL_HOOK(int16_t, CPad_LookAroundUpDown, void* self) {
    int16_t orig = CPad_LookAroundUpDown(self);
    if (cfgForceLookFallback && cfgForceLookFallback->GetBool() &&
        !g_InPauseMenu && g_IsPointerCaptured.load() && g_FrameDY != 0.0f) {
        return ClampLookDelta(static_cast<int32_t>(orig) + static_cast<int32_t>(g_FrameDY * 4.0f));
    }
    return orig;
}

DECL_HOOK(int16_t, CPad_AimWeaponLeftRight, void* self, void* ped, bool* b1) {
    int16_t orig = CPad_AimWeaponLeftRight(self, ped, b1);
    if (cfgForceLookFallback && cfgForceLookFallback->GetBool() &&
        !g_InPauseMenu && g_IsPointerCaptured.load() && g_FrameDX != 0.0f) {
        return ClampLookDelta(static_cast<int32_t>(orig) + static_cast<int32_t>(g_FrameDX * 4.0f));
    }
    return orig;
}

DECL_HOOK(int16_t, CPad_AimWeaponUpDown, void* self, void* ped, bool* b1) {
    int16_t orig = CPad_AimWeaponUpDown(self, ped, b1);
    if (cfgForceLookFallback && cfgForceLookFallback->GetBool() &&
        !g_InPauseMenu && g_IsPointerCaptured.load() && g_FrameDY != 0.0f) {
        return ClampLookDelta(static_cast<int32_t>(orig) + static_cast<int32_t>(g_FrameDY * 4.0f));
    }
    return orig;
}

DECL_HOOKb(CTouchInterface_IsTouched, int widgetId, void* pos, int unk) {
    if (!g_InPauseMenu && g_IsPointerCaptured.load() && cfgEnableKeyboardMouse && cfgEnableKeyboardMouse->GetBool()) {
        if (widgetId == 1 && g_LmbDown) return true;
        if ((widgetId == 0x13 || widgetId == 0x16) && g_RmbDown) return true;
    }
    return CTouchInterface_IsTouched(widgetId, pos, unk);
}

DECL_HOOKv(CPostEffects_SpeedFX, float speed) {
    if (cfgNoMotionBlur && cfgNoMotionBlur->GetBool()) return;
    CPostEffects_SpeedFX(speed);
}

DECL_HOOKv(CPostEffects_HeatHazeFX, float fIntensity, bool bForce) {
    if (cfgNoHeatHaze && cfgNoHeatHaze->GetBool()) return;
    CPostEffects_HeatHazeFX(fIntensity, bForce);
}

DECL_HOOKv(CDraw_SetFOV, float fov, bool bForce) {
    if (cfgCustomFOV) {
        float custom = cfgCustomFOV->GetFloat();
        if (custom >= 45.0f && custom <= 110.0f && fov == 70.0f) {
            fov = custom;
        }
    }
    CDraw_SetFOV(fov, bForce);
}

// ============================================================================
// Safe helper to hook by symbol name across 32-bit & 64-bit
// ============================================================================
template <typename T>
static void TryHookSym(const char* symName, T* hookFn, T** origFn) {
    uintptr_t addr = aml->GetSym(g_hGTASA, symName);
    if (addr) {
        aml->Hook(reinterpret_cast<void*>(addr), reinterpret_cast<void*>(hookFn), reinterpret_cast<void**>(origFn));
        char buf[160];
        snprintf(buf, sizeof(buf), "Hooked: %s", symName);
        LogLine(buf);
    } else {
        char buf[160];
        snprintf(buf, sizeof(buf), "Symbol not found (skipped): %s", symName);
        LogLine(buf);
    }
}

static void ApplyMixSetsMemoryTweaks() {
    if (pStreamMemAvail && cfgStreamMemoryMB && cfgStreamMemoryMB->GetInt() > 0) {
        int mb = std::clamp(cfgStreamMemoryMB->GetInt(), 64, 2048);
        *pStreamMemAvail = static_cast<uint32_t>(mb) * 1024u * 1024u;
    }
    if (pSpeedFX && cfgNoMotionBlur && cfgNoMotionBlur->GetBool()) {
        *pSpeedFX = 0;
    }
    if (pHeatHazeFX && cfgNoHeatHaze && cfgNoHeatHaze->GetBool()) {
        *pHeatHazeFX = 0;
    }
}

// ============================================================================
// AML Entry Point
// ============================================================================
extern "C" void OnModLoad() {
    logger->SetTag("GTASA_PCExperience");
    LogLine("=== GTASA PC Experience OnModLoad ===");
    LogLine(sizeof(void*) == 4 ? "ABI: 32-bit (armeabi-v7a)" : "ABI: 64-bit (arm64-v8a)");

    g_IsAML14Plus = aml->HasModOfBiggerVersion("net.rusjj.aml", "1.3.9");
    LogLine(g_IsAML14Plus
        ? "AML 1.4.0+ detected."
        : "AML 1.3.x detected: using Nezuko-style JNI exports.");

    cfgEnablePCCheats       = cfg->Bind("EnablePCCheats",       true,   "PCCheats");
    cfgDisableAndroidCheats = cfg->Bind("DisableAndroidCheats", true,   "PCCheats");
    cfgInstantHelpBoxes     = cfg->Bind("InstantHelpBoxes",     true,   "HUD");
    cfgFlatMenuSystem       = cfg->Bind("FlatMenuSystem",       true,   "HUD");
    cfgNoMoneyZeros         = cfg->Bind("NoMoneyZeros",         true,   "HUD");
    cfgEnableKeyboardMouse  = cfg->Bind("EnableKeyboardMouse",  true,   "Input");
    cfgMouseSensX           = cfg->Bind("MouseSensX",           1.0f,   "Input");
    cfgMouseSensY           = cfg->Bind("MouseSensY",           1.0f,   "Input");
    cfgMouseDeltaScale      = cfg->Bind("MouseDeltaScale",      0.25f,  "Input");
    cfgInvertMouseY         = cfg->Bind("InvertMouseY",         false,  "Input");
    cfgFixMouseSens         = cfg->Bind("FixMouseSensibility",  true,   "Input");
    cfgForceLookFallback    = cfg->Bind("ForceLookFallback",    false,  "Input");
    cfgStreamMemoryMB       = cfg->Bind("StreamMemoryMB",       0,      "MixSets");
    cfgFPSLimit             = cfg->Bind("FPSLimit",             60,     "MixSets");
    cfgCustomFOV            = cfg->Bind("CustomFOV",            70.0f,  "MixSets");
    cfgDrawDistScale        = cfg->Bind("DrawDistanceScale",    1.25f,  "MixSets");
    cfgNoMotionBlur         = cfg->Bind("NoMotionBlur",         true,   "MixSets");
    cfgNoHeatHaze           = cfg->Bind("NoHeatHaze",           true,   "MixSets");
    cfgWheelTurnBack        = cfg->Bind("WheelTurnBack",        true,   "MixSets");
    cfgCrouchAnyWeapon      = cfg->Bind("CrouchWithAnyWeapon",  true,   "MixSets");
    cfgNoFlippedCarExplode  = cfg->Bind("NoFlippedCarExplosion",true,   "MixSets");
    cfgHostileGangs         = cfg->Bind("HostileGangs",         true,   "MixSets");
    cfgSkipIntro            = cfg->Bind("SkipIntro",            true,   "MixSets");
    cfg->Save();

    g_GTASA  = aml->GetLib("libGTASA.so");
    g_hGTASA = aml->GetLibHandle("libGTASA.so");
    if (!g_GTASA || !g_hGTASA) {
        LogLine("ERROR: libGTASA.so not loaded!");
        return;
    }

    SETSYM_TO(fnSetHelpMessage,       g_hGTASA, "_ZN4CHud14SetHelpMessageEPKcPtbbbj");
    SETSYM_TO(fnDrawSetFOV,           g_hGTASA, "_ZN5CDraw6SetFOVEfb");
    SETSYM_TO(fnKeyboardGetChar,      g_hGTASA, "_Z19AND_KeyboardGetChar13OSKeyboardKeyi");
    SETSYM_TO(fnRsMouseSetVisibility, g_hGTASA, "_Z20RsMouseSetVisibilityi");
    SETSYM_TO(fnPsMouseSetVisibility, g_hGTASA, "_Z20psMouseSetVisibilityi");
    SETSYM_TO(fnMenuPauseGame,        g_hGTASA, "_Z14Menu_PauseGameb");
    SETSYM_TO(fnBackPressed,          g_hGTASA, "_Z11BackPressedv");

    pCheatHashKeys    = reinterpret_cast<uint32_t*>(aml->GetSym(g_hGTASA, "_ZN6CCheat16m_aCheatHashKeysE"));
    pCheatFunctions   = reinterpret_cast<void**>   (aml->GetSym(g_hGTASA, "_ZN6CCheat17m_aCheatFunctionsE"));
    pCheatsActive     = reinterpret_cast<uint8_t*> (aml->GetSym(g_hGTASA, "_ZN6CCheat15m_aCheatsActiveE"));
    pStreamMemAvail   = reinterpret_cast<uint32_t*>(aml->GetSym(g_hGTASA, "_ZN10CStreaming18ms_memoryAvailableE"));
    pSpeedFX          = reinterpret_cast<uint8_t*> (aml->GetSym(g_hGTASA, "_ZN12CPostEffects10m_bSpeedFXE"));
    pHeatHazeFX       = reinterpret_cast<uint8_t*> (aml->GetSym(g_hGTASA, "_ZN12CPostEffects13m_bHeatHazeFXE"));
    pMouseAccelH      = reinterpret_cast<float*>   (aml->GetSym(g_hGTASA, "_ZN7CCamera20m_fMouseAccelHorzntlE"));
    pMouseAccelV      = reinterpret_cast<float*>   (aml->GetSym(g_hGTASA, "_ZN7CCamera21m_fMouseAccelVerticalE"));
    pLockPointer      = reinterpret_cast<uint8_t*> (aml->GetSym(g_hGTASA, "lockPointer"));
    pMobileMenu       = reinterpret_cast<void*>    (aml->GetSym(g_hGTASA, "gMobileMenu"));
    pNewMouseState    = reinterpret_cast<CMouseControllerState*>(aml->GetSym(g_hGTASA, "_ZN4CPad23NewMouseControllerStateE"));
    pPCTempMouseState = reinterpret_cast<CMouseControllerState*>(aml->GetSym(g_hGTASA, "_ZN4CPad26PCTempMouseControllerStateE"));
    pVecMouseDelta    = reinterpret_cast<float*>   (aml->GetSym(g_hGTASA, "_ZN4CPad13vecMouseDeltaE"));
    pVecLastMouse     = reinterpret_cast<float*>   (aml->GetSym(g_hGTASA, "_ZN4CPad12vecLastMouseE"));

    char ptrBuf[160];
    snprintf(ptrBuf, sizeof(ptrBuf), "Ptrs: hashes=%d funcs=%d active=%d mouse=%d vecDelta=%d menu=%d",
             pCheatHashKeys != nullptr, pCheatFunctions != nullptr,
             pCheatsActive != nullptr, pNewMouseState != nullptr,
             pVecMouseDelta != nullptr, pMobileMenu != nullptr);
    LogLine(ptrBuf);

    // Hook MobileMenu (Pause), PC Cheats & Keyboard
    TryHookSym("_ZN10MobileMenu12InitForPauseEv", HookOf_MobileMenu_InitForPause, &MobileMenu_InitForPause);
    TryHookSym("_ZN10MobileMenu6UpdateEv",       HookOf_MobileMenu_Update,       &MobileMenu_Update);
    TryHookSym("_ZN10MobileMenu4ExitEv",         HookOf_MobileMenu_Exit,         &MobileMenu_Exit);
    TryHookSym("_ZN14MainMenuScreen8OnResumeEv", HookOf_MainMenuScreen_OnResume, &MainMenuScreen_OnResume);
    TryHookSym("_ZN6CCheat16AddToCheatStringEc", HookOf_CCheat_AddToCheatString, &CCheat_AddToCheatString);
    TryHookSym("_ZN6CCheat8DoCheatsEv",        HookOf_CCheat_DoCheats,        &CCheat_DoCheats);
    TryHookSym("_Z17AND_KeyboardEventbiib",     HookOf_AND_KeyboardEvent,      &AND_KeyboardEvent);

    // Hook Instant Help Boxes & Flat CMenuSystem
    TryHookSym("_ZN4CHud14SetHelpMessageEPKcPtbbbj",                HookOf_CHud_SetHelpMessage,             &CHud_SetHelpMessage);
    TryHookSym("_ZN4CHud12DrawHelpTextEv",                           HookOf_CHud_DrawHelpText,               &CHud_DrawHelpText);
    TryHookSym("_ZN11CMenuSystem19DisplayStandardMenuEhh",           HookOf_CMenuSystem_DisplayStandardMenu, &CMenuSystem_DisplayStandardMenu);
    TryHookSym("_ZN11CMenuSystem15DisplayGridMenuEhh",               HookOf_CMenuSystem_DisplayGridMenu,     &CMenuSystem_DisplayGridMenu);
    TryHookSym("_ZN9CSprite2d8DrawRectERK5CRectRK5CRGBAS5_S5_S5_",   HookOf_CSprite2d_DrawRectGrad,          &CSprite2d_DrawRectGrad);
    TryHookSym("_ZN9CSprite2d11DrawRectXLUERK5CRectRK5CRGBAS5_S5_S5_",HookOf_CSprite2d_DrawRectXLU,          &CSprite2d_DrawRectXLU);

    // Hook Mouse & MixSets
    TryHookSym("_ZN4CPad11UpdateMouseEv",            HookOf_CPad_UpdateMouse,         &CPad_UpdateMouse);
    TryHookSym("_ZN4CPad19LookAroundLeftRightEv",    HookOf_CPad_LookAroundLeftRight, &CPad_LookAroundLeftRight);
    TryHookSym("_ZN4CPad16LookAroundUpDownEv",       HookOf_CPad_LookAroundUpDown,    &CPad_LookAroundUpDown);
    TryHookSym("_ZN4CPad18AimWeaponLeftRightEP4CPedPb", HookOf_CPad_AimWeaponLeftRight, &CPad_AimWeaponLeftRight);
    TryHookSym("_ZN4CPad15AimWeaponUpDownEP4CPedPb", HookOf_CPad_AimWeaponUpDown,     &CPad_AimWeaponUpDown);
    TryHookSym("_ZN15CTouchInterface9IsTouchedENS_9WidgetIDsEP9CVector2Di", HookOf_CTouchInterface_IsTouched, &CTouchInterface_IsTouched);
    TryHookSym("_ZN12CPostEffects7SpeedFXEf",    HookOf_CPostEffects_SpeedFX,   &CPostEffects_SpeedFX);
    TryHookSym("_ZN12CPostEffects10HeatHazeFXEfb",HookOf_CPostEffects_HeatHazeFX,&CPostEffects_HeatHazeFX);
    TryHookSym("_ZN5CDraw6SetFOVEfb",            HookOf_CDraw_SetFOV,           &CDraw_SetFOV);

    ApplyMixSetsMemoryTweaks();
    LogLine("GTASA PC Experience loaded successfully.");
}