#pragma once

// What the .cpp files use of each other.

extern "C" IMAGE_DOS_HEADER __ImageBase; // this DLL itself

struct FSettings
{
    std::string Aura = "Ember";
    float Seconds = 5.f;
    bool bHideSiphonEffect = true; // don't play the normal siphon effect when the aura plays
    bool bEveryone = true;         // auras for everyone's siphon kills (false = only yours)
    bool bWinningKillOnly = true;  // only the kill that ends the game gets the aura
    bool bHideOwnMapIcon = true;   // don't draw your own portrait over your arrow on the map/minimap
};

constexpr int AuraCount = 20;
extern const char* const AuraNames[AuraCount];

extern FSettings Settings;
extern std::atomic<int> PickedAura; // index into AuraNames, the game thread takes it over (-1 = none)
extern std::atomic<bool> bSaveSettings; // the game thread writes the file
extern std::atomic<int> TimeOfDay;   // the hour it is in the match, -1 = not in one
extern std::atomic<int> WantedTime;  // from the slider, the game thread asks the server for it (-1 = none)

void Log(const char* Format, ...);
UObject* LoadPath(const std::wstring& Path);
void KeepLoaded(UObject* Object); // for the whole session

void TickSnow();

bool LoadBundledMod(int Id, const wchar_t* FileName); // Id: see Resources.rc
void InstallModsTab(HMODULE ConsoleModule, HMODULE CarModule);
