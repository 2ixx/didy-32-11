// FestivalAuras: a client-side mod for the 32.11 game (not the server).
//
// Festival auras are drawn by each player's own game and nothing about them is networked, so a server can't show
// them in Battle Royale. This mod runs inside the player's game instead: on the kill that ends the game (the siphon
// glow every player's game receives on a kill, followed by the match's winner), it plays a Festival aura on that
// player's character for a few seconds, using the aura's own start, sustain and stop effects, in place of the glow.
// Everyone who should see the auras needs this mod loaded.
//
// It is built as "Remix Console.dll" and brings the Remix Console and the car jump mod (RemixClient) along, see Startup.
// Settings: FestivalAuras.ini next to the DLL (written with defaults on first run).
// It also paints the map white when the server turns snow on (see Snow.cpp).
// It also hides your own player icon on your map and minimap (the server's map icons reach everyone, you included).
// Keys (while the game window is in front): F10 = show the aura on yourself, F6 = next aura.
// Log: FestivalAuras.log next to the DLL.

#include "pch.h"
#include "ModShared.h"
#include <cstdio>
#include <cstdarg>
#include <fstream>
#include <map>
#include <share.h>

// ---------------------------------------------------------------------------------------------------------------
// logging and settings

static std::wstring ModuleDirectory;
static FILE* LogFile = nullptr;
static std::mutex LogMutex;

void Log(const char* Format, ...)
{
    std::lock_guard Lock(LogMutex);

    if (!LogFile)
        LogFile = _wfsopen((ModuleDirectory + L"FestivalAuras.log").c_str(), L"w", _SH_DENYNO); // others can read it while the game runs

    if (!LogFile)
        return;

    SYSTEMTIME Time;
    GetLocalTime(&Time);
    fprintf(LogFile, "[%02d:%02d:%02d] ", Time.wHour, Time.wMinute, Time.wSecond);

    va_list Args;
    va_start(Args, Format);
    vfprintf(LogFile, Format, Args);
    va_end(Args);

    fprintf(LogFile, "\n");
    fflush(LogFile);
}

const char* const AuraNames[AuraCount] = {
    "Ember", "BoomBox", "Borealis", "Bubbles", "Comic", "Confetti", "Constellation", "Cyber", "DarkFlame", "Default",
    "DiamondDust", "Electric", "FallLeaves", "Graffiti", "Heart", "Party", "Shard", "Smoke", "Snowflake", "Stars",
};

FSettings Settings;
std::atomic<int> PickedAura = -1;
std::atomic<bool> bSaveSettings = false;
std::atomic<int> TimeOfDay = -1;
std::atomic<int> WantedTime = -1;

static std::string Trim(std::string S)
{
    while (!S.empty() && isspace((unsigned char)S.back()))
        S.pop_back();

    size_t Start = 0;

    while (Start < S.size() && isspace((unsigned char)S[Start]))
        Start++;

    return S.substr(Start);
}

static bool EqualsNoCase(const std::string& A, const std::string& B)
{
    return A.size() == B.size() && std::equal(A.begin(), A.end(), B.begin(), [](char X, char Y) { return tolower((unsigned char)X) == tolower((unsigned char)Y); });
}

static void SaveSettings()
{
    std::ofstream File(ModuleDirectory + L"FestivalAuras.ini");

    File << "; FestivalAuras settings (the mod reads this when the game loads it)\n";
    File << "; Aura: one of";

    for (auto Name : AuraNames)
        File << " " << Name;

    File << "\n";
    File << "Aura=" << Settings.Aura << "\n";
    File << "; how long the aura stays on after a siphon kill\n";
    File << "Seconds=" << Settings.Seconds << "\n";
    File << "; 1 = hide the normal siphon effect when the aura plays\n";
    File << "HideSiphonEffect=" << (Settings.bHideSiphonEffect ? 1 : 0) << "\n";
    File << "; 1 = auras for everyone's siphon kills, 0 = only yours\n";
    File << "Everyone=" << (Settings.bEveryone ? 1 : 0) << "\n";
    File << "; 1 = aura only on the kill that ends the game, 0 = on every siphon kill\n";
    File << "WinningKillOnly=" << (Settings.bWinningKillOnly ? 1 : 0) << "\n";
    File << "; 1 = don't show your own player icon over your arrow on the map and minimap\n";
    File << "HideOwnMapIcon=" << (Settings.bHideOwnMapIcon ? 1 : 0) << "\n";
}

static void LoadSettings()
{
    std::ifstream File(ModuleDirectory + L"FestivalAuras.ini");

    if (!File)
    {
        SaveSettings();
        Log("wrote default settings to FestivalAuras.ini");
        return;
    }

    std::string Line;
    int32 KeysFound = 0;

    while (std::getline(File, Line))
    {
        Line = Trim(Line);

        if (Line.empty() || Line[0] == ';' || Line[0] == '#')
            continue;

        auto Equals = Line.find('=');

        if (Equals == std::string::npos)
            continue;

        auto Key = Trim(Line.substr(0, Equals));
        auto Value = Trim(Line.substr(Equals + 1));

        KeysFound++;

        if (EqualsNoCase(Key, "Aura"))
            Settings.Aura = Value;
        else if (EqualsNoCase(Key, "Seconds"))
            Settings.Seconds = (std::max)(0.5f, (float)atof(Value.c_str()));
        else if (EqualsNoCase(Key, "HideSiphonEffect"))
            Settings.bHideSiphonEffect = atoi(Value.c_str()) != 0;
        else if (EqualsNoCase(Key, "Everyone"))
            Settings.bEveryone = atoi(Value.c_str()) != 0;
        else if (EqualsNoCase(Key, "WinningKillOnly"))
            Settings.bWinningKillOnly = atoi(Value.c_str()) != 0;
        else if (EqualsNoCase(Key, "HideOwnMapIcon"))
            Settings.bHideOwnMapIcon = atoi(Value.c_str()) != 0;
        else
            KeysFound--;
    }

    if (KeysFound < 6)
        SaveSettings(); // add settings that are newer than the file

    Log("settings: aura %s, %.1f seconds, hide siphon effect %d, everyone %d, winning kill only %d, hide own map icon %d", Settings.Aura.c_str(), Settings.Seconds,
        Settings.bHideSiphonEffect, Settings.bEveryone, Settings.bWinningKillOnly, Settings.bHideOwnMapIcon);
}

