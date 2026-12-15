#include "pch.h"
#include "Shared.h"
#include "FortniteGame/Plugins/GameFeatures/VictoryCrownsGameplay/Source/VictoryCrownsRuntime/Public/FortControllerComponent_VictoryCrowns.h"
#include "Engine/Source/Runtime/Engine/Public/TimerManager.h"
#include "FortniteGame/Source/FortniteGame/Public/Items/FortInventory.h"
#include "FortniteGame/Source/FortniteGame/Public/Items/FortPickup.h"
#include "FortniteGame/Source/FortniteGame/Public/Quests/FortQuestManager.h"
#include "SDK/SDK/VictoryCrownsAmbienceRuntime_structs.hpp"
#include "Config.h"
#include "ProcessEventHook.h"

INIT_POSTLOAD(UFortControllerComponent_VictoryCrowns);

static UFortControllerComponent_VictoryCrowns* GetVictoryCrownsComponent(AActor* PlayerController)
{
    return (UFortControllerComponent_VictoryCrowns*)PlayerController->GetComponentByClass(UFortControllerComponent_VictoryCrowns::StaticClass());
}

static bool CurrentPlaylistSupportsVictoryCrowns(UFortControllerComponent_VictoryCrowns* Component)
{
    static auto CurrentPlaylistSupportsVictoryCrownsInternal = (bool (*)(void*))(ImageBase + 0xC818DD4);

    return CurrentPlaylistSupportsVictoryCrownsInternal((uint8*)Component + 0xA8);
}

static void GrantCrown(AFortPlayerController* PlayerController)
{
    auto Component = GetVictoryCrownsComponent(PlayerController);
    auto WorldInventory = (AFortInventory*)PlayerController->WorldInventory.ObjectPointer;
    auto Crown = Component ? Component->CrownInventoryItemClass.Get() : nullptr;

    if (!Crown || !WorldInventory || Component->IsCrownInPlayerInventory())
        return;

    GiveItem(WorldInventory, Crown, 1);
}

static void (*BeginPlayOG)(UFortControllerComponent_VictoryCrowns*);
static void BeginPlay(UFortControllerComponent_VictoryCrowns* Component)
{
    BeginPlayOG(Component);

    auto Owner = Component->GetOwner();

    if (!Owner || !Owner->IsA(AFortPlayerControllerAthena::StaticClass()))
        return;

    auto PlayerController = (AFortPlayerControllerAthena*)Owner;

    PlayerController->OnPossessedPawnChanged.Bind(Component, FName(L"HandlePawnChanged"));

    if (auto AircraftComponent = PlayerController->GetAircraftComponent())
    {
        AircraftComponent->OnEnterAircraftEvent.Bind(Component, FName(L"OnEnterAircraft"));
        AircraftComponent->OnExitAircraftEvent.Bind(Component, FName(L"HandleExitAircraft"));
    }

    if (auto GameStateComponent = UWorld::GetWorld()->GameState->GetComponentByClass(UFortGameStateComponent_VictoryCrowns::StaticClass()))
        Component->OnVictoryCrownStatusChanged.Bind(GameStateComponent, FName(L"HandleCrownStatusChanged"));

    if (PlayerController->AthenaProfile)
        Component->OnAthenaProfileInitialized();
    else
        PlayerController->OnMcpProfilesInitializedEvent.Bind(Component, FName(L"OnAthenaProfileInitialized"));
}

static void (*CacheAccountItemDataOG)(UObject*, FFrame&, void*);
static void CacheAccountItemData(UObject* Context, FFrame& Stack, void* Ret)
{
    static auto GetSingleItemInstanceByTemplate = (UFortVictoryCrownAccountItem* (*)(UFortMcpProfile*, const void*))(ImageBase + 0xAD8AE1C);
    static auto GetTemplateId = UMcpItemDefinitionBase::StaticClass()->FindFunction("GetTemplateId");

    CacheAccountItemDataOG(Context, Stack, Ret);

    auto Component = (UFortControllerComponent_VictoryCrowns*)Context;
    auto Owner = Component->GetOwner();
    auto Profile = Owner && Owner->IsA(AFortPlayerControllerAthena::StaticClass()) ? ((AFortPlayerControllerAthena*)Owner)->AthenaProfile : nullptr;

    if (!*(bool*)(ImageBase + 0x12C67B50) || !Profile || !Component->VictoryCrownAccountItemDefinition || !GetTemplateId)
        return;

    FString TemplateId;
    Component->VictoryCrownAccountItemDefinition->ProcessEvent(GetTemplateId, &TemplateId);

    alignas(16) struct { const wchar_t* Data; int32 Len; } TemplateIdView{ TemplateId.CStr(), TemplateId.Num() > 0 ? TemplateId.Num() - 1 : 0 };
    auto Item = TemplateIdView.Len > 0 ? GetSingleItemInstanceByTemplate(Profile, &TemplateIdView) : nullptr;

    TemplateId.Free();

    if (!Item)
        return;

    Component->VictoryCrownAccountData = Item->victory_crown_account_data;
    Component->VictoryCrownAccountData.data_is_valid_for_mcp = true;
    Component->OnRep_VictoryCrownAccountData();
}

