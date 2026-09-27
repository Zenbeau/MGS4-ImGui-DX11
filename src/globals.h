#pragma once
#include <cstdint>

extern "C"
{
    extern uintptr_t moduleBase;

    // Invulnerable
    extern bool invulnerable_Flag;
    extern uintptr_t JumpBack0;
    
    // Infinite Health
    extern bool infiniteHP_Flag;
    extern uintptr_t playerHealthOffset;
    extern uintptr_t beautyStressOffset;
    extern uintptr_t JumpBack1;

    // One Hit Kill
    //extern bool ohk_Flag;

	// Enemy State
	extern bool enemy_Flag;
    extern bool KillAllEnemies_Flag;
    extern bool SleepAllEnemies_Flag;
    extern uintptr_t JumpBack14;
    
    // No Reload
    extern bool NoReload_Flag;
    extern uintptr_t conditionaljumpA;
    extern uintptr_t conditionaljumpAmmo;
    extern uintptr_t noReloadData;
    extern uintptr_t JumpBack3;
    // Infinite Ammo (Firearms)
    extern bool infiniteAmmo_Flag;
    extern uintptr_t JumpBack4;
    // Infinite Ammo (Throwables)
    extern uintptr_t JumpBack16;
    // Infinite Suppressors
    extern bool InfiniteSuppressors_Flag;
    extern uintptr_t JumpBack8;
    
    // Stealth Camo
    extern bool stealthCamo_Flag;
    extern uintptr_t JumpBack5;
    extern uintptr_t JumpBack19;
    extern uintptr_t stealthCamoDefaultBits;
    // Stealth (Overdrive)
    extern bool Stealth_Overdrive_Flag;
    extern uintptr_t JumpBack17;
    extern uintptr_t callback1;
    // Stealth (Ghost)
    extern bool Stealth_Ghost_Flag;
    extern uintptr_t JumpBack18;
    // No Alerts
    extern uintptr_t JumpBack2;

    // Get View Angles
    extern bool speed1_Flag;
    extern uintptr_t JumpBack6;
    extern uintptr_t pitch;
    // Get Player Coordinates
    extern uintptr_t JumpBack7;
    extern uintptr_t pCoords;
        
    // Psyche LOctopus / RRaven
    extern bool oht_Flag;
    extern uintptr_t JumpBack9;
    // Psyche CWolf
    extern uintptr_t JumpBack10;
    // Psyche Vamp
    extern uintptr_t JumpBack11;
    // Psyche Gekkos
    extern uintptr_t JumpBack12;
    // Psyche Beautys
    extern uintptr_t JumpBack13;
    // Psyche regular Enemy NPCs
    extern uintptr_t JumpBack15;

    void Shutdown(); // declare function prototype here because Shutdown function is located under Endscene one

    // Declare the ASM functions
    void Invulnerable();
    void InfiniteHealth();
    void EnemyState();
    void StealthOverdrive();
    void StealthGhost();
    void NoReload();
    void InfiniteAmmoF();
    void InfiniteAmmoT();
	void InfiniteSuppressors();
    void StealthCamo();
    void StealthCamoHud();
    void NoAlerts();
    void ViewAngles();
    void PlayerCoords();
    void oht_OctRav();
	void oht_CWolf();
	void oht_Vamp();
	void oht_Gekkos();
	void oht_Beautys();
    void oht_Enemy();
}