// ---------------------------------------------------------------------------------------------------------------
// object helpers

template <typename T>
static bool IsAlive(T* Object, int32 Index)
{
    return Object && Index >= 0 && UObject::GObjects->GetByIndex(Index) == (UObject*)Object;
}

static UObject* LoadSoft(const TSoftObjectPtr<UObject>& Soft)
{
    if (auto Loaded = const_cast<TSoftObjectPtr<UObject>&>(Soft).Get())
        return Loaded;

    return UKismetSystemLibrary::LoadAsset_Blocking(Soft);
}

UObject* LoadPath(const std::wstring& Path)
{
    return UKismetSystemLibrary::LoadAsset_Blocking(UKismetSystemLibrary::Conv_SoftObjPathToSoftObjRef(UKismetSystemLibrary::MakeSoftObjectPath(FString(Path.c_str()))));
}

static APawn* GetLocalPawn()
{
    auto World = UWorld::GetWorld();

    if (!World || !World->OwningGameInstance || World->OwningGameInstance->LocalPlayers.Num() == 0)
        return nullptr;

    auto LocalPlayer = World->OwningGameInstance->LocalPlayers[0];

    if (!LocalPlayer || !LocalPlayer->PlayerController)
        return nullptr;

    auto Controller = LocalPlayer->PlayerController;
    return Controller->AcknowledgedPawn ? Controller->AcknowledgedPawn : Controller->Pawn;
}

// ---------------------------------------------------------------------------------------------------------------
// auras

// USparksAuraItemDefinition (SparksCoreCosmeticsRuntime): StartSystem, SustainSystem, StopSystem and their attach points
constexpr uint32 AuraStartSystem = 0x4A8, AuraStartAttach = 0x4C8;
constexpr uint32 AuraSustainSystem = 0x4D0, AuraSustainAttach = 0x4F0;
constexpr uint32 AuraStopSystem = 0x4F8, AuraStopAttach = 0x518;

struct FLoadedSystem
{
    UNiagaraSystem* System = nullptr;
    int32 Index = -1;

    UNiagaraSystem* Get() const { return IsAlive(System, Index) ? System : nullptr; }
};

struct FAura
{
    std::string Name;
    FLoadedSystem Start, Sustain, Stop;
    FName StartAttach, SustainAttach, StopAttach;
};

// by lowercase name; std::map entries never move, so an FAura* stays valid
static std::map<std::string, FAura> LoadedAuras;

static std::string Lower(std::string S)
{
    std::transform(S.begin(), S.end(), S.begin(), [](char C) { return (char)tolower((unsigned char)C); });
    return S;
}

// The game throws out loaded assets that nothing holds on to, which is why an aura stopped spawning a while after it
// loaded. The game instance lasts the whole session, and everything in its ReferencedObjects list stays loaded.
void KeepLoaded(UObject* Object)
{
    auto World = UWorld::GetWorld();

    if (!Object || !World || !World->OwningGameInstance)
        return;

    auto& Referenced = World->OwningGameInstance->ReferencedObjects;

    for (int32 i = 0; i < Referenced.Num(); i++)
        if (Referenced[i] == Object)
            return;

    Referenced.Add(Object);
}

static FLoadedSystem LoadSystem(uint8* Definition, uint32 Offset)
{
    auto Object = LoadSoft(*(TSoftObjectPtr<UObject>*)(Definition + Offset));

    if (!Object || !Object->IsA(UNiagaraSystem::StaticClass()))
        return {};

    KeepLoaded(Object);
    return { (UNiagaraSystem*)Object, Object->GetIndex() };
}

static FAura* GetAura(std::string Name)
{
    for (auto Known : AuraNames)
        if (EqualsNoCase(Known, Name))
            Name = Known;

    auto Key = Lower(Name);
    auto Found = LoadedAuras.find(Key);
    bool bReload = Found != LoadedAuras.end();

    if (bReload && Found->second.Sustain.Get())
        return &Found->second;

    std::wstring WideName(Name.begin(), Name.end());
    auto Path = L"/SparksCosmetics/Items/Auras/ItemDefs/SparksAura_" + WideName + L".SparksAura_" + WideName;
    auto Definition = LoadPath(Path);

    if (!Definition)
    {
        Log("couldn't load aura '%s' (%ls)", Name.c_str(), Path.c_str());
        return nullptr;
    }

    KeepLoaded(Definition);

    auto& Aura = LoadedAuras[Key];
    auto Base = (uint8*)Definition;
    Aura.Name = Name;
    Aura.Start = LoadSystem(Base, AuraStartSystem);
    Aura.Sustain = LoadSystem(Base, AuraSustainSystem);
    Aura.Stop = LoadSystem(Base, AuraStopSystem);
    Aura.StartAttach = *(FName*)(Base + AuraStartAttach);
    Aura.SustainAttach = *(FName*)(Base + AuraSustainAttach);
    Aura.StopAttach = *(FName*)(Base + AuraStopAttach);

    Log("%s aura '%s': start %s, sustain %s, stop %s", bReload ? "reloaded (the game had unloaded it)" : "loaded", Name.c_str(),
        Aura.Start.System ? "yes" : "no", Aura.Sustain.System ? "yes" : "NO", Aura.Stop.System ? "yes" : "no");

    return Aura.Sustain.Get() ? &Aura : nullptr;
}