static void (*OnAthenaProfileInitializedOG)(UObject*, FFrame&, void*);
static void OnAthenaProfileInitialized(UObject* Context, FFrame& Stack, void* Ret)
{
    OnAthenaProfileInitializedOG(Context, Stack, Ret);

    auto Component = (UFortControllerComponent_VictoryCrowns*)Context;
    auto Owner = Component->GetOwner();

    if (!Owner || !Owner->IsA(AFortPlayerControllerAthena::StaticClass()))
        return;

    Component->CacheAccountItemData();

    if (!Component->VictoryCrownAccountData.has_victory_crown || !*(bool*)(ImageBase + 0x12C67B52) || !CurrentPlaylistSupportsVictoryCrowns(Component))
        return;

    SetActorTimer(Owner, (void*)GrantCrown, *(uint64*)(uint64(Component) + 0x1C8), UFortScalableFloatUtils::GetValueAtLevelWithContext(Component, Component->InitialGrantDelay, 0.f));
}

static void (*HandleExitAircraftOG)(UObject*, FFrame&, void*);
static void HandleExitAircraft(UObject* Context, FFrame& Stack, void* Ret)
{
    auto Component = (UFortControllerComponent_VictoryCrowns*)Context;
    auto ExitingController = *(AController**)Stack.Locals;
    auto bGrantCrown = *(bool*)(uint64(Component) + 0x132) && ExitingController && ExitingController->IsA(AFortPlayerController::StaticClass());

    HandleExitAircraftOG(Context, Stack, Ret);

    if (bGrantCrown)
        GrantCrown((AFortPlayerController*)ExitingController);
}

void GrantVictoryCrownAwards(AFortPlayerControllerAthena* PlayerController)
{
    static auto GetCurrentPlaylistData = (UFortPlaylistAthena* (*)(AFortGameStateAthena*))(ImageBase + 0x4B6DB14);
    static auto FindRow = (FVictoryCrownPlaylistData* (*)(UDataTable*, FName, const wchar_t*, bool))(ImageBase + 0xC16B0BC);

    auto Component = GetVictoryCrownsComponent(PlayerController);
    auto PlayerState = (AFortPlayerStateAthena*)PlayerController->PlayerState;
    auto Playlist = GetCurrentPlaylistData((AFortGameStateAthena*)UWorld::GetWorld()->GameState);

    // winners: Magnesium-style award (crown item, flags sent to the client, Crowned Victory Royale)
    if (PlayerState && PlayerState->Place == 1)
    {
        AwardVictoryCrownWin(PlayerController);
        return;
    }

    // already handled by AwardVictoryCrownWin (crown or Crowned Victory Royale)
    if (!*(bool*)(ImageBase + 0x12C67B51) || !Component || Component->bWonCrownInMatch || Component->bWonRoyalRoyale || !PlayerState || !Playlist || !CurrentPlaylistSupportsVictoryCrowns(Component))
        return;

    auto Row = FindRow(Component->VictoryCrownPlaylistData, Playlist->PlaylistName, L"UFortControllerComponent_VictoryCrowns::WasOwnerQualifyingWinner", false);
    auto& AccountData = Component->VictoryCrownAccountData;

    AccountData.has_victory_crown = Row && PlayerState->Place > 0 && PlayerState->Place <= Row->MaxRankingForCrownAward;

    if (AccountData.has_victory_crown)
    {
        AccountData.total_victory_crowns_bestowed_count++;
        Component->bWonCrownInMatch = true;

        if (Component->IsCrownInPlayerInventory())
        {
            AccountData.total_royal_royales_achieved_count++;
            Component->bWonRoyalRoyale = true;

            if (auto PlayerStateComponent = (UFortPlayerStateComponent_VictoryCrowns*)PlayerState->GetComponentByClass(UFortPlayerStateComponent_VictoryCrowns::StaticClass()))
                PlayerStateComponent->bHasWonRoyalRoyale = true;

            SendStatEvent(PlayerController->GetQuestManager(ESubGame::Athena), PlayerController, EFortQuestObjectiveStatEvent::ComplexCustom, 1, true, nullptr, FGameplayTagContainer(), Component->SourceTagsForRoyalRoyale);

            auto ExternalEmote = (UFortControllerComponent_ExternalEmote*)PlayerController->GetComponentByClass(UFortControllerComponent_ExternalEmote::StaticClass());

            if (*(bool*)(ImageBase + 0x12C67B53) && ExternalEmote)
            {
                FEmoteActionBinding Emote{};
                Emote.EmoteId = UKismetSystemLibrary::GetPrimaryAssetIdFromSoftObjectReference(*(TSoftObjectPtr<UObject>*)&Component->RoyalRoyaleEmoteItemDefinition);

                if (!Emote.EmoteId.PrimaryAssetName.IsNone())
                    ExternalEmote->UncategorizedEmotes.Add(Emote);
            }
        }
    }

    Component->OnRep_VictoryCrownAccountData();
}

