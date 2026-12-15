# GTASA_PCExperience
GTASA PC Experience (AML 1.3.0+ / 1.4.0 — 32-bit &amp; 64-bit)  A single AML plugin (libGTASA_PCExperience.so) that brings the PC/PS2 experience, visuals, and tweaks directly to GTA San Andreas Android (armeabi-v7a &amp; arm64-v8a), including Android_unprotected builds version.
## Key Features

1. **Original PC Typed Cheats**: Disables the built-in Android cheat system and switches 100% to the original Windows GTA SA typed cheat system (`HESOYAM`, `BAGUVIX`, `AEZAKMI`, `ROCKETMAN`, `UZUMYMW`, `AIWPRTON`, `JUMPJET`, `RIPAZHA`, `ASNAEB`, etc.) via a physical keyboard.

2. **Instant Help Boxes**: Removes the *fade-in / fade-out* animations on all HUD message boxes so they appear and disappear instantly like the Windows / PS2 versions.

3. **Flat `CMenuSystem` Panels (Anti-Glossy)**: Removes the mobile *glossy* / gradient effect on half-screen interactive menus (Barber, Wardrobe, Tattoo, Mod Garage, Restaurants, Gym).

4. **Keyboard & Mouse Support**: Mouse sensitivity settings, X/Y sensitivity ratio fix (`FixMouseSensibility`), and keyboard/mouse controls.

5. **MixSets Android (`GTASA_PCExperience.ini`)**: `StreamMemoryMB`, `FPSLimit`, `CustomFOV`, `NoMotionBlur`, `NoHeatHaze`, `WheelTurnBack`, `CrouchWithAnyWeapon`, `NoFlippedCarExplosion`, `NoMoneyZeros`, `DrawDistanceScale`, `HostileGangs`, `SkipIntro`.

## Installation (Android Unprotected)

1. Build this project via the **Actions** tab on GitHub (or local `ndk-build`) and download the `GTASA_PCExperience_AML` artifact.

2. For `GTASA 2.10 AML1.4.0 FLA7.6 Unprot Fix.apk` (`arm64-v8a`), copy `arm64-v8a/libGTASA_PCExperience.so` to:
   `/sdcard/Android_unprotected/data/com.rockstargames.gtasa/mods/`
   *(For 32-bit `armeabi-v7a` APKs, use the file from the `armeabi-v7a/` folder).*

3. Launch the game once so the `GTASA_PCExperience.ini` configuration file is automatically generated in the `configs/` folder (editable directly without recompiling).