struct FActiveAura
{
    APawn* Pawn = nullptr;
    int32 PawnIndex = -1;
    UNiagaraComponent* Component = nullptr;
    int32 ComponentIndex = -1;
    FAura* Aura = nullptr;
    ULONGLONG EndTime = 0;
};

static std::vector<FActiveAura> ActiveAuras;
static UWorld* AuraWorld = nullptr;

static USceneComponent* GetAttachComponent(APawn* Pawn)
{
    if (Pawn->IsA(ACharacter::StaticClass()) && ((ACharacter*)Pawn)->Mesh)
        return ((ACharacter*)Pawn)->Mesh;

    return Pawn->RootComponent;
}

static UNiagaraComponent* SpawnAttached(UNiagaraSystem* System, USceneComponent* AttachTo, FName AttachPoint)
{
    if (!System || !AttachTo)
        return nullptr;

    return UNiagaraFunctionLibrary::SpawnSystemAttached(System, AttachTo, AttachPoint, FVector{}, FRotator{}, EAttachLocation::SnapToTarget, true, true, ENCPoolMethod::None, true);
}

static void EndAura(FActiveAura& Active, bool bPlayStopEffect)
{
    if (!IsAlive(Active.Component, Active.ComponentIndex))
        return;

    if (bPlayStopEffect && Active.Aura && IsAlive(Active.Pawn, Active.PawnIndex))
        SpawnAttached(Active.Aura->Stop.Get(), GetAttachComponent(Active.Pawn), Active.Aura->StopAttach);

    Active.Component->Deactivate(); // fades out, then removes itself (spawned with auto-destroy)
}

// bRestart: replace an aura already on this player instead of keeping it on longer
static bool ShowAura(APawn* Pawn, const char* Why, bool bRestart = false)
{
    if (!Pawn)
    {
        Log("%s: no player to show it on (not in a match?)", Why);
        return false;
    }

    auto Aura = GetAura(Settings.Aura);

    if (!Aura)
        return false;

    auto EndTime = GetTickCount64() + (ULONGLONG)(Settings.Seconds * 1000.f);

    for (size_t i = 0; i < ActiveAuras.size(); i++)
    {
        auto& Active = ActiveAuras[i];

        if (Active.Pawn != Pawn)
            continue;

        if (!bRestart && Active.Aura == Aura && IsAlive(Active.Pawn, Active.PawnIndex) && IsAlive(Active.Component, Active.ComponentIndex))
        {
            Active.EndTime = EndTime;
            return true;
        }

        EndAura(Active, false);
        ActiveAuras.erase(ActiveAuras.begin() + i);
        break;
    }

    auto AttachTo = GetAttachComponent(Pawn);

    SpawnAttached(Aura->Start.Get(), AttachTo, Aura->StartAttach);
    auto Component = SpawnAttached(Aura->Sustain.Get(), AttachTo, Aura->SustainAttach);

    if (!Component)
    {
        Log("%s: couldn't spawn the %s aura on %s (effect still loaded %d, attach to %s)", Why, Aura->Name.c_str(), Pawn->GetName().c_str(),
            Aura->Sustain.Get() != nullptr, AttachTo ? AttachTo->GetName().c_str() : "nothing");
        return false;
    }

    ActiveAuras.push_back({ Pawn, Pawn->GetIndex(), Component, Component->GetIndex(), Aura, EndTime });
    Log("%s: %s aura on %s for %.1fs", Why, Aura->Name.c_str(), Pawn->GetName().c_str(), Settings.Seconds);
    return true;
}

static void TickAuras()
{
    auto World = UWorld::GetWorld();

    // a new match: the old effects went away with the old world
    if (World != AuraWorld)
    {
        AuraWorld = World;
        ActiveAuras.clear();
    }

    auto Now = GetTickCount64();

    for (size_t i = 0; i < ActiveAuras.size();)
    {
        auto& Active = ActiveAuras[i];

        if (IsAlive(Active.Pawn, Active.PawnIndex) && IsAlive(Active.Component, Active.ComponentIndex) && Now < Active.EndTime)
        {
            ++i;
            continue;
        }

        EndAura(Active, true);
        ActiveAuras.erase(ActiveAuras.begin() + i);
    }
}

// ---------------------------------------------------------------------------------------------------------------
// ProcessEvent hook: watches for the siphon and runs the per-frame work on the game thread

static void (*ProcessEventOG)(UObject*, UFunction*, void*) = nullptr;
static thread_local bool bInHook = false;
static DWORD GameThreadId = 0;