// ---- crown wins, ported from Magnesium ----

static void MarkCrownPropertyDirty(UObject* Object, const wchar_t* Property)
{
    if (Object)
        UNetPushModelHelpers::MarkPropertyDirty(Object, FName(Property));
}

static UFortWorldItemDefinition* GetCrownDefinition(UFortControllerComponent_VictoryCrowns* Component)
{
    static const wchar_t* CrownPath = L"/VictoryCrownsGameplay/Items/AGID_VictoryCrown.AGID_VictoryCrown";

    if (Component)
    {
        if (auto Definition = Component->CrownInventoryItemClass.Get())
            return Definition;

        if (auto Loaded = UKismetSystemLibrary::LoadAsset_Blocking(*(TSoftObjectPtr<UObject>*)&Component->CrownInventoryItemClass))
            if (Loaded->IsA(UFortWorldItemDefinition::StaticClass()))
                return (UFortWorldItemDefinition*)Loaded;
    }

    if (auto Found = FindObject<UFortWorldItemDefinition>(CrownPath))
        return Found;

    auto Loaded = UKismetSystemLibrary::LoadAsset_Blocking(UKismetSystemLibrary::Conv_SoftObjPathToSoftObjRef(UKismetSystemLibrary::MakeSoftObjectPath(FString(CrownPath))));
    return Loaded && Loaded->IsA(UFortWorldItemDefinition::StaticClass()) ? (UFortWorldItemDefinition*)Loaded : nullptr;
}

// gives the crown item with the "new item" toast, like a real crown pickup
static UFortWorldItem* GiveCrownItem(AFortPlayerControllerAthena* PlayerController, UFortControllerComponent_VictoryCrowns* Component)
{
    auto Inventory = (AFortInventory*)PlayerController->WorldInventory.ObjectPointer;
    auto Definition = GetCrownDefinition(Component);

    if (!Inventory || !Definition)
    {
        printf("[VictoryCrown] couldn't give crown (inventory %p, definition %p)\n", (void*)Inventory, (void*)Definition);
        return nullptr;
    }

    TArray<FFortItemEntryStateValue> StateValues;
    FFortItemEntryStateValue Toast{};
    Toast.IntValue = 1;
    Toast.StateType = EFortItemEntryState::ShouldShowItemToast;
    StateValues.Add(Toast);

    return GiveItem(Inventory, Definition, 1, 0, 0, true, true, 0, StateValues);
}

// The crowned win screen is picked by the player's own game at the recap: it reads the winner's PlayerState crown
// component (bHasWonRoyalRoyale). Its log said "Unable to determine crowned VR state", i.e. it never got that
// component, so make sure it replicates, and that the GameState's winner (also push-model) actually gets sent.
static UFortPlayerStateComponent_VictoryCrowns* GetReplicatedPlayerStateCrownComponent(AFortPlayerStateAthena* PlayerState)
{
    auto Component = PlayerState ? (UFortPlayerStateComponent_VictoryCrowns*)PlayerState->GetComponentByClass(UFortPlayerStateComponent_VictoryCrowns::StaticClass()) : nullptr;

    if (!Component)
        return nullptr;

    if (!Component->bReplicates)
    {
        Component->SetIsReplicated(true);
    }

    PlayerState->ForceNetUpdate();
    return Component;
}

static void PublishCrownWinner(AFortPlayerStateAthena* WinnerState)
{
    auto GameState = (AFortGameStateAthena*)UWorld::GetWorld()->GameState;

    if (!GameState || !WinnerState)
        return;

    GameState->WinningTeam = WinnerState->TeamIndex;
    GameState->WinningPlayerState = WinnerState;
    MarkCrownPropertyDirty(GameState, L"WinningTeam");
    MarkCrownPropertyDirty(GameState, L"WinningPlayerState");
    GameState->OnRep_WinningTeam();
    GameState->OnRep_WinningPlayerState();
    GameState->ForceNetUpdate();
}

