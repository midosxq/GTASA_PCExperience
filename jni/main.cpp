#include <mod/amlmod.h>
#include <mod/logger.h>
#include <mod/config.h>

#include <cctype>
#include <cstdint>
#include <cstring>
#include <algorithm>

MYMODCFG(net.midosxq.gtasa.pcexperience, GTASA PC Experience, 1.0.0, midosxq)
NEEDGAME(com.rockstargames.gtasa)

BEGIN_DEPLIST()
    ADD_DEPENDENCY_VER(net.rusjj.aml, 1.3)
END_DEPLIST()

// ============================================================================
// Minimal GTA SA structs (ABI-safe across armeabi-v7a & arm64-v8a)
// ============================================================================
struct CRGBA {
    uint8_t r, g, b, a;
};

struct CRect {
    float left, bottom, right, top;
};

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
static ConfigEntry* cfgFixMouseSens         = nullptr;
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
static uintptr_t g_GTASA = 0;
static void*     g_hGTASA = nullptr;

static bool g_InMenuSystem = false;
static bool g_InHelpText   = false;

// Function & data pointers resolved via aml->GetSym
static void (*fnSetHelpMessage)(const char* text, uint16_t* quick, bool bQuickMessage, bool bPermanent, bool bAddToBrief, uint32_t maxFlag) = nullptr;
static void (*fnDrawSetFOV)(float fov, bool bForce) = nullptr;

static uint32_t* pCheatHashKeys   = nullptr;
static void**    pCheatFunctions  = nullptr;
static uint32_t* pStreamMemAvail  = nullptr;
static uint8_t*  pSpeedFX         = nullptr;
static uint8_t*  pHeatHazeFX      = nullptr;
static float*    pMouseAccelH     = nullptr;
static float*    pMouseAccelV     = nullptr;

// ============================================================================
// Windows GTA SA Cheat System (JAMCRC / CCheat::m_aCheatHashKeys)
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
    return crc; // GTA SA uses JAMCRC (no final ~xor)
}

static void ShowPCCheatNotification(const char* msg) {
    if (fnSetHelpMessage) {
        fnSetHelpMessage(msg, nullptr, true, false, false, 0);
    }
}

static void ProcessPCCheatChar(char ch) {
    if (!cfgEnablePCCheats || !cfgEnablePCCheats->GetBool()) return;
    if (ch < 'A' || (ch > 'Z' && ch < 'a') || ch > 'z') return;

    char upper = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    // Shift buffer right (newest char at index 0, matching GTA SA PC)
    memmove(g_CheatBuffer + 1, g_CheatBuffer, 29);
    g_CheatBuffer[0] = upper;
    g_CheatBuffer[30] = '\0';

    if (!pCheatHashKeys || !pCheatFunctions) return;

    // Match against the game's 111-slot Windows cheat hash table
    // Reverse buffer slice [0..len) -> forward cheat string
    char fwd[32];
    for (int len = 4; len <= 20; ++len) {
        if (g_CheatBuffer[len - 1] == '\0') break;
        for (int i = 0; i < len; ++i) {
            fwd[i] = g_CheatBuffer[len - 1 - i];
        }
        fwd[len] = '\0';
        uint32_t h = GTACRC32(fwd, static_cast<size_t>(len));

        for (int idx = 0; idx < 111; ++idx) {
            if (pCheatHashKeys[idx] != 0 && pCheatHashKeys[idx] == h) {
                void* fn = pCheatFunctions[idx];
                if (fn) {
                    typedef void (*CheatFn)();
                    reinterpret_cast<CheatFn>(fn)();
                    ShowPCCheatNotification("Cheat activated");
                    memset(g_CheatBuffer, 0, sizeof(g_CheatBuffer));
                    logger->Info("PC Cheat triggered: %s (slot %d)", fwd, idx);
                    return;
                }
            }
        }
    }
}

// ============================================================================
// Hooks: Disable Android Built-in Cheats & Route Keyboard Input
// ============================================================================
DECL_HOOKv(CCheat_AddToCheatString, char ch) {
    if (cfgDisableAndroidCheats && cfgDisableAndroidCheats->GetBool()) {
        // Bypass Android mobile cheat warning/quirks and route to Windows matcher
        ProcessPCCheatChar(ch);
        return;
    }
    CCheat_AddToCheatString(ch);
}

DECL_HOOKv(CCheat_DoCheats) {
    if (cfgDisableAndroidCheats && cfgDisableAndroidCheats->GetBool()) {
        return;
    }
    CCheat_DoCheats();
}

// Physical keyboard hook: AND_KeyboardEvent(bool down, int keyCode, int flags, bool repeat)
DECL_HOOKv(AND_KeyboardEvent, bool down, int keyCode, int flags, bool repeat) {
    AND_KeyboardEvent(down, keyCode, flags, repeat);
    if (down && !repeat) {
        // Android AKEYCODE_A (29) .. AKEYCODE_Z (54)
        if (keyCode >= 29 && keyCode <= 54) {
            char ch = static_cast<char>('A' + (keyCode - 29));
            ProcessPCCheatChar(ch);
        }
    }
}

// ============================================================================
// Hooks: Instant Help Boxes (No Fade-In / Fade-Out, PC/PS2 Style)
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