// The server sends two things to the killer on a siphon kill (FortPlayerControllerAthena.cpp, ApplySiphon):
// the shield potion glow cue GameplayCue.Shield.PotionConsumed (added, then executed; this is the visible siphon
// effect), and when the kill actually heals, the siphon heal/shield gameplay effects.
static UFunction* CueAdded = nullptr;            // NetMulticast_InvokeGameplayCueAdded(Tag, PredictionKey, EffectContext)
static UFunction* CueExecuted = nullptr;         // NetMulticast_InvokeGameplayCueExecuted(Tag, PredictionKey, EffectContext)
static UFunction* CueExecutedFromSpec = nullptr; // NetMulticast_InvokeGameplayCueExecuted_FromSpec(Spec, PredictionKey)
static UFunction* CueAddedFromSpec = nullptr;
static int32 SiphonCueName = -1;                 // the name index of GameplayCue.Shield.PotionConsumed

static bool IsSiphonEffect(UObject* EffectDefinition)
{
    if (!EffectDefinition || !EffectDefinition->Class)
        return false;

    static std::unordered_map<UClass*, bool> Cache;
    auto Found = Cache.find(EffectDefinition->Class);

    if (Found != Cache.end())
        return Found->second;

    return Cache[EffectDefinition->Class] = Lower(EffectDefinition->Class->GetName()).find("siphoneffect") != std::string::npos;
}

static APawn* PawnFromAbilitySystem(UObject* Object)
{
    if (!Object->IsA(UAbilitySystemComponent::StaticClass()))
        return nullptr;

    auto AbilitySystem = (UAbilitySystemComponent*)Object;
    auto Avatar = AbilitySystem->AvatarActor;

    if (Avatar && Avatar->IsA(APawn::StaticClass()))
        return (APawn*)Avatar;

    auto Owner = AbilitySystem->OwnerActor;

    if (Owner && Owner->IsA(APlayerState::StaticClass()))
        return ((APlayerState*)Owner)->PawnPrivate;

    return nullptr;
}

// The kill that ends the game: the server sends the siphon glow and then declares the winner
// (GameState->WinningPlayerState) in the same frame, but they come from different objects, so either one can reach
// this game first. A siphon that arrives after the win was declared gets the aura (and its glow hidden); a siphon that
// arrived just before is remembered, and gets the aura once the win shows up.

struct FRecentSiphon
{
    APawn* Pawn = nullptr;
    int32 PawnIndex = -1;
    ULONGLONG Time = 0;
};

constexpr ULONGLONG WinningKillWindow = 3000; // ms between the siphon and the win for it to count as the winning kill

static std::vector<FRecentSiphon> RecentSiphons;

// The glow usually reaches this game a frame or two before the win does (31ms in testing), so each glow is held
// back for a moment. If the win follows, it's dropped for the aura; if not, it's played as normal.
constexpr ULONGLONG GlowHoldTime = 200; // ms

struct FHeldGlow
{
    UObject* AbilitySystem = nullptr;
    int32 AbilitySystemIndex = -1;
    APawn* Pawn = nullptr;
    int32 PawnIndex = -1;
    UFunction* Function = nullptr; // added or executed
    uint8 Head[0x18] = {};         // the message's tag and prediction key (its effect context is made fresh on replay)
    ULONGLONG Time = 0;
};

static std::vector<FHeldGlow> HeldGlows;
static UWorld* WinWorld = nullptr;
static APlayerState* SeenWinner = nullptr;
static ULONGLONG WinSeenTime = 0;

static APlayerState* GetWinner()
{
    auto World = UWorld::GetWorld();

    if (!World || !World->GameState || !World->GameState->IsA(AFortGameStateAthena::StaticClass()))
        return nullptr;

    return ((AFortGameStateAthena*)World->GameState)->WinningPlayerState;
}

static bool IsOnWinningTeam(APawn* Pawn, APlayerState* Winner)
{
    auto PlayerState = Pawn ? Pawn->PlayerState : nullptr;

    if (!PlayerState || !Winner)
        return false;

    if (PlayerState == Winner)
        return true;

    return PlayerState->IsA(AFortPlayerStateAthena::StaticClass()) && Winner->IsA(AFortPlayerStateAthena::StaticClass()) &&
           ((AFortPlayerStateAthena*)PlayerState)->TeamIndex == ((AFortPlayerStateAthena*)Winner)->TeamIndex;
}

static void TickWinningKill()
{
    auto World = UWorld::GetWorld();
    auto Now = GetTickCount64();

    // a new match (or the mod loaded mid-match): a win that's already there isn't a new one
    if (World != WinWorld)
    {
        WinWorld = World;
        RecentSiphons.clear();
        HeldGlows.clear();
        SeenWinner = GetWinner();
        WinSeenTime = 0;
    }

    std::erase_if(RecentSiphons, [&](const FRecentSiphon& Siphon) { return Now - Siphon.Time > WinningKillWindow; });

    auto Winner = GetWinner();

    if (!Winner || Winner == SeenWinner)
        return;

    SeenWinner = Winner;
    WinSeenTime = Now;

    // the newest siphon kill from the winning team is the one that ended the game
    for (auto Siphon = RecentSiphons.rbegin(); Siphon != RecentSiphons.rend(); ++Siphon)
    {
        if (IsAlive(Siphon->Pawn, Siphon->PawnIndex) && IsOnWinningTeam(Siphon->Pawn, Winner))
        {
            char Why[96];
            sprintf_s(Why, "winning kill (the win came %llums after the siphon)", Now - Siphon->Time);

            // its glow is still held back: drop it, the aura plays instead
            if (ShowAura(Siphon->Pawn, Why))
                std::erase_if(HeldGlows, [&](const FHeldGlow& Glow) { return Glow.Pawn == Siphon->Pawn; });

            RecentSiphons.clear();
            return;
        }
    }

    Log("the game was won, but not by a siphon kill just before it; no aura");
    RecentSiphons.clear();
}