// The game keeps a replicated list of crown bearers (GameState crown component). didy hands crowns out itself, so
// the game never hears about it: tell its own handler, the same one the crown item normally triggers.
static void RegisterCrownBearer(AFortPlayerControllerAthena* PlayerController, UFortControllerComponent_VictoryCrowns* Component, const UFortItem* CrownItem, const char* Why)
{
    auto PlayerState = PlayerController ? (AFortPlayerStateAthena*)PlayerController->PlayerState : nullptr;
    auto GameState = UWorld::GetWorld()->GameState;

    if (!PlayerState || !GameState)
        return;

    if (!CrownItem && Component)
        CrownItem = Component->GetCrownInPlayerInventory();

    auto GameStateComponent = (UFortGameStateComponent_VictoryCrowns*)GameState->GetComponentByClass(UFortGameStateComponent_VictoryCrowns::StaticClass());

    if (!GameStateComponent)
    {
        return;
    }

    bool bWasBearer = GameStateComponent->IsCrownBearer(PlayerState);

    if (CrownItem && !bWasBearer)
    {
        GameStateComponent->HandleCrownStatusChanged(PlayerController, CrownItem);
        MarkCrownPropertyDirty(GameStateComponent, L"CrownBearerPlayerStates");
        GameState->ForceNetUpdate();
    }
}

// Per match: who held a crown right before the final elimination (Magnesium's pre-death snapshot), and who has
// already been awarded (with whether it was a Crowned Victory Royale). Keyed by controller object index.
// what the win screen needs, taken from the game's own (blocked) win messages
struct FPendingCrownedWin
{
    APawn* Pawn = nullptr;
    int32 PawnIndex = -1;
    const UFortWeaponItemDefinition* Weapon = nullptr;
    EDeathCause DeathCause{};
};

static std::unordered_map<int32, FPendingCrownedWin> PendingCrownedWins; // controller index -> win info
static std::unordered_map<int32, ULONGLONG> CrownedWinWindows; // controller index -> window end

static std::unordered_map<int32, uint64> WinReplayTimers;
static UWorld* CrownStateWorld = nullptr;
static std::unordered_map<int32, bool> CrownHeldBeforeWin;
static std::unordered_map<int32, bool> CrownAwarded;

static void ResetCrownStateIfNewWorld()
{
    auto World = UWorld::GetWorld();

    if (World == CrownStateWorld)
        return;

    CrownStateWorld = World;
    CrownHeldBeforeWin.clear();
    CrownAwarded.clear();
    CrownedWinWindows.clear();
    PendingCrownedWins.clear();
    WinReplayTimers.clear();
}

void SnapshotCrownHolders();

// Magnesium: decide the win before the game processes the final elimination, so the client already has the
// Crowned Victory Royale state when its win screen starts. Victim = the player about to be removed.
void PrepareCrownWinBeforeFinalElimination(AFortGameModeAthena* GameMode, AFortPlayerStateAthena* Victim)
{
    auto GameState = (AFortGameStateAthena*)GameMode->GameState;
    auto Playlist = GameState ? GameState->CurrentPlaylistInfo.BasePlaylist : nullptr;

    if (!Victim || !Playlist)
        return;

    SnapshotCrownHolders();

    int32 VictimTeamIndex = Victim->TeamIndex - Playlist->DefaultFirstTeam;
    int32 OtherTeamsAlive = 0, WinnerTeamIndex = -1;

    for (int32 i = 0; i < GameMode->TeamAlivePlayers.Num(); i++)
    {
        if (i == VictimTeamIndex || GameMode->TeamAlivePlayers[i] <= 0)
            continue;

        OtherTeamsAlive++;
        WinnerTeamIndex = i;
    }

    // the victim's team is down to its last player (this one) and exactly one other team is left
    bool bVictimTeamOut = !GameMode->TeamAlivePlayers.IsValidIndex(VictimTeamIndex) || GameMode->TeamAlivePlayers[VictimTeamIndex] <= 1;

    if (!bVictimTeamOut || OtherTeamsAlive != 1)
        return;

    auto WinningTeam = (uint8)(WinnerTeamIndex + Playlist->DefaultFirstTeam);

    for (auto& Player : GameState->PlayerArray)
    {
        auto PlayerState = (AFortPlayerStateAthena*)Player;

        if (PlayerState && PlayerState->IsA(AFortPlayerStateAthena::StaticClass()) && !PlayerState->bIsABot && PlayerState->TeamIndex == WinningTeam &&
            PlayerState->Owner && PlayerState->Owner->IsA(AFortPlayerControllerAthena::StaticClass()))
        {
            AwardVictoryCrownWin((AFortPlayerControllerAthena*)PlayerState->Owner);
            return;
        }
    }
}

void SnapshotCrownHolders()
{
    ResetCrownStateIfNewWorld();

    auto GameState = (AFortGameStateAthena*)UWorld::GetWorld()->GameState;

    if (!GameState)
        return;

    for (auto& Player : GameState->PlayerArray)
    {
        auto PlayerState = (AFortPlayerStateAthena*)Player;

        if (!PlayerState || !PlayerState->IsA(AFortPlayerStateAthena::StaticClass()) || PlayerState->bIsABot)
            continue;

        auto Owner = PlayerState->Owner;

        if (!Owner || !Owner->IsA(AFortPlayerControllerAthena::StaticClass()))
            continue;

        auto Component = GetVictoryCrownsComponent(Owner);
        auto Index = Owner->GetIndex();

        if (Component && !CrownAwarded.contains(Index))
            CrownHeldBeforeWin[Index] = Component->IsCrownInPlayerInventory();
    }
}