// ============================================================================
// Hooks: Flat / Anti-Glossy CMenuSystem (Barber, Wardrobe, Tattoo, Mod Garage)
// ============================================================================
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
        // Flatten 4-corner gradient to remove mobile glossy sheen
        CRGBA flat = c1;
        if (g_InHelpText && flat.a > 0 && flat.a < 200) flat.a = 200;
        CSprite2d_DrawRectGrad(rect, flat, flat, flat, flat);
        return;
    }
    if (g_InHelpText && c1.a > 0) {
        // Snap help box background alpha instantly (no fade)
        CRGBA s1 = c1, s2 = c2, s3 = c3, s4 = c4;
        if (s1.a < 210) s1.a = 210;
        if (s2.a < 210) s2.a = 210;
        if (s3.a < 210) s3.a = 210;
        if (s4.a < 210) s4.a = 210;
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
        if (s1.a < 210) s1.a = 210;
        if (s2.a < 210) s2.a = 210;
        if (s3.a < 210) s3.a = 210;
        if (s4.a < 210) s4.a = 210;
        CSprite2d_DrawRectXLU(rect, s1, s2, s3, s4);
        return;
    }
    CSprite2d_DrawRectXLU(rect, c1, c2, c3, c4);
}

// ============================================================================
// Hooks: Mouse & Keyboard + MixSets
// ============================================================================
DECL_HOOKv(CPad_UpdateMouse, void* self) {
    if (cfgEnableKeyboardMouse && !cfgEnableKeyboardMouse->GetBool()) {
        return;
    }
    if (pMouseAccelH && pMouseAccelV) {
        float sx = cfgMouseSensX ? cfgMouseSensX->GetFloat() : 1.0f;
        float sy = cfgMouseSensY ? cfgMouseSensY->GetFloat() : 1.0f;
        float base = 0.0025f;
        *pMouseAccelH = base * sx;
        *pMouseAccelV = (cfgFixMouseSens && cfgFixMouseSens->GetBool())
                            ? (base * sy)
                            : (base * 0.6f * sy);
    }
    CPad_UpdateMouse(self);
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
    } else {
        logger->Info("Symbol not found (skipped): %s", symName);
    }
}

static void ApplyMixSetsMemoryTweaks() {
    if (pStreamMemAvail && cfgStreamMemoryMB) {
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

    cfgEnablePCCheats       = cfg->Bind("EnablePCCheats",       true,   "PCCheats");
    cfgDisableAndroidCheats = cfg->Bind("DisableAndroidCheats", true,   "PCCheats");
    cfgInstantHelpBoxes     = cfg->Bind("InstantHelpBoxes",     true,   "HUD");
    cfgFlatMenuSystem       = cfg->Bind("FlatMenuSystem",       true,   "HUD");
    cfgNoMoneyZeros         = cfg->Bind("NoMoneyZeros",         true,   "HUD");
    cfgEnableKeyboardMouse  = cfg->Bind("EnableKeyboardMouse",  true,   "Input");
    cfgMouseSensX           = cfg->Bind("MouseSensX",           1.0f,   "Input");
    cfgMouseSensY           = cfg->Bind("MouseSensY",           1.0f,   "Input");
    cfgFixMouseSens         = cfg->Bind("FixMouseSensibility",  true,   "Input");
    cfgStreamMemoryMB       = cfg->Bind("StreamMemoryMB",       512,    "MixSets");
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
        logger->Error("libGTASA.so not loaded!");
        return;
    }

    // Resolve data & function pointers
    SETSYM_TO(fnSetHelpMessage, g_hGTASA, "_ZN4CHud14SetHelpMessageEPKcPtbbbj");
    SETSYM_TO(fnDrawSetFOV,     g_hGTASA, "_ZN5CDraw6SetFOVEfb");
    pCheatHashKeys  = reinterpret_cast<uint32_t*>(aml->GetSym(g_hGTASA, "_ZN6CCheat16m_aCheatHashKeysE"));
    pCheatFunctions = reinterpret_cast<void**>   (aml->GetSym(g_hGTASA, "_ZN6CCheat17m_aCheatFunctionsE"));
    pStreamMemAvail = reinterpret_cast<uint32_t*>(aml->GetSym(g_hGTASA, "_ZN10CStreaming18ms_memoryAvailableE"));
    pSpeedFX        = reinterpret_cast<uint8_t*> (aml->GetSym(g_hGTASA, "_ZN12CPostEffects10m_bSpeedFXE"));
    pHeatHazeFX     = reinterpret_cast<uint8_t*> (aml->GetSym(g_hGTASA, "_ZN12CPostEffects13m_bHeatHazeFXE"));
    pMouseAccelH    = reinterpret_cast<float*>   (aml->GetSym(g_hGTASA, "_ZN7CCamera20m_fMouseAccelHorzntlE"));
    pMouseAccelV    = reinterpret_cast<float*>   (aml->GetSym(g_hGTASA, "_ZN7CCamera21m_fMouseAccelVerticalE"));

    // Hook PC Cheats & Keyboard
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
    TryHookSym("_ZN4CPad11UpdateMouseEv",        HookOf_CPad_UpdateMouse,       &CPad_UpdateMouse);
    TryHookSym("_ZN12CPostEffects7SpeedFXEf",    HookOf_CPostEffects_SpeedFX,   &CPostEffects_SpeedFX);
    TryHookSym("_ZN12CPostEffects10HeatHazeFXEfb",HookOf_CPostEffects_HeatHazeFX,&CPostEffects_HeatHazeFX);
    TryHookSym("_ZN5CDraw6SetFOVEfb",            HookOf_CDraw_SetFOV,           &CDraw_SetFOV);

    ApplyMixSetsMemoryTweaks();
    logger->Info("GTASA PC Experience loaded successfully (%s).",
#ifdef AML32
        "armeabi-v7a 32-bit"
#else
        "arm64-v8a 64-bit"
#endif
    );
}