// plays a held glow the way the server's message would have (with a new effect context: the original one was freed
// with the message)
static void ReplayGlow(const FHeldGlow& Glow)
{
    if (!IsAlive(Glow.AbilitySystem, Glow.AbilitySystemIndex))
        return;

    alignas(16) uint8 Params[0x40] = {};
    memcpy(Params, Glow.Head, sizeof(Glow.Head));

    auto Context = ((UAbilitySystemComponent*)Glow.AbilitySystem)->MakeEffectContext();
    static_assert(sizeof(Context) == 0x18, "FGameplayEffectContextHandle");
    memcpy(Params + 0x18, &Context, sizeof(Context));

    ProcessEventOG(Glow.AbilitySystem, Glow.Function, Params);
}

static void TickHeldGlows()
{
    auto Now = GetTickCount64();

    while (!HeldGlows.empty() && Now - HeldGlows.front().Time >= GlowHoldTime)
    {
        auto Glow = HeldGlows.front();
        HeldGlows.erase(HeldGlows.begin());
        ReplayGlow(Glow);
    }
}

// returns true when the normal siphon effect should be hidden
static bool OnSiphon(UObject* AbilitySystem, const char* Why)
{
    auto Pawn = PawnFromAbilitySystem(AbilitySystem);

    if (!Pawn || (!Settings.bEveryone && Pawn != GetLocalPawn()))
        return false;

    if (!Settings.bWinningKillOnly)
        return ShowAura(Pawn, Why) && Settings.bHideSiphonEffect;

    auto Now = GetTickCount64();
    auto Winner = GetWinner();

    // the win got here between ticks: it's new
    if (Winner && Winner != SeenWinner && WinWorld == UWorld::GetWorld())
    {
        SeenWinner = Winner;
        WinSeenTime = Now;
    }

    // the win is already here, so this is the kill that ended the game
    if (Winner && Winner == SeenWinner && WinSeenTime && Now - WinSeenTime <= WinningKillWindow && IsOnWinningTeam(Pawn, Winner))
    {
        char Reason[96];
        sprintf_s(Reason, "winning kill (the siphon came %llums after the win)", Now - WinSeenTime);
        return ShowAura(Pawn, Reason) && Settings.bHideSiphonEffect;
    }

    // not decided yet: remember it in case the win shows up right after
    if (!Winner)
        RecentSiphons.push_back({ Pawn, Pawn->GetIndex(), Now });

    return false;
}

// the glow (added, then executed): hidden for the aura, or held back a moment in case the win follows
static bool OnSiphonGlow(UObject* AbilitySystem, UFunction* Function, void* Params)
{
    if (OnSiphon(AbilitySystem, Function == CueAdded ? "siphon glow" : "siphon glow (again)"))
        return true;

    if (!Settings.bWinningKillOnly || !Settings.bHideSiphonEffect || GetWinner())
        return false;

    auto Pawn = PawnFromAbilitySystem(AbilitySystem);

    if (!Pawn || (!Settings.bEveryone && Pawn != GetLocalPawn()))
        return false;

    FHeldGlow Glow;
    Glow.AbilitySystem = AbilitySystem;
    Glow.AbilitySystemIndex = AbilitySystem->GetIndex();
    Glow.Pawn = Pawn;
    Glow.PawnIndex = Pawn->GetIndex();
    Glow.Function = Function;
    Glow.Time = GetTickCount64();
    memcpy(Glow.Head, Params, sizeof(Glow.Head));
    HeldGlows.push_back(Glow);
    return true;
}

// ---------------------------------------------------------------------------------------------------------------
// your own map icon: the server gives every player a map icon (their portrait), and it reaches every player's game,
// so yours is drawn over your own arrow. Only your own game can hide it for you.

static void CallByName(UObject* Object, const char* FunctionName, void* Params)
{
    if (auto Function = Object->Class->GetFunction("FortMiniMapComponent", FunctionName))
        ProcessEventOG(Object, Function, Params);
}

static void TickOwnMapIcon()
{
    static ULONGLONG LastCheck = 0;
    auto Now = GetTickCount64();

    if (!Settings.bHideOwnMapIcon || Now - LastCheck < 500)
        return;

    LastCheck = Now;

    auto Pawn = GetLocalPawn();
    auto Component = Pawn ? (UFortMiniMapComponent*)Pawn->GetComponentByClass(UFortMiniMapComponent::StaticClass()) : nullptr;

    if (!Component)
        return;

    // the local copy of the icon's settings (the server sending them again turns it back on, so keep checking)
    auto& Data = Component->MiniMapData;

    if (Data.bIsVisible || Data.bIsVisibleOnMiniMap || Data.bIsVisibleOnMap)
    {
        Data.bIsVisible = 0;
        Data.bIsVisibleOnMiniMap = 0;
        Data.bIsVisibleOnMap = 0;
        Data.bAllowLocalOverrides = 1;
        CallByName(Component, "OnRep_MiniMapData", nullptr);
    }

    // and the game's own "hide it just for me" switch, once per icon
    static UObject* Hidden = nullptr;
    static int32 HiddenIndex = -1;

    if (Hidden == Component && IsAlive(Hidden, HiddenIndex))
        return;

    bool bVisible = false;
    CallByName(Component, "OverrideLocalMiniMapIndicatorIsVisible", &bVisible);

    Hidden = Component;
    HiddenIndex = Component->GetIndex();
    Log("hid your own map icon (%s)", Pawn->GetName().c_str());
}