// ---- the crowned win screen (Magnesium: set the crown state first, send the win messages a moment later) ----
// The game sends its own "you won" messages during the final elimination, in the same frame the crowned state is
// set, so the client shows the normal win screen. For a crowned winner those early messages are blocked (not saved
// or re-sent: re-sending them crashed), and fresh ones are sent from a world timer a moment later, like Magnesium.

static bool bSendingCrownedWin = false;
constexpr float WinScreenDelaySeconds = 0.4f;

static void SendCrownedWinScreen(AFortPlayerControllerAthena* Controller)
{
    if (!Controller)
        return;

    auto Index = Controller->GetIndex();
    WinReplayTimers.erase(Index);

    auto Found = PendingCrownedWins.find(Index);

    if (Found == PendingCrownedWins.end())
        return;

    auto Win = Found->second;
    PendingCrownedWins.erase(Found);

    APawn* Pawn = Win.Pawn && UObject::GObjects->GetByIndex(Win.PawnIndex) == (UObject*)Win.Pawn ? Win.Pawn : (APawn*)Controller->MyFortPawn;

    bSendingCrownedWin = true;
    Controller->PlayWinEffects(Pawn, Win.Weapon, Win.DeathCause, false, ERoundVictoryAnimation::Default);
    Controller->ClientNotifyWon(Pawn, Win.Weapon, Win.DeathCause);
    Controller->ClientNotifyTeamWon(Pawn, Win.Weapon, Win.DeathCause);
    bSendingCrownedWin = false;
}

static bool WinRpcFilter(void* ObjectPtr, void* FunctionPtr, void* Params)
{
    if (bSendingCrownedWin || CrownedWinWindows.empty())
        return false;

    static UFunction* WinFunctions[3]{};
    static bool bResolved = false;

    if (!bResolved)
    {
        bResolved = true;
        auto Class = AFortPlayerControllerAthena::StaticClass();
        WinFunctions[0] = Class->FindFunction("ClientNotifyWon");
        WinFunctions[1] = Class->FindFunction("ClientNotifyTeamWon");
        WinFunctions[2] = Class->FindFunction("PlayWinEffects");
    }

    auto Function = (UFunction*)FunctionPtr;

    if (!Function || (Function != WinFunctions[0] && Function != WinFunctions[1] && Function != WinFunctions[2]))
        return false;

    auto Object = (UObject*)ObjectPtr;
    auto Index = Object->GetIndex();
    auto Window = CrownedWinWindows.find(Index);

    if (Window == CrownedWinWindows.end() || GetTickCount64() > Window->second)
        return false;

    // all three start with (FinisherPawn, FinishingWeapon, DeathCause); keep the latest that names a finisher
    auto& Win = PendingCrownedWins[Index];

    if (Params)
    {
        struct FWinArgs { APawn* FinisherPawn; const UFortWeaponItemDefinition* FinishingWeapon; EDeathCause DeathCause; };
        auto Args = (FWinArgs*)Params;

        if (Args->FinisherPawn || !Win.Pawn)
        {
            Win.Pawn = Args->FinisherPawn;
            Win.PawnIndex = Args->FinisherPawn ? Args->FinisherPawn->GetIndex() : -1;
            Win.Weapon = Args->FinishingWeapon;
            Win.DeathCause = Args->DeathCause;
        }
    }

    if (!WinReplayTimers.contains(Index) && Object->IsA(AFortPlayerControllerAthena::StaticClass()))
    {
        WinReplayTimers[Index] = 0;
        SetActorTimer((AActor*)Object, (void*)SendCrownedWinScreen, WinReplayTimers[Index], WinScreenDelaySeconds);
    }

    return true;
}

void TickDeferredWinRpcs()
{
}