static bool IsGameWindowInFront()
{
    DWORD ProcessId = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &ProcessId);
    return ProcessId == GetCurrentProcessId();
}

// The server sets the time (its "cheat time"), so everybody in the match sees the same one.
static void TickTimeOfDay()
{
    static ULONGLONG NextLook = 0;
    const auto Now = GetTickCount64();
    auto World = UWorld::GetWorld();

    if (const int Hours = WantedTime.exchange(-1); Hours >= 0 && World && World->OwningGameInstance && World->OwningGameInstance->LocalPlayers.Num())
    {
        auto Player = World->OwningGameInstance->LocalPlayers[0];
        auto Controller = Player ? Player->PlayerController : nullptr;
        auto ServerCheat = Controller ? Controller->Class->FindFunction("ServerCheat") : nullptr;

        if (ServerCheat)
        {
            FString Command(std::format(L"time {}", Hours).c_str());
            Controller->ProcessEvent(ServerCheat, &Command);
        }

        Log("time of day: %s %d:00", ServerCheat ? "asked the server for" : "no match to set it in,", Hours);
        NextLook = Now + 2000; // until then the slider shows what was picked
    }

    if (Now < NextLook)
        return;

    NextLook = Now + 1000;

    // looked up every time, the game may unload its plugin
    auto Class = World ? (UClass*)StaticFindObject(L"/Script/DaySequence.DaySequenceActor", UClass::StaticClass()) : nullptr;
    auto Day = Class ? UGameplayStatics::GetActorOfClass(World, Class) : nullptr;
    auto GetTimeOfDay = Day ? Day->Class->FindFunction("GetTimeOfDay") : nullptr;
    float Hours = -1.f;

    if (GetTimeOfDay)
        Day->ProcessEvent(GetTimeOfDay, &Hours);

    TimeOfDay = Hours >= 0.f ? (int)Hours % 24 : -1;
}

// The server ends reboots before the storm phase that Reload ends them at (and "cheat reboots" whenever you like), but the game's screen
// goes by that phase, so its timer stayed at 0:00. This makes it go by the timer.
static bool (*AreRespawnsActiveOG)(UActorComponent*);

static bool AreRespawnsActive(UActorComponent* Manager)
{
    const float End = *(float*)(uint64(Manager) + 0x130); // ServerTimeForRespawnsDisabled, 0 until it is known
    auto World = UWorld::GetWorld();

    if (End <= 0.f || !World || !World->GameState)
        return AreRespawnsActiveOG(Manager);

    return World->GameState->GetServerWorldTimeSeconds() < End;
}

static void TickReboots()
{
    static ULONGLONG NextLook = 0;
    static int32 KnownManager = -1;
    static bool bEnded = false;

    if (!AreRespawnsActiveOG || GetTickCount64() < NextLook)
        return;

    NextLook = GetTickCount64() + 250;

    // looked up every time, the game may unload its plugin
    auto World = UWorld::GetWorld();
    auto Class = World && World->GameState ? (UClass*)StaticFindObject(L"/Script/BlastBerryRuntime.FortGameStateComponent_BlastBerryManager", UClass::StaticClass()) : nullptr;
    auto Manager = Class ? World->GameState->GetComponentByClass(Class) : nullptr;

    if (!Manager)
        return;

    if (KnownManager != Manager->GetIndex())
    {
        KnownManager = Manager->GetIndex();
        bEnded = false;
    }

    const bool bEndedNow = *(float*)(uint64(Manager) + 0x130) > 0.f && !AreRespawnsActive(Manager);

    if (bEndedNow == bEnded)
        return;

    bEnded = bEndedNow;
    Log("reboots are %s", bEnded ? "over" : "on again");

    // what the game calls on a new storm phase: tells the timer and the rest of the screen that it changed
    ((void (*)(UActorComponent*, bool))(InSDKUtils::GetImageBase() + 0xC1FD724))(Manager, bEnded);
}

static bool KeyPressed(int Key, bool& bWasDown)
{
    bool bDown = (GetAsyncKeyState(Key) & 0x8000) != 0;
    bool bPressed = bDown && !bWasDown;
    bWasDown = bDown;
    return bPressed;
}

static void TickGameThread()
{
    static ULONGLONG LastTick = 0;
    auto Now = GetTickCount64();

    if (Now - LastTick < 30)
        return;

    LastTick = Now;

    if (!CueAdded)
    {
        auto Class = UAbilitySystemComponent::StaticClass();

        if (!Class)
            return;

        CueAdded = Class->GetFunction("AbilitySystemComponent", "NetMulticast_InvokeGameplayCueAdded");
        CueExecuted = Class->GetFunction("AbilitySystemComponent", "NetMulticast_InvokeGameplayCueExecuted");
        CueExecutedFromSpec = Class->GetFunction("AbilitySystemComponent", "NetMulticast_InvokeGameplayCueExecuted_FromSpec");
        CueAddedFromSpec = Class->GetFunction("AbilitySystemComponent", "NetMulticast_InvokeGameplayCueAddedAndWhileActive_FromSpec");
        SiphonCueName = UKismetStringLibrary::Conv_StringToName(FString(L"GameplayCue.Shield.PotionConsumed")).ComparisonIndex;

        Log("watching for siphon kills (found: cue added %d, cue executed %d, effect %d)", CueAdded != nullptr, CueExecuted != nullptr, CueExecutedFromSpec != nullptr);
    }

    static bool bPreloaded = false;

    if (!bPreloaded && UWorld::GetWorld())
    {
        bPreloaded = true;
        GetAura(Settings.Aura); // load it now so the first kill doesn't hitch
    }

    // from the Mods tab, which runs on another thread
    if (const int Picked = PickedAura.exchange(-1); Picked >= 0)
    {
        Settings.Aura = AuraNames[Picked];
        bSaveSettings = true;
    }

    if (bSaveSettings.exchange(false))
        SaveSettings();

    static bool bShowKey = false, bNextKey = false;
    bool bInFront = IsGameWindowInFront();

    if (KeyPressed(VK_F10, bShowKey) && bInFront)
        ShowAura(GetLocalPawn(), "F10", true);

    if (KeyPressed(VK_F6, bNextKey) && bInFront)
    {
        size_t Next = 0;

        for (size_t i = 0; i < std::size(AuraNames); i++)
            if (EqualsNoCase(AuraNames[i], Settings.Aura))
                Next = (i + 1) % std::size(AuraNames);

        Settings.Aura = AuraNames[Next];
        SaveSettings();
        Log("F6: aura is now %s", Settings.Aura.c_str());

        ShowAura(GetLocalPawn(), "F6", true); // show the new one right away on yourself
    }

    TickWinningKill();
    TickHeldGlows();
    TickAuras();
    TickOwnMapIcon();
    TickTimeOfDay();
    TickReboots();

    // back in the lobby nothing calls the net tick below any more, this puts back what the snow had changed
    if (auto World = UWorld::GetWorld(); World && !World->NetDriver)
        TickSnow();
}