// returns true for a Crowned Victory Royale (won while already holding a crown)
static bool ApplyCrownWin(AFortPlayerControllerAthena* PlayerController)
{
    ResetCrownStateIfNewWorld();

    auto ControllerIndex = PlayerController->GetIndex();

    if (auto Done = CrownAwarded.find(ControllerIndex); Done != CrownAwarded.end())
        return Done->second;

    auto Component = GetVictoryCrownsComponent(PlayerController);
    auto PlayerState = (AFortPlayerStateAthena*)PlayerController->PlayerState;

    if (!PlayerState)
        return false;

    if (!Component)
    {
        // no crown component on this controller (crown plugin not running): still hand over the crown item
        auto Inventory = (AFortInventory*)PlayerController->WorldInventory.ObjectPointer;
        auto Definition = GetCrownDefinition(nullptr);
        bool bHasCrown = false;

        if (Inventory && Definition)
            for (auto Item : Inventory->Inventory.ItemInstances)
                if (Item && Item->ItemEntry.ItemDefinition == Definition)
                    bHasCrown = true;

        if (!bHasCrown)
            GiveCrownItem(PlayerController, nullptr);

        CrownAwarded[ControllerIndex] = false;
        return false;
    }

    // the game may already have flagged the win itself (without telling the client), so don't trust those flags:
    // a Crowned Victory Royale = they held a crown before the final elimination
    auto& AccountData = Component->VictoryCrownAccountData;
    auto Snapshot = CrownHeldBeforeWin.find(ControllerIndex);
    bool bRoyalRoyale = Snapshot != CrownHeldBeforeWin.end() ? Snapshot->second : Component->IsCrownInPlayerInventory();
    CrownAwarded[ControllerIndex] = bRoyalRoyale;

    if (bRoyalRoyale)
        CrownedWinWindows[ControllerIndex] = GetTickCount64() + 3000; // hold back the win screen RPCs that follow

    AccountData.has_victory_crown = true;
    AccountData.total_victory_crowns_bestowed_count++;

    if (bRoyalRoyale)
    {
        // Crowned Victory Royale
        AccountData.total_royal_royales_achieved_count++;

        Component->bWonCrownInMatch = false;
        Component->bWonRoyalRoyale = true;
        MarkCrownPropertyDirty(Component, L"bWonCrownInMatch");
        MarkCrownPropertyDirty(Component, L"bWonRoyalRoyale");
        Component->OnRep_WonRoyalRoyale();

        RegisterCrownBearer(PlayerController, Component, nullptr, "crowned win");
        PublishCrownWinner(PlayerState);

        if (auto PlayerStateComponent = GetReplicatedPlayerStateCrownComponent(PlayerState))
        {
            PlayerStateComponent->bHasWonRoyalRoyale = true;
            MarkCrownPropertyDirty(PlayerStateComponent, L"bHasWonRoyalRoyale");
        }

        SendStatEvent(PlayerController->GetQuestManager(ESubGame::Athena), PlayerController, EFortQuestObjectiveStatEvent::ComplexCustom, 1, true, nullptr, FGameplayTagContainer(), Component->SourceTagsForRoyalRoyale);

        auto ExternalEmote = (UFortControllerComponent_ExternalEmote*)PlayerController->GetComponentByClass(UFortControllerComponent_ExternalEmote::StaticClass());

        if (*(bool*)(ImageBase + 0x12C67B53) && ExternalEmote)
        {
            FEmoteActionBinding Emote{};
            Emote.EmoteId = UKismetSystemLibrary::GetPrimaryAssetIdFromSoftObjectReference(*(TSoftObjectPtr<UObject>*)&Component->RoyalRoyaleEmoteItemDefinition);

            if (!Emote.EmoteId.PrimaryAssetName.IsNone())
                ExternalEmote->UncategorizedEmotes.Add(Emote);
        }
    }
    else
    {
        // first win: hand over a crown to carry into the next match (unless the game already did)
        if (!Component->IsCrownInPlayerInventory())
            GiveCrownItem(PlayerController, Component);

        Component->bWonCrownInMatch = true;
        MarkCrownPropertyDirty(Component, L"bWonCrownInMatch");
        Component->OnRep_WonCrownInMatch();
    }

    MarkCrownPropertyDirty(Component, L"VictoryCrownAccountData");
    Component->OnRep_VictoryCrownAccountData();

    PlayerController->ForceNetUpdate();
    PlayerState->ForceNetUpdate();

    return bRoyalRoyale;
}

bool AwardVictoryCrownWin(AFortPlayerControllerAthena* Winner)
{
    auto WinnerState = Winner ? (AFortPlayerStateAthena*)Winner->PlayerState : nullptr;
    auto GameState = (AFortGameStateAthena*)UWorld::GetWorld()->GameState;

    if (!WinnerState || !GameState)
        return false;

    bool bAnyRoyalRoyale = false;

    // every human on the winning team
    for (auto& Player : GameState->PlayerArray)
    {
        auto PlayerState = (AFortPlayerStateAthena*)Player;

        if (!PlayerState || !PlayerState->IsA(AFortPlayerStateAthena::StaticClass()) || PlayerState->bIsABot)
            continue;

        if (PlayerState != WinnerState && PlayerState->TeamIndex != WinnerState->TeamIndex)
            continue;

        auto Owner = PlayerState->Owner;

        if (Owner && Owner->IsA(AFortPlayerControllerAthena::StaticClass()))
            bAnyRoyalRoyale |= ApplyCrownWin((AFortPlayerControllerAthena*)Owner);
    }

    return bAnyRoyalRoyale;
}

// Wins that don't come from a player's kill (last enemy dies to storm, falls, gets killed by a bot...) never reach
// ReportElimination's winner branch, so the winning team is also picked up here, once a second.
// ---- bot crowns: a small chance (BotCrownChance) for a bot to carry a crown ----

static UFortGameStateComponent_VictoryCrowns* GetGameStateCrownComponent()
{
    auto World = UWorld::GetWorld();
    auto GameState = World ? World->GameState : nullptr;
    return GameState ? (UFortGameStateComponent_VictoryCrowns*)GameState->GetComponentByClass(UFortGameStateComponent_VictoryCrowns::StaticClass()) : nullptr;
}

// The game's crown handler (HandleCrownStatusChanged) only takes player controllers, so bots go on the replicated
// crown bearer list by hand.
static void SetBotCrownBearer(AFortPlayerStateAthena* PlayerState, bool bBearer)
{
    auto Component = GetGameStateCrownComponent();

    if (!Component || !PlayerState)
        return;

    auto& Bearers = Component->CrownBearerPlayerStates;
    int32 Found = -1;

    for (int32 i = 0; i < Bearers.Num(); i++)
    {
        if (Bearers[i] == PlayerState)
        {
            Found = i;
            break;
        }
    }

    if (bBearer == (Found != -1))
        return;

    if (bBearer)
        Bearers.Add(PlayerState);
    else
        Bearers.Remove(Found);

    MarkCrownPropertyDirty(Component, L"CrownBearerPlayerStates");
    Component->OnRep_CrownBearerPlayerStates();
    UWorld::GetWorld()->GameState->ForceNetUpdate();
}

static UFortWorldItem* FindCrownItem(AFortInventory* Inventory, UFortWorldItemDefinition* Definition)
{
    for (auto Item : Inventory->Inventory.ItemInstances)
        if (Item && Item->ItemEntry.ItemDefinition == Definition)
            return Item;

    return nullptr;
}

static bool GiveBotCrown(AFortAthenaAIBotController* Controller)
{
    auto Inventory = (AFortInventory*)Controller->Inventory.ObjectPointer;
    auto Definition = GetCrownDefinition(nullptr);
    auto PlayerState = (AFortPlayerStateAthena*)Controller->PlayerState;

    if (!Inventory || !Definition || !PlayerState)
        return false;

    if (!FindCrownItem(Inventory, Definition) && !GiveItem(Inventory, Definition, 1, 0, 0, false, true))
        return false;

    SetBotCrownBearer(PlayerState, true);
    return true;
}

// a bot's crown drops where it died, like a player's (call before its inventory is dropped or cleared)
void DropBotCrown(AFortAthenaAIBotController* Controller, AFortPawn* Pawn)
{
    auto Inventory = Controller ? (AFortInventory*)Controller->Inventory.ObjectPointer : nullptr;
    auto Definition = Inventory ? GetCrownDefinition(nullptr) : nullptr;
    auto Crown = Definition ? FindCrownItem(Inventory, Definition) : nullptr;

    if (!Crown)
        return;

    auto ItemGuid = Crown->ItemEntry.ItemGuid;
    Remove(Inventory, ItemGuid);

    if (Pawn)
        SpawnPickup(Pawn->K2_GetActorLocation(), Definition, 1, 0, EFortPickupSourceTypeFlag::Player, EFortPickupSpawnSource::BotElimination, Pawn);

    auto PlayerState = (AFortPlayerStateAthena*)Controller->PlayerState;
    SetBotCrownBearer(PlayerState, false);
}

// once for each bot pawn that's out of the bus (or once the bus is gone), so the bus can't take the crown away;
// a bot that comes back (Reload) rolls again
static void TickBotCrowns(AFortGameStateAthena* GameState, EAthenaGamePhase Phase)
{
    static UWorld* BotCrownWorld = nullptr;
    static std::unordered_set<int32> RolledBotPawns;

    if (UWorld::GetWorld() != BotCrownWorld)
    {
        BotCrownWorld = UWorld::GetWorld();
        RolledBotPawns.clear();
    }

    if (BotCrownChance <= 0.f || Phase < EAthenaGamePhase::Aircraft || Phase >= EAthenaGamePhase::EndGame)
        return;

    for (auto& Player : GameState->PlayerArray)
    {
        auto PlayerState = (AFortPlayerStateAthena*)Player;

        if (!PlayerState || !PlayerState->IsA(AFortPlayerStateAthena::StaticClass()) || !PlayerState->bIsABot)
            continue;

        if (!PlayerState->bHasEverSkydivedFromBus && Phase < EAthenaGamePhase::SafeZones)
            continue;

        auto Owner = PlayerState->Owner;

        if (!Owner || !Owner->IsA(AFortAthenaAIBotController::StaticClass()))
            continue;

        auto Controller = (AFortAthenaAIBotController*)Owner;
        auto Pawn = Controller->PlayerBotPawn;

        if (!Controller->bIsAnAthenaGameParticipant || !Controller->Inventory.ObjectPointer || !Pawn || Pawn->bIsDying || Pawn->GetHealth() <= 0.f)
            continue;

        if (!RolledBotPawns.insert(Pawn->GetIndex()).second)
            continue;

        if (float(rand() % 10000) / 100.f < BotCrownChance)
            GiveBotCrown(Controller);
    }
}