static void ProcessEventHook(UObject* Object, UFunction* Function, void* Params)
{
    if (bInHook || GetCurrentThreadId() != GameThreadId || !Object || !Function)
        return ProcessEventOG(Object, Function, Params);

    bInHook = true;
    bool bSwallow = false;

    __try
    {
        TickGameThread();

        if (Params && (Function == CueAdded || Function == CueExecuted))
        {
            if (*(int32*)Params == SiphonCueName) // FGameplayTag::TagName
                bSwallow = OnSiphonGlow(Object, Function, Params);
        }
        else if (Params && (Function == CueExecutedFromSpec || Function == CueAddedFromSpec))
        {
            if (IsSiphonEffect(*(UObject**)Params)) // FGameplayEffectSpecForRPC::Def
                bSwallow = OnSiphon(Object, "siphon effect");
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        static int Faults = 0;

        if (Faults++ < 5)
            Log("caught a crash in the aura code (code 0x%08X); skipped it", GetExceptionCode());
    }

    bInHook = false;

    if (!bSwallow)
        ProcessEventOG(Object, Function, Params);
}

// Runs every frame of a match, at the end of it, when nothing is being loaded or spawned: a safe place to change the map.
static void (*TickFlushOG)(UNetDriver*, float) = nullptr;

// Every half minute of a match: how it runs, and how much of that is the snow's work.
static void LogFrames(double SnowTime)
{
    static double Last = 0.0, Start = 0.0, Slowest = 0.0, Snow = 0.0, SlowestSnow = 0.0;
    static int Frames = 0;

    LARGE_INTEGER Ticks, Frequency;
    QueryPerformanceCounter(&Ticks);
    QueryPerformanceFrequency(&Frequency);

    const double Now = (double)Ticks.QuadPart / Frequency.QuadPart;

    if (Now - Last < 5.0) // else it was in the lobby or loading
    {
        Slowest = (std::max)(Slowest, Now - Last);
        Snow += SnowTime;
        SlowestSnow = (std::max)(SlowestSnow, SnowTime);
        Frames++;
    }

    Last = Now;

    if (Now - Start < 30.0)
        return;

    if (Frames > 100)
    {
        MEMORYSTATUSEX Memory{ sizeof(Memory) };
        GlobalMemoryStatusEx(&Memory);

        Log("frames: %.0f a second, slowest %.0f ms. Snow: %.2f ms a frame, slowest %.0f ms. Memory free: %.1f GB", Frames / (Now - Start), Slowest * 1000.0, Snow * 1000.0 / Frames, SlowestSnow * 1000.0,
            Memory.ullAvailPhys / 1073741824.0);
    }

    Start = Now;
    Slowest = Snow = SlowestSnow = 0.0;
    Frames = 0;
}

static void TickFlushHook(UNetDriver* Driver, float DeltaSeconds)
{
    static int Faults = 0;

    // bInHook: the snow calls a lot of the game's functions, those have nothing to do with auras
    if (!bInHook && GetCurrentThreadId() == GameThreadId && Faults < 20 && Driver->World && Driver->World->NetDriver == Driver)
    {
        bInHook = true;

        LARGE_INTEGER Before, After, Frequency;
        QueryPerformanceCounter(&Before);

        __try
        {
            TickSnow();
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            Log("caught a crash in the snow code (code 0x%08X)%s", GetExceptionCode(), ++Faults < 20 ? "; skipped it" : "; too many, the snow stops here");
        }

        QueryPerformanceCounter(&After);
        QueryPerformanceFrequency(&Frequency);
        LogFrames((double)(After.QuadPart - Before.QuadPart) / Frequency.QuadPart);

        bInHook = false;
    }

    TickFlushOG(Driver, DeltaSeconds);
}

// ---------------------------------------------------------------------------------------------------------------
// startup

static BOOL CALLBACK FindGameWindow(HWND Window, LPARAM Out)
{
    DWORD ProcessId = 0;
    DWORD ThreadId = GetWindowThreadProcessId(Window, &ProcessId);

    // the splash screen and the overlays of the other mods have windows on other threads
    wchar_t ClassName[32] = {};
    GetClassNameW(Window, ClassName, 32);

    if (ProcessId == GetCurrentProcessId() && IsWindowVisible(Window) && !GetWindow(Window, GW_OWNER) && !wcscmp(ClassName, L"UnrealWindow"))
    {
        *(DWORD*)Out = ThreadId;
        return FALSE;
    }

    return TRUE;
}

static DWORD WINAPI Startup(LPVOID)
{
    LoadSettings();
    Log("FestivalAuras loaded");

    // The three mods hook some of the same functions, so they start one after the other:
    // 1. the console, it leaves features out (or refuses to start) when it finds functions that are hooked already
    // 2. the auras and the snow
    // 3. the car jump mod, F7 unloads it and that undoes every hook that was put on top of its own
    auto EngineTick = (volatile uint8*)(InSDKUtils::GetImageBase() + 0x189FE98); // the first one the console hooks
    const uint8 Untouched = 0x48;
    const bool bConsole = *EngineTick == Untouched && LoadBundledMod(201, L"RemixConsoleCore.dll");

    if (!bConsole)
        Log("going on without the bundled console");

    // the game's main window belongs to the game thread, which is where the aura work has to run
    for (int Attempt = 0; Attempt < 600 && !GameThreadId; Attempt++)
    {
        EnumWindows(FindGameWindow, (LPARAM)&GameThreadId);

        if (!GameThreadId)
            Sleep(500);
    }

    if (!GameThreadId)
    {
        Log("couldn't find the game window; not starting");
        return 0;
    }

    while (UObject::GObjects->Num() == 0 || !UObject::StaticClass())
        Sleep(500);

    for (int Attempt = 0; bConsole && Attempt < 240 && *EngineTick == Untouched; Attempt++)
        Sleep(500);

    // The car jump mod has to come after the console's window is set up too, or it doesn't get the keys that are picked in the Mods tab.
    auto Console = GetModuleHandleW(L"RemixConsoleCore.dll");
    auto WindowReady = (volatile bool*)Console + 0xEADFC0;

    for (int Attempt = 0; bConsole && Attempt < 120 && !*WindowReady; Attempt++)
        Sleep(500);

    if (bConsole)
        Log("the console %s", *EngineTick == Untouched ? "did not start in time, going on" : *WindowReady ? "is running" : "is running, but has no window yet");

    auto DefaultObject = UObject::StaticClass()->GetDefaultObj();
    auto Address = DefaultObject ? DefaultObject->VTable[Offsets::ProcessEventIdx] : (void*)(InSDKUtils::GetImageBase() + Offsets::ProcessEvent);

    auto Status = MH_Initialize();

    if (Status != MH_OK && Status != MH_ERROR_ALREADY_INITIALIZED)
    {
        Log("MinHook failed to start: %s", MH_StatusToString(Status));
        return 0;
    }

    Status = MH_CreateHook(Address, (void*)ProcessEventHook, (void**)&ProcessEventOG);

    if (Status == MH_OK)
        Status = MH_EnableHook(Address);

    Log("ProcessEvent hook %s (game thread %lu)", Status == MH_OK ? "installed" : MH_StatusToString(Status), GameThreadId);

    auto TickFlush = (void*)(InSDKUtils::GetImageBase() + 0x23CE5C4); // the server project hooks the same one, see NetDriver.cpp
    Status = MH_CreateHook(TickFlush, (void*)TickFlushHook, (void**)&TickFlushOG);

    if (Status == MH_OK)
        Status = MH_EnableHook(TickFlush);

    Log("snow hook %s", Status == MH_OK ? "installed" : MH_StatusToString(Status));

    auto Respawns = (void*)(InSDKUtils::GetImageBase() + 0xC1F6420); // the server project hooks the same one, see BuildingGameplayActorSpawnMachine.cpp
    Status = MH_CreateHook(Respawns, (void*)AreRespawnsActive, (void**)&AreRespawnsActiveOG);

    if (Status == MH_OK)
        Status = MH_EnableHook(Respawns);

    Log("reboots hook %s", Status == MH_OK ? "installed" : MH_StatusToString(Status));

    if (GetModuleHandleW(L"car jumo.dll"))
        Log("the car jump mod is loaded already, not loading the bundled one");
    else
    {
        if (LoadBundledMod(202, L"RemixClient.dll") && bConsole)
            InstallModsTab(Console, GetModuleHandleW(L"RemixClient.dll"));
    }

    return 0;
}

BOOL APIENTRY DllMain(HMODULE Module, DWORD Reason, LPVOID)
{
    if (Reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(Module);

        wchar_t Path[MAX_PATH] = {};
        GetModuleFileNameW(Module, Path, MAX_PATH);
        ModuleDirectory = Path;
        ModuleDirectory.resize(ModuleDirectory.find_last_of(L"\\/") + 1);

        CreateThread(nullptr, 0, Startup, nullptr, 0, nullptr);
    }

    return TRUE;
}