void TickVictoryCrowns()
{
    static ULONGLONG NextCheck = 0;
    static UWorld* LastWorld = nullptr;
    static std::unordered_set<uint8> AwardedTeams;

    auto Now = GetTickCount64();

    if (Now < NextCheck)
        return;

    NextCheck = Now + 1000;

    auto World = UWorld::GetWorld();

    if (World != LastWorld)
    {
        LastWorld = World;
        AwardedTeams.clear();
    }

    auto GameState = World ? (AFortGameStateAthena*)World->GameState : nullptr;

    if (!GameState)
        return;

    // crown slomo (Magnesium): every human gets a crown once they've left the bus (each new pawn, so Reload
    // respawns get one too), so a win is always a Crowned Victory Royale
    static std::unordered_set<int32> CrownedPawns;

    if (World != CrownStateWorld)
        CrownedPawns.clear();

    ResetCrownStateIfNewWorld();

    auto PhaseLogic = (UFortGameStateComponent_BattleRoyaleGamePhaseLogic*)GameState->GetComponentByClass(UFortGameStateComponent_BattleRoyaleGamePhaseLogic::StaticClass());
    auto Phase = PhaseLogic ? PhaseLogic->GamePhase : EAthenaGamePhase::SafeZones;

    if (bCrownEveryone && Phase >= EAthenaGamePhase::Aircraft && Phase < EAthenaGamePhase::EndGame)
    {
        for (auto& Player : GameState->PlayerArray)
        {
            auto PlayerState = (AFortPlayerStateAthena*)Player;

            if (!PlayerState || !PlayerState->IsA(AFortPlayerStateAthena::StaticClass()) || PlayerState->bIsABot)
                continue;

            auto Owner = PlayerState->Owner;

            if (!Owner || !Owner->IsA(AFortPlayerControllerAthena::StaticClass()))
                continue;

            auto PlayerController = (AFortPlayerControllerAthena*)Owner;
            auto Pawn = PlayerController->MyFortPawn;

            if (!Pawn || Pawn->bIsDying || Pawn->GetHealth() <= 0.f || PlayerController->IsInAircraft())
                continue;

            if (!CrownedPawns.insert(Pawn->GetIndex()).second)
                continue;

            auto Component = GetVictoryCrownsComponent(PlayerController);

            if (Component && Component->IsCrownInPlayerInventory())
                continue;

            if (auto Crown = GiveCrownItem(PlayerController, Component))
            {
                RegisterCrownBearer(PlayerController, Component, Crown, "giveaway");
                GetReplicatedPlayerStateCrownComponent(PlayerState);
            }
        }
    }

    TickBotCrowns(GameState, Phase);

    for (auto& Player : GameState->PlayerArray)
    {
        auto PlayerState = (AFortPlayerStateAthena*)Player;

        if (!PlayerState || !PlayerState->IsA(AFortPlayerStateAthena::StaticClass()) || PlayerState->bIsABot || PlayerState->Place != 1)
            continue;

        if (!AwardedTeams.insert(PlayerState->TeamIndex).second)
            continue;

        auto Owner = PlayerState->Owner;

        if (Owner && Owner->IsA(AFortPlayerControllerAthena::StaticClass()))
        {
            AwardVictoryCrownWin((AFortPlayerControllerAthena*)Owner);
        }
    }
}

void UFortControllerComponent_VictoryCrowns__PostLoad()
{
    PumpkinProjectile::PreProcessEventFilter = WinRpcFilter;

    Hook<UFortControllerComponent_VictoryCrowns>(uint32(0x78), BeginPlay, BeginPlayOG);
    ExecHook(UFortControllerComponent_VictoryCrowns::StaticClass()->FindFunction("CacheAccountItemData"), CacheAccountItemData, CacheAccountItemDataOG);
    ExecHook(UFortControllerComponent_VictoryCrowns::StaticClass()->FindFunction("OnAthenaProfileInitialized"), OnAthenaProfileInitialized, OnAthenaProfileInitializedOG);
    ExecHook(UFortControllerComponent_VictoryCrowns::StaticClass()->FindFunction("HandleExitAircraft"), HandleExitAircraft, HandleExitAircraftOG);
}
