#include "pch.h"
#include "Shared.h"
#include "Config.h"
#include "FortniteGame/Source/FortniteGame/Public/Athena/FortPlayerControllerAthena.h"
#include "FortniteGame/Plugins/GameFeatures/VictoryCrownsGameplay/Source/VictoryCrownsRuntime/Public/FortControllerComponent_VictoryCrowns.h"
#include "FortniteGame/Source/FortniteGame/Public/Athena/ControllerComponents/FortControllerComponent_TournamentStatsTracker.h"
#include "FortniteGame/Source/FortniteGame/Public/Building/BuildingGameplayActorSpawnMachine.h"
#include "FortniteGame/Source/FortniteGame/Public/FortKismetLibrary.h"
#include "FortniteGame/Source/FortniteGame/Public/Items/FortInventory.h"
#include "FortniteGame/Source/FortniteGame/Public/Items/FortPickup.h"
#include "FortniteGame/Source/FortniteGame/Public/Quests/FortQuestManager.h"
#include "FortniteGame/Source/FortniteAI/Public/AI/FortAthenaAIBotController.h"
#include "FortniteGame/Source/FortniteGame/Public/Components/FortControllerComponent_IndicatedActorManagement.h"
#include "ProcessEventHook.h"
#include "CheatItemAliases.h"
#include "SDK/SDK/CosmeticShoesRuntime_classes.hpp"
#include "SDK/SDK/BlastBerryRuntime_classes.hpp"
#include "SDK/SDK/DaySequence_classes.hpp"

INIT_POSTLOAD(AFortPlayerControllerAthena);
extern bool bProjectileReplacement;
void UpdateFlareMarkers();
void UpdatePlayerMapIcons();
void TickVehicleBumps();
void DisableBotZiplines();
static void TickPendingWinNotifications();

// Frees destroyed objects every GarbageCollectionSeconds (didy had collection switched off for the whole match).
static ULONGLONG NextGarbageCollection = 0;

static void CollectGarbageNow()
{
    PumpkinProjectile::ClearObjectCaches();
    UKismetSystemLibrary::CollectGarbage(); // runs at the end of this frame
    NextGarbageCollection = GetTickCount64() + (ULONGLONG)(std::max)(GarbageCollectionSeconds, 1) * 1000;
}

static void TickGarbageCollection()
{
    if (GarbageCollectionSeconds <= 0)
        return;

    auto Now = GetTickCount64();

    if (NextGarbageCollection == 0)
        NextGarbageCollection = Now + (ULONGLONG)GarbageCollectionSeconds * 1000;
    else if (Now >= NextGarbageCollection)
        CollectGarbageNow();
}
bool ActivateGameFeaturePlugin(const std::wstring& NameOrUrl);
void ListGameFeaturePlugins(std::vector<std::tuple<std::wstring, std::wstring, bool>>& Out);
static UObject* LoadAssetByPath(const wchar_t* Path);
extern bool bVehicleBumps;
extern bool bVehicleBumpDamage;
extern double VehicleBumpMinSpeedKmh;
extern double VehicleBumpForce;
extern double VehicleBumpBoatUp;
extern double VehicleBumpFallMinMeters;
extern double VehicleBumpFallMaxMeters;
void SetPlayerMapIconsEnabled(bool bEnabled);
extern bool bPlayerMapIcons;
static void (*GetPlayerViewPointOG)(AFortPlayerControllerAthena*, FVector&, FRotator&);
static void (*OnPawnDiedOG)(AFortPlayerControllerAthena*, AFortPawn*, float, const FGameplayTagContainer&, const FGameplayEffectContextHandle&, AController*, AActor*, AActor*);

static std::optional<UFortItemDefinition*> CachedDefaultPickaxe;
static std::optional<UFortItemDefinition*> CachedWallBuild;
static std::optional<UFortItemDefinition*> CachedFloorBuild;
static std::optional<UFortItemDefinition*> CachedStairBuild;
static std::optional<UFortItemDefinition*> CachedConeBuild;
static std::optional<UFortItemDefinition*> CachedEditTool;

static std::optional<UClass*> CachedOutsideSafeZoneEffect;

static void InitializePlayerGameplayAbilities(AFortPlayerControllerAthena* PlayerController)
{
    static auto InitializePlayerGameplayAbilities_ = (void (*)(void*))(ImageBase + 0x9A8894C);

    if (auto Interface = PlayerController->PlayerState->GetInterface(IFortAbilitySystemInterface::StaticClass()))
        InitializePlayerGameplayAbilities_(Interface);
}
static void GetPlayerViewPoint(AFortPlayerControllerAthena* PlayerController, FVector& Location, FRotator& Rotation)
{
    UpdateFlareMarkers();
    UpdatePlayerMapIcons();
    PumpkinProjectile::SyncHitboxVelocities();
    TickVehicleBumps();
    DisableBotZiplines();
    TickGarbageCollection();
    TickPendingWinNotifications();
    TickVictoryCrowns();
    if (auto ViewTarget = PlayerController->GetViewTarget())
    {
        ViewTarget->GetActorEyesViewPoint(&Location, &Rotation);
        return;
    }

    GetPlayerViewPointOG(PlayerController, Location, Rotation);
}

// Kicks (UCosmeticShoesItemDefinition) set up a shoe mesh/anim that touches render resources. The server runs
// headless, so applying them crashes its rendering thread (null read at 0x18). Keep them off the server's copy.
static bool IsKicks(UObject* Item)
{
    return Item && Item->IsA(UCosmeticShoesItemDefinition::StaticClass());
}

static void StripKicks(FCosmeticLoadout& Loadout)
{
    auto& Slots = Loadout.Slots;
    int32 Kept = 0;

    for (int32 i = 0; i < Slots.Num(); i++)
    {
        auto Item = Slots[i].EquippedItemDefinitionObject;

        if (IsKicks(Item))
            continue;

        if (Kept != i)
            memcpy((void*)&Slots[Kept], (void*)&Slots[i], sizeof(FCosmeticLoadoutSlot));

        Kept++;
    }

    // removed slots are dropped from the count, never destructed twice
    Slots.NumElements = Kept;
}

static void StripKicks(AFortPlayerControllerAthena* PlayerController)
{
    PlayerController->CosmeticLoadoutPC.Shoes = nullptr;

    if (auto CosmeticLoadout = PlayerController->CosmeticLoadoutComponent)
        CosmeticLoadout->CachedAthenaLoadout.Shoes = nullptr;
}

// The team list (and other player-portrait UI) shows the PlayerState's cached character, not the pawn's skin.
// The game normally fills it in while applying the loadout; our loadout handling replaces that, so do it here.
static void UpdateCachedLoadoutCharacter(AFortPlayerControllerAthena* PlayerController)
{
    auto PlayerState = (AFortPlayerStateAthena*)PlayerController->PlayerState;

    if (!PlayerState)
        return;

    UAthenaCharacterItemDefinition* Character = nullptr;

    if (auto CosmeticLoadout = PlayerController->CosmeticLoadoutComponent)
        Character = CosmeticLoadout->CachedAthenaLoadout.Character;

    if (!Character)
        Character = PlayerController->CosmeticLoadoutPC.Character;

    if (!Character)
        return;

    static auto CachedLoadoutCharacterInfoName = FName(L"CachedLoadoutCharacterInfo");

    PlayerState->CachedLoadoutCharacterInfo.CachedLoadoutCharacterUngated = Character;
    UNetPushModelHelpers::MarkPropertyDirty(PlayerState, CachedLoadoutCharacterInfoName);
}

static void ApplyCosmeticLoadoutToPawn(AFortPlayerControllerAthena* PlayerController, APawn* Pawn)
{
    StripKicks(PlayerController);
    UpdateCachedLoadoutCharacter(PlayerController);

    if (!Pawn || !Pawn->IsA(AFortPlayerPawnAthena::StaticClass()) || !PlayerController->CosmeticLoadoutPC.Character)
        return;

    ((void (*)(APawn*, const FFortAthenaLoadout*, bool, UObject*))Pawn->VTable[0x29E])(Pawn, &PlayerController->CosmeticLoadoutPC, true, nullptr);
}

static AFortPlayerControllerAthena* GetPlayerControllerAthena(AFortPlayerStateAthena* PlayerState)
{
    return PlayerState && PlayerState->Owner && PlayerState->Owner->IsA(AFortPlayerControllerAthena::StaticClass()) ? (AFortPlayerControllerAthena*)PlayerState->Owner : nullptr;
}

void RemoveDroppableEntries(AFortInventory* WorldInventory)
{
    std::vector<FGuid> GuidsToRemove;

    for (auto& Entry : WorldInventory->Inventory.ReplicatedEntries)
    {
        if (CanBeDropped((UFortItemDefinition*)Entry.ItemDefinition))
            GuidsToRemove.push_back(Entry.ItemGuid);
    }

    for (auto& Guid : GuidsToRemove)
        Remove(WorldInventory, Guid);
}

struct FLateGameItem
{
    UFortItemDefinition* ItemDefinition;
    int32 Count;
    float Weight;
};

struct FLateGamePool
{
    std::vector<FLateGameItem> Shotguns;
    std::vector<FLateGameItem> Rifles;
    std::vector<FLateGameItem> Utilities;
    std::vector<FLateGameItem> Heals;
    std::vector<FLateGameItem> Traps;
    std::vector<FLateGameItem> Ammo;
};

static void AddLateGameItem(std::vector<FLateGameItem>& Items, UFortItemDefinition* ItemDefinition, int32 Count, float Weight)
{
    for (auto& Item : Items)
    {
        if (Item.ItemDefinition != ItemDefinition)
            continue;

        Item.Count = (std::max)(Item.Count, Count);
        Item.Weight += Weight;
        return;
    }

    Items.push_back({ ItemDefinition, Count, Weight });
}

static FLateGamePool LateGamePool;
static bool bLateGamePoolBuilt = false;

static FLateGamePool& GetLateGamePool()
{
    if (bLateGamePoolBuilt)
        return LateGamePool;

    bLateGamePoolBuilt = true;

    auto LightAmmo = FindObject<UFortWorldItemDefinition>(L"/Game/Athena/Items/Ammo/AthenaAmmoDataBulletsLight.AthenaAmmoDataBulletsLight");
    auto MediumAmmo = FindObject<UFortWorldItemDefinition>(L"/Game/Athena/Items/Ammo/AthenaAmmoDataBulletsMedium.AthenaAmmoDataBulletsMedium");
    auto HeavyAmmo = FindObject<UFortWorldItemDefinition>(L"/Game/Athena/Items/Ammo/AthenaAmmoDataBulletsHeavy.AthenaAmmoDataBulletsHeavy");
    auto ShellsAmmo = FindObject<UFortWorldItemDefinition>(L"/Game/Athena/Items/Ammo/AthenaAmmoDataShells.AthenaAmmoDataShells");

    for (auto& [PackageId, Packages] : LootPackageMap)
    {
        for (auto Package : Packages)
        {
            if (!Package || Package->Weight <= 0.f || Package->LootPackageCall.Num() > 1)
                continue;

            auto ItemDefinition = Package->ItemDefinition.Get();

            if (!ItemDefinition)
                continue;

            auto Count = Package->Count > 0 ? Package->Count : 1;

            if (ItemDefinition->IsA(UFortAmmoItemDefinition::StaticClass()))
                AddLateGameItem(LateGamePool.Ammo, ItemDefinition, Count, Package->Weight);
            else if (ItemDefinition->ItemType == EFortItemType::Trap)
                AddLateGameItem(LateGamePool.Traps, ItemDefinition, Count, Package->Weight);
            else if (ItemDefinition->ItemType == EFortItemType::Consumable)
                AddLateGameItem(LateGamePool.Heals, ItemDefinition, Count, Package->Weight);
            else if (ItemDefinition->IsA(UFortWeaponRangedItemDefinition::StaticClass()))
            {
                auto AmmoDefinition = ((UFortWorldItemDefinition*)ItemDefinition)->GetAmmoWorldItemDefinition_BP();

                if (AmmoDefinition && AmmoDefinition == ShellsAmmo)
                    AddLateGameItem(LateGamePool.Shotguns, ItemDefinition, 1, Package->Weight);
                else if (AmmoDefinition && AmmoDefinition == MediumAmmo)
                    AddLateGameItem(LateGamePool.Rifles, ItemDefinition, 1, Package->Weight);
                else if (AmmoDefinition && (AmmoDefinition == LightAmmo || AmmoDefinition == HeavyAmmo))
                    AddLateGameItem(LateGamePool.Utilities, ItemDefinition, 1, Package->Weight);
            }
        }
    }

    return LateGamePool;
}

static const FLateGameItem* PickLateGameItem(const std::vector<FLateGameItem>& Items)
{
    auto bHasRare = std::any_of(Items.begin(), Items.end(), [](const FLateGameItem& Item) { return Item.ItemDefinition->Rarity >= EFortRarity::Rare; });
    float TotalWeight = 0.f;

    for (auto& Item : Items)
    {
        if (!bHasRare || Item.ItemDefinition->Rarity >= EFortRarity::Rare)
            TotalWeight += Item.Weight;
    }

    auto Roll = (float)UKismetMathLibrary::RandomFloatInRange(0., TotalWeight);
    const FLateGameItem* Picked = nullptr;

    for (auto& Item : Items)
    {
        if (bHasRare && Item.ItemDefinition->Rarity < EFortRarity::Rare)
            continue;

        Picked = &Item;
        Roll -= Item.Weight;

        if (Roll <= 0.f)
            break;
    }

    return Picked;
}

static int32 GetLateGameCount(const UFortItemDefinition* ItemDefinition, int32 Min, int32 Max)
{
    auto MaxStack = ItemDefinition->GetMaxStackSize(nullptr);

    if (MaxStack > 0 && Max > MaxStack)
        Max = MaxStack;

    return UKismetMathLibrary::RandomIntegerInRange((std::min)(Min, Max), Max);
}

void GiveLateGameLoadout(AFortInventory* WorldInventory, AFortPawn* Pawn)
{
    RemoveDroppableEntries(WorldInventory);
    Pawn->SetShield(100.f);

    auto& Pool = GetLateGamePool();
    std::vector<FLateGameItem> Loadout;

    if (LateGameLoadout.empty())
    {
        for (auto Items : { &Pool.Shotguns, &Pool.Rifles, &Pool.Utilities, &Pool.Heals, &Pool.Heals, &Pool.Traps })
        {
            if (auto Item = PickLateGameItem(*Items))
                Loadout.push_back(*Item);
        }
    }
    else
    {
        for (auto& [Path, Count] : LateGameLoadout)
        {
            if (auto ItemDefinition = FindObject<UFortItemDefinition>(Path.c_str()))
                Loadout.push_back({ ItemDefinition, Count, 0.f });
        }
    }

    for (auto ResourceType : { EFortResourceType::Wood, EFortResourceType::Stone, EFortResourceType::Metal })
    {
        if (auto Resource = UFortKismetLibrary::K2_GetResourceItemDefinition(ResourceType))
            GiveItem(WorldInventory, Resource, Resource->GetMaxStackSize(nullptr));
    }

    for (auto& Ammo : Pool.Ammo)
        GiveItem(WorldInventory, Ammo.ItemDefinition, GetLateGameCount(Ammo.ItemDefinition, Ammo.Count * 4, Ammo.Count * 10));

    for (auto& Item : Loadout)
    {
        auto WeaponDefinition = Item.ItemDefinition->IsA(UFortGadgetItemDefinition::StaticClass()) ? ((UFortGadgetItemDefinition*)Item.ItemDefinition)->GetWeaponItemDefinition()
                                : Item.ItemDefinition->IsA(UFortWeaponItemDefinition::StaticClass()) ? (UFortWeaponItemDefinition*)Item.ItemDefinition
                                                                                                      : nullptr;
        auto Stats = GetStats(WeaponDefinition);

        GiveItem(WorldInventory, Item.ItemDefinition, Item.Count, Stats ? Stats->ClipSize : 0);
    }
}

static void ServerAcknowledgePossession(UObject* Context, FFrame& Stack)
{
    APawn* P;

    Stack.StepCompiledIn(&P);
    Stack.IncrementCode();

    auto PlayerController = (AFortPlayerControllerAthena*)Context;

    if (!P)
        return;

    auto bAlreadyAcknowledged = PlayerController->AcknowledgedPawn == P;

    ((void (*)(AFortPlayerControllerAthena*, APawn*))AFortPlayerController::GetDefaultObj()->VTable[0x135])(PlayerController, P);

    if (bAlreadyAcknowledged || P != PlayerController->Pawn)
        return;

    ApplyCosmeticLoadoutToPawn(PlayerController, P);

    auto GameMode = (AFortGameModeAthena*)UWorld::GetWorld()->AuthorityGameMode;
    auto WorldInventory = (AFortInventory*)PlayerController->WorldInventory.ObjectPointer;
    auto Num = WorldInventory->Inventory.ReplicatedEntries.Num();

    ApplyOutsideSafeZoneEffect(((AFortPlayerStateAthena*)PlayerController->PlayerState)->AbilitySystemComponent);
    InitializePlayerGameplayAbilities(PlayerController);

    if (Num != 0)
    {
        if (bLateGame)
            GiveLateGameLoadout(WorldInventory, (AFortPawn*)P);

        return;
    }

    auto DefaultPickaxe = FindCachedObject(CachedDefaultPickaxe, L"/Game/Athena/Items/Weapons/WID_Harvest_Pickaxe_Athena_C_T01.WID_Harvest_Pickaxe_Athena_C_T01");

    UFortItemDefinition* Pickaxe = DefaultPickaxe;

    // the loadout component's cached loadout is what Remix uses; CosmeticLoadoutPC as a fallback
    if (auto CosmeticLoadout = PlayerController->CosmeticLoadoutComponent; CosmeticLoadout && CosmeticLoadout->CachedAthenaLoadout.Pickaxe && CosmeticLoadout->CachedAthenaLoadout.Pickaxe->WeaponDefinition)
        Pickaxe = (UFortItemDefinition*)CosmeticLoadout->CachedAthenaLoadout.Pickaxe->WeaponDefinition;
    else if (PlayerController->CosmeticLoadoutPC.Pickaxe && PlayerController->CosmeticLoadoutPC.Pickaxe->WeaponDefinition)
        Pickaxe = (UFortItemDefinition*)PlayerController->CosmeticLoadoutPC.Pickaxe->WeaponDefinition;

    if (GameMode->StartingItems.Num() == 0)
    {
        auto WallBuild = FindCachedObject(CachedWallBuild, L"/Game/Items/Weapons/BuildingTools/BuildingItemData_Wall.BuildingItemData_Wall");
        auto FloorBuild = FindCachedObject(CachedFloorBuild, L"/Game/Items/Weapons/BuildingTools/BuildingItemData_Floor.BuildingItemData_Floor");
        auto StairBuild = FindCachedObject(CachedStairBuild, L"/Game/Items/Weapons/BuildingTools/BuildingItemData_Stair_W.BuildingItemData_Stair_W");
        auto ConeBuild = FindCachedObject(CachedConeBuild, L"/Game/Items/Weapons/BuildingTools/BuildingItemData_RoofS.BuildingItemData_RoofS");
        auto EditTool = FindCachedObject(CachedEditTool, L"/Game/Items/Weapons/BuildingTools/EditTool.EditTool");

        GiveItem(WorldInventory, Pickaxe);
        GiveItem(WorldInventory, WallBuild);
        GiveItem(WorldInventory, FloorBuild);
        GiveItem(WorldInventory, StairBuild);
        GiveItem(WorldInventory, ConeBuild);
        GiveItem(WorldInventory, EditTool);
    }
    else
    {
        GiveItem(WorldInventory, Pickaxe);

        for (auto& StartingItem : GameMode->StartingItems)
        {
            auto Item = (UFortItemDefinition*)StartingItem.Item;

            if (Item && Item->ItemType == EFortItemType::WeaponHarvest)
                continue;

            if (StartingItem.Count && !Item->IsA(UFortSmartBuildingItemDefinition::StaticClass()))
                GiveItem(WorldInventory, Item, StartingItem.Count);
        }
    }

    UFortKismetLibrary::UpdatePlayerCustomCharacterPartsVisualization((AFortPlayerState*)PlayerController->PlayerState);
}

const UClass* ApplyOutsideSafeZoneEffect(UAbilitySystemComponent* AbilitySystemComponent)
{
    auto Effect = FindCachedObject(CachedOutsideSafeZoneEffect, L"/Game/Athena/SafeZone/GE_OutsideSafeZoneDamage.GE_OutsideSafeZoneDamage_C");

    for (auto& ActiveEffect : AbilitySystemComponent->ActiveGameplayEffects.GameplayEffects_Internal)
    {
        if (ActiveEffect.Spec.Def && ActiveEffect.Spec.Def->IsA(Effect))
            return Effect;
    }

    auto ActiveEffectHandle = AbilitySystemComponent->BP_ApplyGameplayEffectToSelf((UClass*)Effect, 0.f, FGameplayEffectContextHandle());

    AbilitySystemComponent->UpdateActiveGameplayEffectSetByCallerMagnitude(ActiveEffectHandle, FGameplayTag{ FName(L"SetByCaller.StormCampingDamage") }, 1.f);

    return ActiveEffectHandle.Handle != -1 ? Effect : nullptr;
}

static UClass* HealthEffect = nullptr;
static UClass* ShieldEffect = nullptr;
static bool bResolvedEffects = false;

static void ApplySiphon(AFortPlayerStateAthena* KillerPlayerState, AFortPlayerPawnAthena* KillerPawn, AFortPlayerControllerAthena* KillerPlayerController)
{
    if (!bResolvedEffects)
    {
        bResolvedEffects = true;
        HealthEffect = FindObject<UClass>(L"/Game/Athena/Playlists/Showdown/Siphon/GE_SD_SiphonEffect_Heal.GE_SD_SiphonEffect_Heal_C");
        ShieldEffect = FindObject<UClass>(L"/Game/Athena/Playlists/Showdown/Siphon/GE_SD_SiphonEffect_Shield.GE_SD_SiphonEffect_Shield_C");

        if (!HealthEffect || !ShieldEffect)
        {
            HealthEffect = FindObject<UClass>(L"/Game/Athena/Heroes/Abilities/Siphon/GE_SiphonEffect_Heal.GE_SiphonEffect_Heal_C");
            ShieldEffect = FindObject<UClass>(L"/Game/Athena/Heroes/Abilities/Siphon/GE_SiphonEffect_Shield.GE_SiphonEffect_Shield_C");
        }
    }

    auto AbilitySystemComponent = KillerPlayerState->AbilitySystemComponent;

    if (!KillerPawn->IsDBNO())
    {
        auto Health = KillerPawn->GetHealth();
        auto MaxHealth = KillerPawn->GetMaxHealth();
        auto Shield = KillerPawn->GetShield();
        auto MaxShield = KillerPawn->GetMaxShield();
        auto Pool = 50.f;
        float HealthHeal = 0.f;
        float ShieldHeal = 0.f;

        if (MaxHealth > Health)
        {
            HealthHeal = MaxHealth - Health < Pool ? MaxHealth - Health : Pool;
            Pool -= ceilf(HealthHeal);
        }

        if (MaxShield > Shield && Pool > 0.f)
            ShieldHeal = floorf(Pool) < MaxShield - Shield ? floorf(Pool) : MaxShield - Shield;

        if (HealthHeal > 0.f)
        {
            if (HealthEffect)
                AbilitySystemComponent->BP_ApplyGameplayEffectSpecToSelf(UAbilitySystemBlueprintLibrary::AssignTagSetByCallerMagnitude(
                    AbilitySystemComponent->MakeOutgoingSpec(HealthEffect, 1.f, AbilitySystemComponent->MakeEffectContext()), FGameplayTag{ FName(L"SetByCaller.Healing") }, HealthHeal));

            if (KillerPawn->GetHealth() < Health + HealthHeal - 0.5f)
                KillerPawn->SetHealth(Health + HealthHeal);
        }

        if (ShieldHeal > 0.f)
        {
            if (ShieldEffect)
                AbilitySystemComponent->BP_ApplyGameplayEffectSpecToSelf(UAbilitySystemBlueprintLibrary::AssignTagSetByCallerMagnitude(
                    AbilitySystemComponent->MakeOutgoingSpec(ShieldEffect, 1.f, AbilitySystemComponent->MakeEffectContext()), FGameplayTag{ FName(L"SetByCaller.Shield") }, ShieldHeal));

            if (KillerPawn->GetShield() < Shield + ShieldHeal - 0.5f)
                KillerPawn->SetShield(Shield + ShieldHeal);
        }
    }

    static auto SiphonCueTag = FGameplayTag{ FName(L"GameplayCue.Shield.PotionConsumed") };

    auto EffectContext = AbilitySystemComponent->MakeEffectContext();
    AbilitySystemComponent->NetMulticast_InvokeGameplayCueAdded(SiphonCueTag, FPredictionKey{}, EffectContext);
    AbilitySystemComponent->NetMulticast_InvokeGameplayCueExecuted(SiphonCueTag, FPredictionKey{}, EffectContext);

    auto KillerBotController = !KillerPlayerController && KillerPlayerState->Owner && KillerPlayerState->Owner->IsA(AFortAthenaAIBotController::StaticClass()) ? (AFortAthenaAIBotController*)KillerPlayerState->Owner : nullptr;
    auto WorldInventory = KillerPlayerController ? (AFortInventory*)KillerPlayerController->WorldInventory.ObjectPointer
                                                 : (KillerBotController && KillerBotController->bIsAnAthenaGameParticipant ? (AFortInventory*)KillerBotController->Inventory.ObjectPointer : nullptr);

    if (!WorldInventory)
        return;

    for (auto ResourceType : { EFortResourceType::Wood, EFortResourceType::Stone, EFortResourceType::Metal })
        AddItemCount(WorldInventory, UFortKismetLibrary::K2_GetResourceItemDefinition(ResourceType), 50);
}

void DropItemsAsPickups(TArray<UFortWorldItem*>& ItemsToDropViaPickup, AFortPawn* DestructionPawn, AFortInventory* Inventory, AActor* PickupPostSpawnObject, void (*PickupPostSpawn)(AActor*, AFortPickup*, int32))
{
    auto Location = DestructionPawn->K2_GetActorLocation();

    for (auto Item : ItemsToDropViaPickup)
    {
        auto ItemGuid = Item->ItemEntry.ItemGuid;

        for (auto& Entry : Inventory->Inventory.ReplicatedEntries)
        {
            if (Entry.ItemGuid != ItemGuid)
                continue;

            auto Pickup = SpawnPickup(Location, Entry, EFortPickupSourceTypeFlag::Player, EFortPickupSpawnSource::PlayerElimination, DestructionPawn);

            if (Pickup && PickupPostSpawn)
                PickupPostSpawn(PickupPostSpawnObject, Pickup, -1);

            break;
        }

        Remove(Inventory, ItemGuid);
    }
}

static void OnPawnDied(AFortPlayerControllerAthena* PlayerController, AFortPawn* DeadPawn, float Damage, const FGameplayTagContainer& DamageTags, const FGameplayEffectContextHandle& EffectContext,
                       AController* InstigatedBy, AActor* DamageCauser, AActor* KillerActor)
{
    auto PlayerState = (AFortPlayerStateAthena*)PlayerController->PlayerState;

    if (PlayerState && DeadPawn)
    {
        PlayerState->DeathInfo.DeathLocation = DeadPawn->K2_GetActorLocation();
        PlayerState->DeathInfo.bInitialized = true;
    }

    OnPawnDiedOG(PlayerController, DeadPawn, Damage, DamageTags, EffectContext, InstigatedBy, DamageCauser, KillerActor);
}

void ReportDeath(AController* Controller, AFortPlayerStateAthena* PlayerState, AFortPlayerPawnAthena* Pawn, AFortPlayerStateAthena* KillerPlayerState, AFortPlayerPawnAthena* KillerPawn, const FGameplayTagContainer& Tags)
{
    static auto GetTeamMembers = (TArray<TWeakObjectPtr<AFortPlayerStateAthena>>* (*)(AFortPlayerStateAthena*))(ImageBase + 0x927AA08);

    auto KillerPlayerController = GetPlayerControllerAthena(KillerPlayerState);

    PlayerState->PawnDeathLocation = Pawn ? Pawn->K2_GetActorLocation() : FVector();

    auto& DeathInfo = PlayerState->DeathInfo;

    memset((PBYTE)&DeathInfo, 0, sizeof(FDeathInfo));
    DeathInfo.bDBNO = Pawn ? Pawn->IsDBNO() : false;
    DeathInfo.DeathLocation = PlayerState->PawnDeathLocation;
    if (Pawn)
        UBlueprintGameplayTagLibrary::AppendGameplayTagContainers(DeathInfo.DeathTags, *(FGameplayTagContainer*)(uint64(&Pawn->MoveSoundStimulusBroadcastInterval) + 0x10));
    DeathInfo.DeathClassSlot = (uint8)-1;
    DeathInfo.DeathCause = AFortPlayerStateAthena::ToDeathCause(Tags, DeathInfo.bDBNO);
    DeathInfo.FinisherOrDowner = KillerPlayerState ? KillerPlayerState : PlayerState;
    UBlueprintGameplayTagLibrary::AppendGameplayTagContainers(DeathInfo.FinisherOrDownerTags, KillerPawn ? KillerPawn->GameplayTags : Pawn->GameplayTags);
    UBlueprintGameplayTagLibrary::AppendGameplayTagContainers(DeathInfo.VictimTags, Pawn->GameplayTags);
    DeathInfo.Distance = Pawn ? (DeathInfo.DeathCause != EDeathCause::FallDamage ? (KillerPawn ? KillerPawn->GetDistanceTo(Pawn) : 0) : Pawn->LastFallDistance) : 0;
    DeathInfo.bInitialized = true;
    PlayerState->OnRep_DeathInfo();

    if (KillerPlayerState && KillerPawn && KillerPawn->Controller && KillerPawn->Controller != Controller)
    {
        KillerPlayerState->KillScore++;
        KillerPlayerState->OnRep_Kills();

        if (!PlayerState->bIsABot)
            KillerPlayerState->HumanKillScore++;

        KillerPlayerState->ClientReportKill(PlayerState);

        for (auto& TeamMember : *GetTeamMembers(KillerPlayerState))
        {
            auto TeamPlayerState = TeamMember.Get();

            if (!TeamPlayerState)
                continue;

            TeamPlayerState->TeamKillScore++;
            TeamPlayerState->OnRep_TeamKillScore();
            TeamPlayerState->ClientReportTeamKill(TeamPlayerState->TeamKillScore);
        }
    }

    if (Pawn && KillerPlayerState && KillerPlayerState->AbilitySystemComponent && KillerPawn && KillerPawn->Controller != Controller)
        ApplySiphon(KillerPlayerState, KillerPawn, KillerPlayerController);
}

static void StartRespawnTimer(AFortPlayerControllerAthena* PlayerController, float RespawnTime, bool bNextRespawnInAir)
{
    static auto StartRespawnTimerOG = (void (*)(AFortPlayerControllerAthena*, float, bool))(ImageBase + 0x9228A2C);
    static auto SetServerTimeForRespawn = (void (*)(AFortPlayerControllerAthena*, float))(ImageBase + 0x9228C1C);

    if (RespawnTime <= 0.f)
        RespawnTime = 5.f; // a timer of 0 never fires, that is what Reload gives when reboots are turned on again after their end

    SetServerTimeForRespawn(PlayerController, (float)(UWorld::GetWorld()->GameState->GetServerWorldTimeSeconds() + RespawnTime));
    PlayerController->ClientSetDeathReport(PlayerController->PlayerDeathReport);

    StartRespawnTimerOG(PlayerController, RespawnTime, bNextRespawnInAir);
}

UFortWeaponItemDefinition* GetKillerWeapon(AActor* DamageCauser)
{
    AFortWeapon* Weapon = nullptr;

    if (DamageCauser && DamageCauser->IsA(AFortProjectileBase::StaticClass()))
    {
        auto Owner = DamageCauser->Owner;

        if (Owner && Owner->IsA(AFortWeapon::StaticClass()))
            Weapon = (AFortWeapon*)Owner;
        else if (Owner && Owner->IsA(AFortPlayerControllerAthena::StaticClass()) && ((AFortPlayerControllerAthena*)Owner)->Pawn)
            Weapon = ((AFortPlayerPawnAthena*)((AFortPlayerControllerAthena*)Owner)->Pawn)->CurrentWeapon;
        else if (Owner && Owner->IsA(AFortPlayerPawnAthena::StaticClass()))
            Weapon = ((AFortPlayerPawnAthena*)Owner)->CurrentWeapon;
    }
    else if (DamageCauser && DamageCauser->IsA(AFortWeapon::StaticClass()))
        Weapon = (AFortWeapon*)DamageCauser;

    return Weapon && Weapon->IsA(AFortWeapon::StaticClass()) ? Weapon->WeaponData : nullptr;
}

// Crowned Victory Royale: the win screen waits a moment so the client has the Royal Royale state first (Magnesium).
struct FPendingWinNotification
{
    AFortPlayerControllerAthena* Controller = nullptr;
    int32 ControllerIndex = -1;
    AFortPlayerPawnAthena* Pawn = nullptr;
    int32 PawnIndex = -1;
    UFortWeaponItemDefinition* Weapon = nullptr;
    EDeathCause DeathCause{};
    ULONGLONG DueTime = 0;
};

static std::vector<FPendingWinNotification> PendingWinNotifications;

static void SendWinNotifications(AFortPlayerControllerAthena* Controller, AFortPlayerPawnAthena* Pawn, UFortWeaponItemDefinition* Weapon, EDeathCause DeathCause)
{
    Controller->PlayWinEffects(Pawn, Weapon, DeathCause, false, ERoundVictoryAnimation::Default);
    Controller->ClientNotifyWon(Pawn, Weapon, DeathCause);
    Controller->ClientNotifyTeamWon(Pawn, Weapon, DeathCause);
}

static void TickPendingWinNotifications()
{
    if (PendingWinNotifications.empty())
        return;

    auto Now = GetTickCount64();

    for (size_t i = 0; i < PendingWinNotifications.size();)
    {
        auto Pending = PendingWinNotifications[i];

        if (Now < Pending.DueTime)
        {
            ++i;
            continue;
        }

        PendingWinNotifications.erase(PendingWinNotifications.begin() + i);

        if (UObject::GObjects->GetByIndex(Pending.ControllerIndex) != (UObject*)Pending.Controller)
            continue;

        auto Pawn = UObject::GObjects->GetByIndex(Pending.PawnIndex) == (UObject*)Pending.Pawn ? Pending.Pawn : nullptr;
        SendWinNotifications(Pending.Controller, Pawn, Pending.Weapon, Pending.DeathCause);
    }
}

void ReportElimination(AFortGameModeAthena* GameMode, AFortPlayerStateAthena* PlayerState, AFortPlayerStateAthena* KillerPlayerState, AFortPlayerPawnAthena* KillerPawn, UFortWeaponItemDefinition* KillerWeapon, EDeathCause DeathCause)
{
    static auto StartEndGamePhaseTeam = (bool (*)(AFortGameModeAthena*, uint8, AFortPlayerStateAthena*, int32, APawn*, UFortWeaponItemDefinition*, EDeathCause))(ImageBase + 0x918EFF4);

    auto GameState = (AFortGameStateAthena*)GameMode->GameState;
    auto KillerPlayerController = GetPlayerControllerAthena(KillerPlayerState);
    auto Playlist = GameState->CurrentPlaylistInfo.BasePlaylist;
    auto TeamAliveIndex = Playlist ? PlayerState->TeamIndex - Playlist->DefaultFirstTeam : -1;
    auto TeamInfo = ((AFortTeamInfo* (*)(AFortGameStateAthena*, uint8))GameState->VTable[0x136])(GameState, PlayerState->TeamIndex);
    auto bTeamPlaced = TeamInfo && TeamInfo->IsA(AFortTeamInfoAthena::StaticClass()) && *(int32*)(uint64(TeamInfo) + 0x410) > 0;

    SnapshotCrownHolders();

    if (PlayerState->Place == 0 && !bTeamPlaced && GameMode->TeamAlivePlayers.IsValidIndex(TeamAliveIndex) && GameMode->TeamAlivePlayers[TeamAliveIndex] <= 0)
        StartEndGamePhaseTeam(GameMode, PlayerState->TeamIndex, nullptr, GameState->TeamsLeft + 1, KillerPawn, KillerWeapon, DeathCause);

    TournamentPlayerEliminated(GameMode, PlayerState, KillerPlayerState == PlayerState ? nullptr : KillerPlayerState);
    SendPlacementUpdate(KillerPlayerController);

    // last team standing: crowns go out now, before any win screen (also when the last enemy wasn't killed by them)
    if (GameState->TeamsLeft <= 1 && Playlist)
    {
        for (int32 i = 0; i < GameMode->TeamAlivePlayers.Num(); i++)
        {
            if (GameMode->TeamAlivePlayers[i] <= 0)
                continue;

            auto WinningTeam = (uint8)(i + Playlist->DefaultFirstTeam);

            for (auto& Player : GameState->PlayerArray)
            {
                auto TeamPlayer = (AFortPlayerStateAthena*)Player;

                if (TeamPlayer && TeamPlayer->IsA(AFortPlayerStateAthena::StaticClass()) && !TeamPlayer->bIsABot && TeamPlayer->TeamIndex == WinningTeam &&
                    TeamPlayer->Owner && TeamPlayer->Owner->IsA(AFortPlayerControllerAthena::StaticClass()))
                {
                    AwardVictoryCrownWin((AFortPlayerControllerAthena*)TeamPlayer->Owner);
                    break;
                }
            }

            break;
        }
    }

    if (KillerPlayerState && KillerPlayerState != PlayerState && KillerPlayerState->Place == 1)
    {
        if (KillerPlayerController)
        {
            // crown wins (Magnesium): crown for the winning team, or a Crowned Victory Royale if they held one
            // (a Crowned Victory Royale's win screen is held back a moment by the crown code)
            AwardVictoryCrownWin(KillerPlayerController);
            SendWinNotifications(KillerPlayerController, KillerPawn, KillerWeapon, DeathCause);
        }

        GameState->WinningTeam = KillerPlayerState->TeamIndex;
        GameState->OnRep_WinningTeam();
        GameState->WinningPlayerState = KillerPlayerState;
        GameState->OnRep_WinningPlayerState();
        UNetPushModelHelpers::MarkPropertyDirty(GameState, FName(L"WinningTeam"));
        UNetPushModelHelpers::MarkPropertyDirty(GameState, FName(L"WinningPlayerState"));
        GameState->ForceNetUpdate();
    }

    for (auto& PlacedPlayer : GameState->PlayerArray)
    {
        auto PlacedPlayerState = (AFortPlayerStateAthena*)PlacedPlayer;

        if (!PlacedPlayerState || !PlacedPlayerState->IsA(AFortPlayerStateAthena::StaticClass()) || PlacedPlayerState->Place <= 0)
            continue;

        if (auto PlacedPlayerController = GetPlayerControllerAthena(PlacedPlayerState))
            EndBattleRoyaleGame(PlacedPlayerController);
    }
}

// Ported from Remix 32.11: hand the loadout (kicks included) to the controller's and pawn's cosmetic loadout
// components and let the game apply it, instead of rebuilding an FFortAthenaLoadout by hand.
static void ServerSetMultiProductCosmeticLoadout(UObject* Context, FFrame& Stack)
{
    FCosmeticLoadout LoadoutTemp{};
    auto& Loadout = Stack.StepCompiledInRef(&LoadoutTemp);
    TArray<FCosmeticLoadoutActiveArchetype> ArchetypesTemp{};
    auto& Archetypes = Stack.StepCompiledInRef(&ArchetypesTemp);

    Stack.IncrementCode();

    auto PlayerController = (AFortPlayerControllerAthena*)Context;
    auto CosmeticLoadout = PlayerController->CosmeticLoadoutComponent;

    if (!CosmeticLoadout)
        return;

    static auto SetCosmeticLoadoutController = (void (*)(UFortControllerComponent_CosmeticLoadout*, const FCosmeticLoadout&))(ImageBase + 0x9672F80);

    StripKicks(Loadout);
    SetCosmeticLoadoutController(CosmeticLoadout, Loadout);
    StripKicks(PlayerController);
    UpdateCachedLoadoutCharacter(PlayerController);

    if (auto Pawn = PlayerController->MyFortPawn; Pawn && Pawn->IsA(AFortPlayerPawn::StaticClass()))
        if (auto PawnCosmetics = ((AFortPlayerPawn*)Pawn)->CosmeticLoadoutComponent)
            PawnCosmetics->SetCosmeticLoadout(Loadout);

    CosmeticLoadout->ActiveArchetypes.Free();

    for (auto& Archetype : Archetypes)
        CosmeticLoadout->ActiveArchetypes.Add(Archetype);

    CosmeticLoadout->OnRep_ActiveArchetypes();
}
void UpdateFlareMarkers();
static void ServerPlaySquadQuickChatMessage(UObject* Context, FFrame& Stack)
{
    FAthenaQuickChatActiveEntry ChatEntryTemp{};
    auto& ChatEntry = Stack.StepCompiledInRef(&ChatEntryTemp);
    FUniqueNetIdRepl SenderIDTemp{};
    auto& SenderID = Stack.StepCompiledInRef(&SenderIDTemp);

    Stack.IncrementCode();

    auto PlayerController = (AFortPlayerControllerAthena*)Context;
    auto Bank = ChatEntry.Bank.Get();

    if (!Bank || !Bank->ChatOptions.IsValidIndex(ChatEntry.Index))
        return;

    auto& ChatOption = Bank->ChatOptions[ChatEntry.Index];
    auto PlayerState = (AFortPlayerStateAthena*)PlayerController->PlayerState;

    PlayerState->TeamMemberState = ChatOption.TeamCommType;
    PlayerState->ReplicatedTeamMemberState = ChatOption.TeamCommType;

    PlayerController->ServerPlayEmoteItem(ChatOption.EmojiItemDefinition, 0);

    PlayerState->OnRep_ReplicatedTeamMemberState();
}

void PlaceLateGamePawn(AController* Controller, AFortPawn* Pawn)
{
    auto GamePhaseLogic = UFortGameStateComponent_BattleRoyaleGamePhaseLogic::Get(Controller);
    auto Aircraft = GamePhaseLogic && GamePhaseLogic->Aircrafts_GameState.Num() > 0 ? GamePhaseLogic->Aircrafts_GameState.Data[0].Get() : nullptr;

    if (!Pawn || !Aircraft)
        return;

    auto Angle = UKismetMathLibrary::RandomFloatInRange(0., 360.);
    auto Distance = UKismetMathLibrary::RandomFloatInRange(0., 1000.);

    Pawn->SetShield(100.f);
    Pawn->K2_SetActorLocation(Aircraft->K2_GetActorLocation() + FVector(UKismetMathLibrary::DegCos(Angle) * Distance, UKismetMathLibrary::DegSin(Angle) * Distance, 0.), false, nullptr, true);
}

static std::unordered_map<std::string, std::vector<FVector>> Waypoints;
void StartAircraftPhase(UFortGameStateComponent_BattleRoyaleGamePhaseLogic* GamePhaseLogic);
void MarkActorWithFlare(AActor* Actor, uint8 OnlyTeam);

// How far from the flare's explosion enemies get revealed (Unreal units, 100 = 1m), measured along the ground.
static constexpr float FlareRadius = 4000.f; // 40m

// The flare doesn't burst in the air by itself on the server, so it bursts on whichever comes first:
// hitting something, reaching the top of its arc (when fired upward), or this fuse.
static constexpr ULONGLONG FlareFuseMs = 3000;

struct FFlareTrack
{
    uint8 Team = 255;
    AActor* Shooter = nullptr;
    FVector LastLoc{};
    ULONGLONG SpawnTime = 0;
    bool bClimbing = false;
    int StillScans = 0;
    bool bExploded = false;
};

// Last explosion time per shooter, so the burst's extra spark projectiles can't re-trigger the reveal.
static std::unordered_map<AActor*, ULONGLONG> LastFlareExplosion;
static constexpr ULONGLONG FlareBurstCooldownMs = 1500;

static std::unordered_map<AActor*, FFlareTrack> TrackedFlares;
static ULONGLONG LastFlareScan = 0;

// Radius is measured along the ground (ignores height), so a flare bursting high above
// still reveals the people underneath it.
static void MarkEnemiesNear(const FVector& Loc, uint8 Team, float Radius)
{
    TArray<AFortPlayerPawnAthena*> Pawns;
    GetAll<AFortPlayerPawnAthena>(Pawns);

    for (auto& Pawn : Pawns)
    {
        if (!Pawn || !Pawn->PlayerState || Pawn->GetHealth() <= 0.f)
            continue;

        if (((AFortPlayerStateAthena*)Pawn->PlayerState)->TeamIndex == Team)
            continue;

        FVector P = Pawn->K2_GetActorLocation();
        double Dx = P.X - Loc.X, Dy = P.Y - Loc.Y;

        if (Dx * Dx + Dy * Dy <= (double)Radius * Radius)
            MarkActorWithFlare(Pawn, Team);
    }

    Pawns.Free();
}

static bool ContainsFlareName(std::string S)
{
    std::transform(S.begin(), S.end(), S.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return S.find("fringeplank") != std::string::npos || S.find("flare") != std::string::npos;
}

// Only the flare's own projectile class (B_Prj_Ranged_FringePlank_Athena_V2_C) counts. Don't go by the
// owning weapon: the 'sends' projectile replacement spawns a rocket owned by the flare gun too.
static bool IsFlareProjectile(AActor* Proj)
{
    return Proj->Class && ContainsFlareName(Proj->Class->GetName());
}

static void ExplodeFlare(FFlareTrack& Track)
{
    if (Track.bExploded)
        return;

    Track.bExploded = true;

    auto Now = GetTickCount64();
    auto& Last = LastFlareExplosion[Track.Shooter];

    if (Now - Last < FlareBurstCooldownMs)
        return;

    Last = Now;
    MarkEnemiesNear(Track.LastLoc, Track.Team, FlareRadius);
}

void UpdateFlareMarkers()
{
    auto Now = GetTickCount64();

    if (Now - LastFlareScan < 30)
        return;

    LastFlareScan = Now;

    TArray<AFortProjectileBase*> Projectiles;
    GetAll<AFortProjectileBase>(Projectiles);

    std::unordered_set<AActor*> Alive;

    for (auto& Proj : Projectiles)
    {
        if (!Proj || !IsFlareProjectile(Proj))
            continue;

        Alive.insert(Proj);

        auto It = TrackedFlares.find(Proj);

        if (It == TrackedFlares.end())
        {
            FFlareTrack Track{};
            Track.LastLoc = Proj->K2_GetActorLocation();
            Track.SpawnTime = Now;

            AActor* Shooter = Proj->Instigator;

            if (!Shooter && Proj->Owner)
                Shooter = Proj->Owner->IsA(APawn::StaticClass()) ? Proj->Owner : Proj->Owner->Owner;

            if (Shooter && Shooter->IsA(APawn::StaticClass()))
            {
                auto PS = ((APawn*)Shooter)->PlayerState;
                if (PS && PS->IsA(AFortPlayerStateAthena::StaticClass()))
                {
                    Track.Team = ((AFortPlayerStateAthena*)PS)->TeamIndex;
                    Track.Shooter = Shooter;
                }
            }

            // sparks/sub-projectiles with no player behind them would mark for everyone - skip them
            if (!Track.Shooter)
                Track.bExploded = true;

            TrackedFlares.emplace(Proj, Track);
            continue;
        }

        auto& Track = It->second;

        if (Track.bExploded)
            continue;

        auto Loc = Proj->K2_GetActorLocation();
        double Dx = Loc.X - Track.LastLoc.X, Dy = Loc.Y - Track.LastLoc.Y, Dz = Loc.Z - Track.LastLoc.Z;
        double Moved = sqrt(Dx * Dx + Dy * Dy + Dz * Dz);
        Track.LastLoc = Loc;

        // vertical speed from the movement component, to catch the top of the arc
        double VerticalSpeed = 0.0;
        if (auto Movement = Proj->ProjectileMovementComponent)
            VerticalSpeed = Movement->Velocity.Z;

        if (VerticalSpeed > 300.0)
            Track.bClimbing = true;

        bool bOldEnough = Now - Track.SpawnTime >= 250;

        if (Proj->bStoppedSimulatingDueToHit)                     // hit something
            ExplodeFlare(Track);
        else if (bOldEnough && Proj->bHidden)                     // game hid it
            ExplodeFlare(Track);
        else if (Track.bClimbing && VerticalSpeed <= 0.0)         // top of its arc
            ExplodeFlare(Track);
        else if (Now - Track.SpawnTime >= FlareFuseMs)            // fuse ran out
            ExplodeFlare(Track);
        else if (bOldEnough && Moved < 2.0 && ++Track.StillScans >= 4) // stuck
            ExplodeFlare(Track);
        else if (Moved >= 2.0)
            Track.StillScans = 0;
    }

    Projectiles.Free();

    // flares that vanished since the last scan exploded at their last known position
    for (auto It = TrackedFlares.begin(); It != TrackedFlares.end();)
    {
        if (!Alive.count(It->first))
        {
            ExplodeFlare(It->second);
            It = TrackedFlares.erase(It);
        }
        else
            ++It;
    }
}
// Finds an item that isn't loaded yet by its name (e.g. WID_Athena_AppleSunSmall) through the asset manager's
// primary asset lists (items are registered as "<ItemType>:<Name>"), then switches on its plugin and loads it.
static UFortItemDefinition* LoadItemByName(const std::string& Name)
{
    auto ToLower = [](std::string S)
    {
        std::transform(S.begin(), S.end(), S.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        return S;
    };

    static const wchar_t* GameplayTypes[] = { L"WeaponRanged", L"WeaponMelee", L"Weapon", L"AthenaGadget", L"Gadget", L"Consumable", L"Trap", L"Ammo",
        L"WorldItem", L"Food", L"Ingredient", L"MultiItem", L"WeaponMod", L"Vehicle", L"WeaponHarvest", L"BuildingPiece", L"EditTool", L"ItemCache" };

    auto Wanted = ToLower(Name);

    for (auto TypeName : GameplayTypes)
    {
        FPrimaryAssetType Type{};
        Type.Name = FName(TypeName);

        TArray<FPrimaryAssetId> Ids;
        UKismetSystemLibrary::GetPrimaryAssetIdList(Type, &Ids);

        for (auto& Id : Ids)
        {
            if (ToLower(Id.PrimaryAssetName.ToString()) != Wanted)
                continue;

            auto Soft = UKismetSystemLibrary::GetSoftObjectReferenceFromPrimaryAssetId(Id);
            auto Path = UKismetSystemLibrary::Conv_SoftObjectReferenceToString(Soft).ToString();
            Ids.Free();

            // /PluginName/... -> make sure that plugin is on before loading from it
            if (Path.size() > 1 && Path[0] == '/')
            {
                auto Root = Path.substr(1, Path.find('/', 1) - 1);

                if (ToLower(Root) != "game")
                    ActivateGameFeaturePlugin(std::wstring(Root.begin(), Root.end()));
            }

            auto Loaded = UKismetSystemLibrary::LoadAsset_Blocking(Soft);
            printf("[GiveItem] %s -> %s (%s)\n", Name.c_str(), Path.c_str(), Loaded ? "loaded" : "failed to load");

            return Loaded && Loaded->IsA(UFortItemDefinition::StaticClass()) ? (UFortItemDefinition*)Loaded : nullptr;
        }

        Ids.Free();
    }

    return nullptr;
}

static std::string CheatLower(std::string S)
{
    std::transform(S.begin(), S.end(), S.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return S;
}

// Cheap lookups: full path that's already loaded, or the name of a loaded item.
static UFortItemDefinition* FindLoadedItem(const std::string& NameOrPath)
{
    std::wstring Wide(NameOrPath.begin(), NameOrPath.end());

    if (auto Found = FindObject<UFortItemDefinition>(Wide.c_str()))
        return Found;

    auto Wanted = CheatLower(NameOrPath);

    for (int i = 0; i < UObject::GObjects->Num(); i++)
    {
        auto Object = UObject::GObjects->GetByIndex(i);

        if (Object && Object->Class && !Object->IsDefaultObject() && Object->IsA(UFortItemDefinition::StaticClass()) && CheatLower(Object->Name.ToString()) == Wanted)
            return (UFortItemDefinition*)Object;
    }

    return nullptr;
}

// Loads an item that isn't in memory yet: by full path (switching on its plugin first) or by name.
static UFortItemDefinition* LoadUnloadedItem(const std::string& NameOrPath)
{
    if (NameOrPath.size() > 1 && NameOrPath[0] == '/')
    {
        auto Root = NameOrPath.substr(1, NameOrPath.find('/', 1) - 1);

        if (CheatLower(Root) != "game")
            ActivateGameFeaturePlugin(std::wstring(Root.begin(), Root.end()));

        std::wstring Wide(NameOrPath.begin(), NameOrPath.end());
        auto Loaded = LoadAssetByPath(Wide.c_str());
        return Loaded && Loaded->IsA(UFortItemDefinition::StaticClass()) ? (UFortItemDefinition*)Loaded : nullptr;
    }

    return LoadItemByName(NameOrPath);
}

// Loaded class by full path, or by name (with or without _C).
static UClass* FindLoadedClass(const std::string& NameOrPath)
{
    if (NameOrPath.find('/') != std::string::npos)
    {
        std::wstring Wide(NameOrPath.begin(), NameOrPath.end());
        return FindObject<UClass>(Wide.c_str());
    }

    auto Wanted = CheatLower(NameOrPath);
    auto WantedC = Wanted + "_c";

    for (int i = 0; i < UObject::GObjects->Num(); i++)
    {
        auto Object = UObject::GObjects->GetByIndex(i);

        if (!Object || !Object->Class || !Object->IsA(UClass::StaticClass()))
            continue;

        auto Name = CheatLower(Object->Name.ToString());

        if (Name == WantedC || Name == Wanted)
            return (UClass*)Object;
    }

    return nullptr;
}

// Loads a blueprint class by path (/Plugin/Dir/Asset[.Asset_C]), switching its plugin on first.
static UClass* LoadClassPath(std::string Path)
{
    if (Path.size() < 2 || Path[0] != '/')
        return nullptr;

    auto Slash = Path.find_last_of('/');

    if (Path.find('.', Slash) == std::string::npos)
        Path += "." + Path.substr(Slash + 1) + "_C";
    else if (!CheatLower(Path).ends_with("_c"))
        Path += "_C";

    std::wstring Wide(Path.begin(), Path.end());

    if (auto Found = FindObject<UClass>(Wide.c_str()))
        return Found;

    auto Root = Path.substr(1, Path.find('/', 1) - 1);

    if (CheatLower(Root) != "game")
        ActivateGameFeaturePlugin(std::wstring(Root.begin(), Root.end()));

    auto Loaded = LoadAssetByPath(Wide.c_str());
    return Loaded && Loaded->IsA(UClass::StaticClass()) ? (UClass*)Loaded : nullptr;
}

static bool ParseCheatFloat(const std::string& Text, float& Out)
{
    if (Text.empty())
        return false;

    char* End = nullptr;
    Out = strtof(Text.c_str(), &End);
    return End && *End == 0;
}

// ---- vehicles from any playlist (like the crash pad jrs): the asset manager knows every vehicle definition,
// loaded or not, so we look them up there, switch on their plugin and load them.

struct FVehicleEntry
{
    std::string Name;
    FPrimaryAssetId Id;
};

static void GetAllVehicleDefinitions(std::vector<FVehicleEntry>& Out)
{
    // the primary asset type vehicle definitions are registered under, taken from any vehicle that's loaded
    std::vector<std::wstring> Types = { L"Vehicle", L"AthenaVehicle", L"FortVehicleItemDefinition" };

    for (int i = 0; i < UObject::GObjects->Num(); i++)
    {
        auto Object = UObject::GObjects->GetByIndex(i);

        if (!Object || !Object->Class || Object->IsDefaultObject() || !Object->IsA(UFortVehicleItemDefinition::StaticClass()))
            continue;

        auto TypeA = UKismetSystemLibrary::GetPrimaryAssetIdFromObject(Object).PrimaryAssetType.Name.ToString();
        std::wstring Type(TypeA.begin(), TypeA.end());

        if (!Type.empty() && Type != L"None" && std::find(Types.begin(), Types.end(), Type) == Types.end())
            Types.push_back(Type);
    }

    std::set<std::string> Seen;

    for (auto& TypeName : Types)
    {
        FPrimaryAssetType Type{};
        Type.Name = FName(TypeName.c_str());

        TArray<FPrimaryAssetId> Ids;
        UKismetSystemLibrary::GetPrimaryAssetIdList(Type, &Ids);

        for (auto& Id : Ids)
        {
            auto Name = Id.PrimaryAssetName.ToString();

            if (Seen.insert(CheatLower(Name)).second)
                Out.push_back({ Name, Id });
        }

        Ids.Free();
    }
}

static UClass* VehicleClassFromDefinition(UFortVehicleItemDefinition* Definition)
{
    if (!Definition)
        return nullptr;

    if (auto Loaded = Definition->VehicleActorClass.Get())
        return Loaded;

    auto PackageName = Definition->VehicleActorClass.ObjectID.AssetPath.PackageName.GetRawString();
    auto AssetName = Definition->VehicleActorClass.ObjectID.AssetPath.AssetName.GetRawString();

    if (PackageName.empty() || AssetName.empty())
        return nullptr;

    return LoadClassPath(PackageName + "." + AssetName);
}

static std::vector<std::string> VehicleSearchTerms(const std::string& Token)
{
    static const std::unordered_map<std::string, std::vector<std::string>> Synonyms = {
        { "boat", { "meatball", "boat" } }, { "motorboat", { "meatball", "boat" } },
        { "plane", { "biplane", "ferret", "plane" } }, { "biplane", { "biplane", "ferret" } },
        { "heli", { "hoagie", "heli" } }, { "helicopter", { "hoagie", "heli" } }, { "choppa", { "hoagie" } },
        { "hoverboard", { "jackal", "hoverboard" } }, { "driftboard", { "jackal", "driftboard" } },
        { "ufo", { "nevada", "ufo", "saucer" } }, { "saucer", { "nevada", "saucer" } },
        { "quad", { "antelope", "quad" } }, { "quadcrasher", { "antelope" } },
        { "baller", { "octopus", "baller" } }, { "bike", { "dirtbike", "motorcycle", "bike" } },
        { "dirtbike", { "dirtbike", "motorcycle" } }, { "motorcycle", { "motorcycle", "dirtbike" } },
        { "cart", { "shoppingcart", "cart" } }, { "golfcart", { "golfcart", "golf" } },
        { "octane", { "rock_vehicle", "rockvehicle", "octane" } }, { "mech", { "mech", "brute" } },
    };

    if (auto Found = Synonyms.find(Token); Found != Synonyms.end())
        return Found->second;

    return { Token };
}

static int32 ScoreVehicleName(const std::string& LowerName, const std::vector<std::string>& Terms)
{
    int32 Best = -1;

    for (size_t t = 0; t < Terms.size(); t++)
    {
        auto& Term = Terms[t];
        auto Pos = LowerName.find(Term);

        if (Pos == std::string::npos)
            continue;

        int32 Score = 100 - (int32)t * 5;            // earlier synonyms win
        if (LowerName == Term || LowerName == "vid_" + Term)
            Score += 50;
        if (LowerName.ends_with(Term) || LowerName.ends_with(Term + "_vehicle"))
            Score += 10;
        if (LowerName.starts_with("vid_"))
            Score += 4;
        Score -= (int32)LowerName.size() / 8;        // prefer the plain version over variants

        Best = (std::max)(Best, Score);
    }

    return Best;
}

// Finds a vehicle by name among every vehicle definition the game has, loading it (and its plugin) if needed.
static UClass* LoadVehicleAnywhere(const std::string& Token)
{
    auto Terms = VehicleSearchTerms(CheatLower(Token));

    auto TryLoad = [&]() -> UClass*
        {
            std::vector<FVehicleEntry> Vehicles;
            GetAllVehicleDefinitions(Vehicles);

            const FVehicleEntry* Best = nullptr;
            int32 BestScore = -1;

            for (auto& Vehicle : Vehicles)
            {
                auto Score = ScoreVehicleName(CheatLower(Vehicle.Name), Terms);

                if (Score > BestScore)
                {
                    BestScore = Score;
                    Best = &Vehicle;
                }
            }

            if (!Best)
                return nullptr;

            auto Soft = UKismetSystemLibrary::GetSoftObjectReferenceFromPrimaryAssetId(Best->Id);
            auto Path = UKismetSystemLibrary::Conv_SoftObjectReferenceToString(Soft).ToString();

            if (Path.size() > 1 && Path[0] == '/')
            {
                auto Root = Path.substr(1, Path.find('/', 1) - 1);

                if (CheatLower(Root) != "game")
                    ActivateGameFeaturePlugin(std::wstring(Root.begin(), Root.end()));
            }

            auto Loaded = UKismetSystemLibrary::LoadAsset_Blocking(Soft);
            auto Class = Loaded && Loaded->IsA(UFortVehicleItemDefinition::StaticClass()) ? VehicleClassFromDefinition((UFortVehicleItemDefinition*)Loaded) : nullptr;

            printf("[Summon] %s -> %s (%s)\n", Token.c_str(), Path.c_str(), Class ? "loaded" : "failed to load");
            return Class;
        };

    if (auto Class = TryLoad())
        return Class;

    // not registered yet: its plugin is probably off. Switch on plugins named like it, then look again.
    std::vector<std::tuple<std::wstring, std::wstring, bool>> Plugins;
    ListGameFeaturePlugins(Plugins);

    bool bActivated = false;

    for (auto& [Name, Url, bActive] : Plugins)
    {
        if (bActive)
            continue;

        auto LowerName = CheatLower(std::string(Name.begin(), Name.end()));

        for (auto& Term : Terms)
        {
            if (Term.size() >= 3 && LowerName.find(Term) != std::string::npos)
            {
                printf("[Summon] switching on plugin %ls for '%s'\n", Name.c_str(), Token.c_str());
                ActivateGameFeaturePlugin(Name);
                bActivated = true;
                break;
            }
        }
    }

    return bActivated ? TryLoad() : nullptr;
}

// Magnesium-style item lookup for 'cheat give': path/name, then shortcuts (pump, tac, crash...), then unloaded items.
static UFortItemDefinition* FindItemForCheat(const std::string& Arg)
{
    if (Arg.empty())
        return nullptr;

    if (auto Item = FindLoadedItem(Arg))
        return Item;

    if (auto Alias = CheatItemAliases.find(CheatLower(Arg)); Alias != CheatItemAliases.end())
    {
        if (auto Item = FindLoadedItem(Alias->second))
            return Item;

        if (auto Item = LoadUnloadedItem(Alias->second))
            return Item;
    }

    return LoadUnloadedItem(Arg);
}

static void ServerCheat(AFortPlayerController* _this, FString Msg)
{
    if (!_this)
        return;

    auto ToLower = [](std::string S)
        {
            std::transform(S.begin(), S.end(), S.begin(), [](unsigned char c) { return (char)std::tolower(c); });
            return S;
        };

    auto GetSpawnLocation = [&]() -> FVector
        {
            if (!_this->Pawn)
                return FVector();

            FVector Loc = _this->Pawn->K2_GetActorLocation();
            FVector Fwd = _this->Pawn->GetActorForwardVector();
            return FVector(Loc.X + Fwd.X * 650.f, Loc.Y + Fwd.Y * 650.f, Loc.Z + 120.f);
        };

    auto ResolveSoftClass = [](auto& SoftClass) -> UClass*
        {
            if (auto* Loaded = SoftClass.Get())
                return Loaded;

            auto PackageName = SoftClass.ObjectID.AssetPath.PackageName.GetRawString();
            auto AssetName = SoftClass.ObjectID.AssetPath.AssetName.GetRawString();
            if (PackageName.empty() || AssetName.empty())
                return nullptr;

            std::string Path = PackageName + "." + AssetName;
            if (!Path.ends_with("_C"))
                Path += "_C";

            return LoadClassPath(Path);
        };

    auto ResolveVehicle = [&](std::string Token) -> UFortVehicleItemDefinition*
        {
            Token = ToLower(Token);

            const wchar_t* KnownPath = nullptr;
            if (Token == "car" || Token == "sportscar" || Token == "whiplash")
                KnownPath = L"/Clyde/Valet/VID_Clyde_Valet_SportsCar_Vehicle.VID_Clyde_Valet_SportsCar_Vehicle";
            else if (Token == "taxi" || Token == "lowrider")
                KnownPath = L"/Clyde/Valet/VID_Clyde_Valet_Lowrider_Vehicle.VID_Clyde_Valet_Lowrider_Vehicle";
            else if (Token == "truck" || Token == "bigrig")
                KnownPath = L"/Clyde/Valet/VID_Clyde_Valet_BigRig_Vehicle_Forced.VID_Clyde_Valet_BigRig_Vehicle_Forced";
            else if (Token == "helicopter" || Token == "choppa" || Token == "hoagie")
                KnownPath = L"/Clyde/Valet/Hoagie/VID_HoagieVehicle_Clyde.VID_HoagieVehicle_Clyde";

            if (KnownPath)
            {
                if (auto* Definition = FindObject<UFortVehicleItemDefinition>(KnownPath))
                    return Definition;
            }

            std::vector<std::string> SearchTerms = { Token };
            if (Token == "boat" || Token == "motorboat")
                SearchTerms = { "meatball", "motorboat", "boat" };
            else if (Token == "plane" || Token == "biplane")
                SearchTerms = { "biplane", "octopus", "plane" };
            else if (Token == "hoverboard" || Token == "driftboard")
                SearchTerms = { "hoverboard", "driftboard", "surfboard" };

            UFortVehicleItemDefinition* BestMatch = nullptr;
            int32 BestScore = -1;

            for (int i = 0; i < UObject::GObjects->Num(); i++)
            {
                auto Object = UObject::GObjects->GetByIndex(i);

                if (!Object || !Object->Class || Object->IsDefaultObject() || !Object->IsA(UFortVehicleItemDefinition::StaticClass()))
                    continue;

                std::string Path = ToLower(UKismetSystemLibrary::GetPathName(Object).ToString().c_str());

                for (const auto& Term : SearchTerms)
                {
                    if (Path.find(Term) == std::string::npos)
                        continue;

                    int32 Score = 10;
                    if (Path.ends_with(Term))
                        Score += 10;
                    if (Path.find("vid_") != std::string::npos)
                        Score += 4;
                    if (Score > BestScore)
                    {
                        BestMatch = (UFortVehicleItemDefinition*)Object;
                        BestScore = Score;
                    }
                }
            }

            return BestMatch;
        };

    auto fullCommand = Msg.ToString();

    std::vector<std::string> args;
    size_t pos = 0, lastPos = 0;
    while ((pos = fullCommand.find(' ', lastPos)) != std::string::npos)
    {
        args.push_back(fullCommand.substr(lastPos, pos - lastPos));
        lastPos = pos + 1;
    }
    args.push_back(fullCommand.substr(lastPos));

    auto command = ToLower(args[0]);

    if (command == "help" || command == "?" || command == "commands")
    {
        static const wchar_t* HelpLines[] = {
            L"Cheat commands (type: cheat <command>):",
            L"help - show this list",
            L"god - toggle god mode",
            L"level [number|random] - set your displayed season level",
            L"give <item/shortcut> [count] - give an item (e.g. give pump, give crash, give WID_...)",
            L"summon <name/path> [count] [x y z] [s2] [h10] [hp100] [N/E/S/W] - spawn vehicles/actors (car, tank, boat, chest...)",
            L"launch <x> <y> <z> - launch yourself",
            L"savewaypoint (s) <name> [override] - save your position",
            L"waypoint (w) <name> [previous] - teleport to a saved position",
            L"tpbot - teleport the nearest bot in front of you",
            L"startaircraft - start the battle bus phase",
            L"flare - mark the nearest enemy like a flare",
            L"bumps [on|off|damage|force <n>|boat <n>|speed <km/h>|fall <min m> [max m]|status] - vehicle bump settings",
            L"reboots [on|off|status] - turn Reload respawns on or off",
            L"snow [on|off] - Season 7 snow (needs Remix Console.dll on each player)",
            L"time <0-24> - set the time of day",
            L"botcrowns [percent] - chance for each bot to carry a crown after the bus (0 = never)",
            L"vehicles [filter] - list every vehicle in the game (summon any of them by name)",
            L"permmark - toggle permanent marks",
            L"sends - toggle projectile replacement",
        };

        for (auto Line : HelpLines)
        {
            _this->ClientMessage(FString(Line), FName(L"System"), 10.f);
            printf("%ls\n", Line);
        }
    }
    else if (command == "level")
    {
        auto PlayerState = (AFortPlayerStateAthena*)_this->PlayerState;
        if (!PlayerState)
            return;

        int32 NewLevel = 1 + (rand() % 200);

        if (args.size() > 1 && args[1] != "random")
        {
            try { NewLevel = std::stoi(args[1]); }
            catch (...) { return; }

            if (NewLevel < 1)
                NewLevel = 1;
        }

        PlayerState->SeasonLevelUIDisplay = NewLevel;
        PlayerState->OnRep_SeasonLevelUIDisplay();
    }
    else if (command == "bumps")
    {
        auto Sub = args.size() >= 2 ? ToLower(args[1]) : std::string();
        double Value = 0.0;
        bool bHasValue = false;

        if (args.size() >= 3)
        {
            try { Value = std::stod(args[2]); bHasValue = std::isfinite(Value); }
            catch (...) {}
        }

        if (Sub.empty() || Sub == "toggle")
            bVehicleBumps = !bVehicleBumps;
        else if (Sub == "on")
            bVehicleBumps = true;
        else if (Sub == "off")
            bVehicleBumps = false;
        else if (Sub == "damage")
            bVehicleBumpDamage = !bVehicleBumpDamage;
        else if (Sub == "force" && bHasValue)
            VehicleBumpForce = std::clamp(Value, 0.0, 20.0);
        else if (Sub == "boat" && bHasValue)
            VehicleBumpBoatUp = std::clamp(Value, 0.0, 50.0);
        else if (Sub == "speed" && bHasValue)
            VehicleBumpMinSpeedKmh = std::clamp(Value, 0.0, 200.0);
        else if (Sub == "fall" && bHasValue)
        {
            // cheat bumps fall 40     -> always 40 m
            // cheat bumps fall 10 80  -> random between 10 and 80 m
            double Max = Value;

            if (args.size() >= 4)
            {
                try { Max = std::stod(args[3]); } catch (...) {}

                if (!std::isfinite(Max))
                    Max = Value;
            }

            VehicleBumpFallMinMeters = std::clamp((std::min)(Value, Max), 0.0, 1000.0);
            VehicleBumpFallMaxMeters = std::clamp((std::max)(Value, Max), 0.0, 1000.0);
        }
        else if (Sub != "status")
        {
            _this->ClientMessage(FString(L"Usage: cheat bumps [on|off|damage|force <n>|boat <n>|speed <km/h>|fall <min m> [max m]|status]"), FName(L"System"), 3.f);
            return;
        }

        auto Status = std::wstring(L"Vehicle bumps ") + (bVehicleBumps ? L"ON" : L"OFF")
            + L" | damage " + (bVehicleBumpDamage ? L"ON" : L"OFF")
            + L" | force x" + std::format(L"{:.1f}", VehicleBumpForce)
            + L" | boat up x" + std::format(L"{:.1f}", VehicleBumpBoatUp)
            + L" | min speed " + std::format(L"{:.0f}", VehicleBumpMinSpeedKmh) + L" km/h"
            + L" | landed on: up " + std::format(L"{:.0f}-{:.0f}", VehicleBumpFallMinMeters, VehicleBumpFallMaxMeters) + L" m";

        _this->ClientMessage(FString(Status.c_str()), FName(L"System"), 3.f);
    }
    else if (command == "reboots" || command == "respawns")
    {
        auto GameState = UWorld::GetWorld()->GameState;
        auto Manager = GameState ? (UFortGameStateComponent_BlastBerryManager*)GameState->GetComponentByClass(UFortGameStateComponent_BlastBerryManager::StaticClass()) : nullptr;

        if (!Manager)
            return _this->ClientMessage(FString(L"Reboots can only be changed in a Reload match."), FName(), 2.f);

        auto Sub = args.size() >= 2 ? ToLower(args[1]) : std::string();

        if (Sub == "status")
            return _this->ClientMessage(FString(AreRebootsOn() ? L"Reboots are ON." : L"Reboots are OFF."), FName(), 2.f);

        const bool bOn = Sub == "on" ? true : Sub == "off" ? false : !AreRebootsOn();

        if (bOn != AreRebootsOn())
            SetReboots(Manager, bOn);

        _this->ClientMessage(FString(bOn ? L"Reboots ON." : L"Reboots OFF: eliminated players won't respawn."), FName(), 2.f);
    }
    else if (command == "crowns")
    {
        bCrownEveryone = args.size() >= 2 ? ToLower(args[1]) != "off" : !bCrownEveryone;
        _this->ClientMessage(FString(bCrownEveryone ? L"Everyone gets a crown after the bus (wins are Crowned Victory Royales)." : L"Crowns only from winning or picking them up."), FName(), 2.f);
    }
    else if (command == "snow")
    {
        bSnow = args.size() >= 2 ? ToLower(args[1]) != "off" : !bSnow;
        _this->ClientMessage(FString(bSnow ? L"Snow ON." : L"Snow OFF."), FName(), 2.f);
    }
    else if (command == "time")
    {
        // also sent by the slider in each player's Remix Console
        char* End = nullptr;
        struct { float InHours; bool ReturnValue; } Params{ args.size() >= 2 ? strtof(args[1].c_str(), &End) : -1.f };

        if (!End || End == args[1].c_str() || *End || !(Params.InHours >= 0.f && Params.InHours <= 24.f))
            return _this->ClientMessage(FString(L"Usage: cheat time <0-24>"), FName(), 2.f);

        TArray<ADaySequenceActor*> Days;
        GetAll<ADaySequenceActor>(Days);

        for (auto Day : Days)
        {
            if (auto SetTimeOfDay = Day->Class->FindFunction("SetTimeOfDay"))
                Day->ProcessEvent(SetTimeOfDay, &Params);

            Day->ForceNetUpdate();
        }

        printf("[Time] %.2f, %d day actors, worked %d\n", Params.InHours, Days.Num(), Params.ReturnValue);
        Days.Free();
    }
    else if (command == "botcrowns")
    {
        if (args.size() >= 2)
            BotCrownChance = (std::clamp)((float)atof(args[1].c_str()), 0.f, 100.f);

        wchar_t Message[128];
        swprintf_s(Message, L"Bots carry a crown %.4g%% of the time (rolled when each bot leaves the bus).", BotCrownChance);
        _this->ClientMessage(FString(Message), FName(), 2.f);
    }
    else if (command == "gc")
    {
        // cheat gc            -> free memory now
        // cheat gc <seconds>  -> how often it runs automatically (0 = never)
        if (args.size() >= 2)
        {
            char* End = nullptr;
            long Seconds = strtol(args[1].c_str(), &End, 10);

            if (!End || *End != 0 || Seconds < 0)
                return _this->ClientMessage(FString(L"Usage: cheat gc [seconds between collections, 0 = off]"), FName(), 1.f);

            GarbageCollectionSeconds = (int)(std::min)(Seconds, 3600L);
            NextGarbageCollection = 0;
            _this->ClientMessage(FString(GarbageCollectionSeconds ? std::format(L"Memory cleanup every {} seconds.", GarbageCollectionSeconds).c_str() : L"Automatic memory cleanup off."), FName(), 2.f);
            return;
        }

        CollectGarbageNow();
        _this->ClientMessage(FString(L"Freeing unused memory now."), FName(), 2.f);
    }
    else if (command == "vehicles")
    {
        // lists every vehicle the game has (from any playlist), so you know what to summon
        auto Filter = args.size() >= 2 ? ToLower(args[1]) : std::string();

        std::vector<FVehicleEntry> Vehicles;
        GetAllVehicleDefinitions(Vehicles);

        int Shown = 0;
        for (auto& Vehicle : Vehicles)
        {
            if (!Filter.empty() && ToLower(Vehicle.Name).find(Filter) == std::string::npos)
                continue;

            auto Path = UKismetSystemLibrary::Conv_SoftObjectReferenceToString(UKismetSystemLibrary::GetSoftObjectReferenceFromPrimaryAssetId(Vehicle.Id)).ToString();
            printf("[Vehicles] %s  (%s)\n", Vehicle.Name.c_str(), Path.c_str());
            Shown++;
        }

        _this->ClientMessage(FString(std::format(L"{} vehicle(s) listed in the console. Summon one with 'cheat summon <name>'.", Shown).c_str()), FName(), 3.f);
    }
    else if (command == "feature")
    {
        auto Sub = args.size() >= 2 ? args[1] : std::string("list");

        if (ToLower(Sub) == "list")
        {
            std::vector<std::tuple<std::wstring, std::wstring, bool>> Plugins;
            ListGameFeaturePlugins(Plugins);

            int Active = 0;
            for (auto& [Name, Url, bActive] : Plugins)
            {
                if (bActive)
                    Active++;

                printf("[Features] %s %ls\n", bActive ? "ACTIVE  " : "inactive", Name.c_str());
            }

            _this->ClientMessage(FString(std::format(L"{} plugins, {} active. Full list in the console.", Plugins.size(), Active).c_str()), FName(L"System"), 3.f);
        }
        else
        {
            std::wstring Name(Sub.begin(), Sub.end());
            bool bFound = ActivateGameFeaturePlugin(Name);

            if (bFound && std::find(ExtraGameFeaturePlugins.begin(), ExtraGameFeaturePlugins.end(), Name) == ExtraGameFeaturePlugins.end())
                ExtraGameFeaturePlugins.push_back(Name); // keep it on in the next match too

            _this->ClientMessage(FString(bFound ? (L"Activating plugin " + Name).c_str() : (L"No plugin named " + Name + L" (see 'cheat feature list').").c_str()), FName(L"System"), 3.f);
        }
    }
    else if (command == "mapicons")
    {
        SetPlayerMapIconsEnabled(!bPlayerMapIcons);
        _this->ClientMessage(FString(bPlayerMapIcons ? L"Player map icons ON." : L"Player map icons OFF."), FName(L"System"), 3.f);
    }
    else if (command == "permmark")
    {
        bPermanentMarks = !bPermanentMarks;
        _this->ClientMessage(FString(bPermanentMarks ? L"Permanent marks ON." : L"Permanent marks OFF."), FName(L"System"), 3.f);
    }
    else if (command == "sends")
    {
        bProjectileReplacement = !bProjectileReplacement;
        _this->ClientMessage(FString(bProjectileReplacement ? L"sends on." : L"sends off."), FName(L"System"), 3.f);
    }
    else if (command == "findproj")
    {
        TArray<AFortProjectileBase*> Projectiles;
        GetAll<AFortProjectileBase>(Projectiles);

        for (auto& Proj : Projectiles)
        {
            if (!Proj)
                continue;

            printf("[FindProj] class: %s | owner: %s\n",
                UKismetSystemLibrary::GetPathName(Proj->Class).ToString().c_str(),
                Proj->Owner ? UKismetSystemLibrary::GetPathName(Proj->Owner->Class).ToString().c_str() : "null");
        }

        Projectiles.Free();

        // also dump the weapon your pawn is holding
        auto Pawn = (AFortPlayerPawnAthena*)_this->Pawn;
        if (Pawn && Pawn->CurrentWeapon)
            printf("[FindProj] held weapon class: %s\n", UKismetSystemLibrary::GetPathName(Pawn->CurrentWeapon->Class).ToString().c_str());
    }
    else if (command == "findaura")
    {
        // TEMP: lists the Festival aura items this build knows about, and anything aura/siphon-named that's loaded.
        int Total = 0;

        for (auto TypeName : { L"SparksAura", L"SparksAuraItemDefinition", L"SparksAuras" })
        {
            FPrimaryAssetType Type{};
            Type.Name = FName(TypeName);

            TArray<FPrimaryAssetId> Ids;
            UKismetSystemLibrary::GetPrimaryAssetIdList(Type, &Ids);

            printf("[Aura] primary asset type '%ls': %d assets\n", TypeName, Ids.Num());

            for (int32 i = 0; i < Ids.Num() && i < 40; i++)
            {
                auto Soft = UKismetSystemLibrary::GetSoftObjectReferenceFromPrimaryAssetId(Ids[i]);
                printf("[Aura]   %s -> %s\n", Ids[i].PrimaryAssetName.ToString().c_str(), UKismetSystemLibrary::Conv_SoftObjectReferenceToString(Soft).ToString().c_str());
                Total++;
            }

            Ids.Free();
        }

        for (int i = 0; i < UObject::GObjects->Num(); i++)
        {
            auto Object = UObject::GObjects->GetByIndex(i);

            if (!Object || !Object->Class)
                continue;

            auto ClassName = Object->Class->GetName();

            if (ClassName == "SparksAuraItemDefinition" && !Object->IsDefaultObject())
            {
                auto Sustain = (TSoftObjectPtr<UObject>*)((uint8*)Object + 0x4D0);
                printf("[Aura] loaded aura %s sustain=%s\n", UKismetSystemLibrary::GetPathName(Object).ToString().c_str(), UKismetSystemLibrary::Conv_SoftObjectReferenceToString(*Sustain).ToString().c_str());
                Total++;
                continue;
            }

            auto Path = ToLower(UKismetSystemLibrary::GetPathName(Object).ToString());

            if ((Path.find("siphon") != std::string::npos || Path.find("aura") != std::string::npos) && (Object->IsA(UClass::StaticClass()) || ClassName == "NiagaraSystem"))
                printf("[Aura] asset (%s): %s\n", ClassName.c_str(), Path.c_str());
        }

        // Every gameplay cue the game knows (loaded or not) is listed in the cue manager's cue set. These are the only
        // effects the server can make players see, so an aura has to be one of them to be usable.
        std::vector<std::string> Words;

        if (args.size() >= 2)
            Words.push_back(ToLower(args[1]));
        else
            Words = { "aura", "spark", "jam", "festival", "siphon", "pilgrim" };

        int CueTotal = 0, CueMatches = 0;

        for (int i = 0; i < UObject::GObjects->Num(); i++)
        {
            auto Object = UObject::GObjects->GetByIndex(i);

            if (!Object || Object->IsDefaultObject() || !Object->IsA(UGameplayCueManager::StaticClass()))
                continue;

            auto CueSet = ((UGameplayCueManager*)Object)->RuntimeGameplayCueObjectLibrary.CueSet;

            if (!CueSet)
                continue;

            for (auto& Cue : CueSet->GameplayCueData)
            {
                CueTotal++;
                auto Tag = Cue.GameplayCueTag.TagName.ToString();
                auto Package = ((FName*)((uint8*)&Cue + 0x8))->ToString();
                auto Asset = ((FName*)((uint8*)&Cue + 0xC))->ToString();
                auto Haystack = ToLower(Tag + " " + Package);

                bool bMatch = false;

                for (auto& Word : Words)
                    bMatch |= Haystack.find(Word) != std::string::npos;

                if (!bMatch)
                    continue;

                CueMatches++;
                printf("[Aura] cue %s -> %s.%s\n", Tag.c_str(), Package.c_str(), Asset.c_str());
            }
        }

        printf("[Aura] gameplay cues: %d known, %d matching\n", CueTotal, CueMatches);
        printf("[Aura] done, %d aura items\n", Total);
        _this->ClientMessage(FString(L"Check the console for [Aura] lines."), FName(), 1.f);
    }
    else if (command == "cue")
    {
        // cheat cue <tag>        -> play it once (a burst)
        // cheat cue <tag> loop   -> keep it on you (a looping effect, like an aura)
        // cheat cue <tag> stop   -> take a looping one off again
        if (args.size() < 2)
            return _this->ClientMessage(FString(L"Usage: cheat cue <GameplayCue.tag> [loop|stop]  (find tags with cheat findaura)"), FName(), 3.f);

        auto Pawn = _this->MyFortPawn;

        if (!Pawn)
            return _this->ClientMessage(FString(L"You need to be alive."), FName(), 2.f);

        std::wstring TagName(args[1].begin(), args[1].end());
        FGameplayTag Tag{};
        Tag.TagName = FName(TagName.c_str());

        FGameplayCueParameters Parameters{};
        Parameters.Instigator = Pawn;
        Parameters.EffectCauser = Pawn;
        Parameters.SourceObject = Pawn;
        auto PawnLocation = Pawn->K2_GetActorLocation();
        *(FVector*)&Parameters.Location = PawnLocation;
        Parameters.TargetAttachComponent = Pawn->RootComponent;

        auto Mode = args.size() >= 3 ? args[2] : std::string();

        if (Mode == "loop")
            UGameplayCueFunctionLibrary::AddGameplayCueOnActor(Pawn, Tag, Parameters);
        else if (Mode == "stop")
            UGameplayCueFunctionLibrary::RemoveGameplayCueOnActor(Pawn, Tag, Parameters);
        else
            UGameplayCueFunctionLibrary::ExecuteGameplayCueOnActor(Pawn, Tag, Parameters);

        printf("[Cue] %s %s on %s\n", Mode.empty() ? "played" : Mode.c_str(), args[1].c_str(), Pawn->GetName().c_str());
        _this->ClientMessage(FString((L"Cue " + (Mode.empty() ? std::wstring(L"played") : std::wstring(Mode.begin(), Mode.end())) + L": " + TagName).c_str()), FName(), 2.f);
    }
    else if (command == "findflare")
    {
        // Fire the flare gun first, then run this within a few seconds.
        // 1) live actors whose path contains "flare"
        TArray<AActor*> Actors;
        GetAll<AActor>(Actors);

        for (auto& Actor : Actors)
        {
            if (!Actor)
                continue;

            auto Path = UKismetSystemLibrary::GetPathName(Actor).ToString();
            auto Lower = ToLower(Path);

            if (Lower.find("flare") != std::string::npos)
                printf("[FindFlare] actor: %s | class: %s\n", Path.c_str(), UKismetSystemLibrary::GetPathName(Actor->Class).ToString().c_str());
        }

        Actors.Free();

        // 2) classes and item definitions with "flare" in the name
        for (int i = 0; i < UObject::GObjects->Num(); i++)
        {
            auto Object = UObject::GObjects->GetByIndex(i);

            if (!Object || !Object->Class)
                continue;

            auto Path = ToLower(UKismetSystemLibrary::GetPathName(Object).ToString());

            if (Path.find("flare") != std::string::npos && (Object->IsA(UClass::StaticClass()) || Object->IsA(UFortItemDefinition::StaticClass())))
                printf("[FindFlare] asset: %s\n", Path.c_str());
        }

        _this->ClientMessage(FString(L"Check the console for [FindFlare] lines."), FName(), 1.f);
    }
    else if (command == "god")
    {
        if (!_this->Pawn)
        {
            _this->ClientMessage(FString(L"You don't have a pawn. Please jump out of the bus"), FName(), 1.f);
            return;
        }

        _this->Pawn->bCanBeDamaged ^= 1;
        _this->ClientMessage(FString(L"Toggled god mode!"), FName(), 1.f);
    }
    else if (command == "summon" || command == "spawn" || command == "spawnactor")
    {
        // ported from Magnesium: cheat summon <name/class/path> [X Y Z] [count] [s<size> | s<X,Y,Z>] [h<meters>] [hp<health>] [direction] [p<pitch>]
        const wchar_t* Usage = L"Usage: cheat summon <name/class/path> [X Y Z] [count] [s<size> | s<X,Y,Z>] [h<meters>] [hp<health>] [N/E/S/W...] [p<pitch>]";

        if (!_this->Pawn)
        {
            _this->ClientMessage(FString(L"No pawn found!"), FName(), 1.f);
            return;
        }

        if (args.size() < 2)
        {
            _this->ClientMessage(FString(Usage), FName(), 1.f);
            return;
        }

        auto Arg = args[1];
        auto Lower = ToLower(Arg);
        UClass* Class = nullptr;

        // 32.11 vehicles by name (car, taxi, truck, helicopter, boat...) through their vehicle definitions
        auto VehicleClassFor = [&](const std::string& Name) -> UClass*
            {
                auto* Definition = ResolveVehicle(Name);
                return Definition ? ResolveSoftClass(Definition->VehicleActorClass) : nullptr;
            };

        static const std::vector<std::string> DidyVehicleWords = { "car", "sportscar", "whiplash", "taxi", "lowrider", "truck", "bigrig",
            "helicopter", "choppa", "hoagie", "boat", "motorboat", "plane", "biplane", "hoverboard", "driftboard" };

        if (std::find(DidyVehicleWords.begin(), DidyVehicleWords.end(), Lower) != DidyVehicleWords.end())
            Class = VehicleClassFor(Lower);

        if (!Class)
            Class = FindLoadedClass(Arg);

        if (!Class)
        {
            if (auto Alias = CheatObjectAliases.find(Lower); Alias != CheatObjectAliases.end())
                Class = LoadClassPath(Alias->second);
        }

        if (!Class)
            Class = VehicleClassFor(Lower);

        // vehicles that aren't in this playlist (not loaded): find them in the full vehicle list and load them
        if (!Class && Arg[0] != '/')
            Class = LoadVehicleAnywhere(Arg);

        if (!Class && Arg[0] == '/')
            Class = LoadClassPath(Arg);

        if (!Class)
        {
            _this->ClientMessage(FString(L"Failed to find class! Try passing it as a path or check your spelling"), FName(), 1.f);
            return;
        }

        FVector Loc = GetSpawnLocation();
        FRotator Rotation = _this->Pawn->K2_GetActorRotation();
        Rotation.Pitch = 0;
        Rotation.Roll = 0;

        bool bHasLocation = false, bHasHealth = false;
        int Count = 1;
        float HeightMeters = 0.f, Health = 0.f;
        FVector Scale(1, 1, 1);

        static const std::map<std::string, float> DirectionToYaw = {
            { "n", 0.f }, { "e", 90.f }, { "s", 180.f }, { "w", 270.f }, { "ne", 45.f }, { "se", 135.f }, { "sw", 225.f }, { "nw", 315.f } };

        for (size_t i = 2; i < args.size(); i++)
        {
            auto Token = ToLower(args[i]);
            float Value = 0.f;

            if (auto Dir = DirectionToYaw.find(Token); Dir != DirectionToYaw.end())
            {
                Rotation.Yaw = Dir->second;
                continue;
            }

            if (Token.size() > 2 && Token.starts_with("hp"))
            {
                if (!ParseCheatFloat(Token.substr(2), Health))
                    return _this->ClientMessage(FString(L"Invalid summon health. Use hp1 for 1 health or hp100 for 100 health."), FName(), 1.f);

                bHasHealth = true;
                continue;
            }

            if (Token.size() > 1 && Token[0] == 'h')
            {
                if (!ParseCheatFloat(Token.substr(1), HeightMeters))
                    return _this->ClientMessage(FString(L"Invalid summon height. Use h10 for 10 meters up."), FName(), 1.f);

                continue;
            }

            if (Token.size() > 1 && Token[0] == 's')
            {
                auto Parts = Token.substr(1);
                float X = 0, Y = 0, Z = 0;
                auto C1 = Parts.find(','), C2 = C1 == std::string::npos ? std::string::npos : Parts.find(',', C1 + 1);

                if (C1 == std::string::npos && ParseCheatFloat(Parts, X))
                    Scale = FVector(X, X, X);
                else if (C2 != std::string::npos && ParseCheatFloat(Parts.substr(0, C1), X) && ParseCheatFloat(Parts.substr(C1 + 1, C2 - C1 - 1), Y) && ParseCheatFloat(Parts.substr(C2 + 1), Z))
                    Scale = FVector(X, Y, Z);
                else
                    return _this->ClientMessage(FString(L"Invalid summon size. Use s2 (or s1,1,5 per-axis)."), FName(), 1.f);

                continue;
            }

            if ((Token[0] == 'p' || Token[0] == 'r') && Token.size() > 1 && ParseCheatFloat(Token.substr(1), Value))
            {
                Rotation.Pitch = Value;
                continue;
            }

            float X = 0, Y = 0, Z = 0;
            if (!bHasLocation && i + 2 < args.size() && ParseCheatFloat(args[i], X) && ParseCheatFloat(args[i + 1], Y) && ParseCheatFloat(args[i + 2], Z))
            {
                Loc = FVector(X, Y, Z);
                bHasLocation = true;
                i += 2;
                continue;
            }

            char* End = nullptr;
            long Parsed = strtol(Token.c_str(), &End, 10);
            if (End && *End == 0)
            {
                Count = (int)Parsed;
                continue;
            }

            return _this->ClientMessage(FString(L"Invalid summon argument. Use count, X Y Z, s2, h10, hp100, p45, or a compass direction."), FName(), 1.f);
        }

        if (Count < 1 || Count > 50)
            return _this->ClientMessage(FString(L"Summon count must be between 1 and 50."), FName(), 1.f);

        Loc.Z += HeightMeters * 100.f;

        const bool bVehicle = Class->IsSubclassOf(AFortAthenaVehicle::StaticClass());
        int Spawned = 0;

        for (int i = 0; i < Count; i++)
        {
            auto Actor = SpawnActor<AActor>(Class, Loc, Rotation, bVehicle ? (AActor*)_this->Pawn : nullptr);
            if (!Actor)
                continue;

            if (Scale.X != 1.f || Scale.Y != 1.f || Scale.Z != 1.f)
                Actor->SetActorScale3D(Scale);

            if (bVehicle)
            {
                auto Vehicle = (AFortAthenaVehicle*)Actor;
                Vehicle->SetShouldDealDamage(true);
                Vehicle->bDisableUpdateIngoredPawnsForDamage = false;

                if (bHasHealth && Vehicle->HealthSet)
                {
                    Vehicle->HealthSet->Health.CurrentValue = Health;
                    Vehicle->HealthSet->Health.BaseValue = Health;
                    Vehicle->OnRep_HealthSet();

                    if (Health <= 0.f)
                        Vehicle->DestroyVehicle();
                }
            }
            else if (bHasHealth)
            {
                if (Actor->IsA(AFortPawn::StaticClass()))
                    ((AFortPawn*)Actor)->SetHealth(Health);
                else if (Actor->IsA(ABuildingActor::StaticClass()))
                    ((ABuildingActor*)Actor)->SetHealth(Health);
            }

            Actor->ForceNetUpdate();
            Spawned++;
        }

        _this->ClientMessage(FString(std::format(L"Spawned {} actor(s)! (s{},{},{} h{}m{})", Spawned, Scale.X, Scale.Y, Scale.Z, HeightMeters,
            bHasHealth ? std::format(L" hp{}", Health) : std::wstring()).c_str()), FName(), 1.f);
    }
    else if (command == "giveitem" || command == "give")
    {
        // ported from Magnesium: cheat give <WID/path/shortcut> [count]
        if (args.size() != 2 && args.size() != 3)
        {
            _this->ClientMessage(FString(L"Usage: cheat give <WID/path/shortcut> [Count]"), FName(), 1.f);
            return;
        }

        auto ItemDefinition = FindItemForCheat(args[1]);

        if (!ItemDefinition)
        {
            _this->ClientMessage(FString(L"Failed to find item! Try passing it as a path or check your spelling"), FName(), 1.f);
            return;
        }

        int32 MaxStackSize = ItemDefinition->GetMaxStackSize(nullptr);

        if (MaxStackSize <= 0 || MaxStackSize > 999999)
            MaxStackSize = 999;

        // default: a full stack (traps: 6), like Magnesium
        int32 Count = ItemDefinition->IsA(UFortTrapItemDefinition::StaticClass()) ? 6 : MaxStackSize;

        if (args.size() == 3)
        {
            char* End = nullptr;
            long Parsed = strtol(args[2].c_str(), &End, 10);

            if (!End || *End != 0 || Parsed < 1)
            {
                _this->ClientMessage(FString(L"Count must be a whole number of at least 1."), FName(), 1.f);
                return;
            }

            Count = (int32)(std::min)(Parsed, 999999L);
        }

        Count = (std::max)(1, (std::min)(Count, MaxStackSize));

        auto Pawn = _this->MyFortPawn;
        if (!Pawn)
        {
            _this->ClientMessage(FString(L"No pawn found!"), FName(), 1.f);
            return;
        }

        FVector PawnLoc = Pawn->K2_GetActorLocation();
        FVector Forward = Pawn->GetActorForwardVector();

        const float RandomAngleVariation = ((float)rand() * 0.00109866634f) - 18.f;
        const float FinalAngle = RandomAngleVariation * 0.017453292519943295f;

        FVector FinalLoc(PawnLoc.X + Forward.X * 450.f + cos(FinalAngle) * 100.f,
            PawnLoc.Y + Forward.Y * 450.f + sin(FinalAngle) * 100.f,
            PawnLoc.Z + 50.f);

        auto Pickup = SpawnPickup(FinalLoc, ItemDefinition, Count, 0, EFortPickupSourceTypeFlag::Other, EFortPickupSpawnSource::Unset, Pawn);

        if (!Pickup)
        {
            _this->ClientMessage(FString(L"Failed to give item."), FName(), 1.f);
            return;
        }

        Pawn->ServerHandlePickup(Pickup, Pickup->PickupLocationData.FlyTime, FVector(), true);
        _this->ClientMessage(FString((L"Gave " + std::to_wstring(Count) + L" item(s)!").c_str()), FName(), 1.f);
    }
    else if (command == "launch")
    {
        if (!_this->Pawn)
        {
            _this->ClientMessage(FString(L"You don't have a pawn. Please jump out of the bus"), FName(), 1.f);
            return;
        }

        if (args.size() != 4)
        {
            _this->ClientMessage(FString(L"Usage: cheat launch <x> <y> <z>"), FName(), 1.f);
            return;
        }

        double X = strtod(args[1].c_str(), nullptr);
        double Y = strtod(args[2].c_str(), nullptr);
        double Z = strtod(args[3].c_str(), nullptr);

        auto Pawn = (AFortPawn*)_this->Pawn;
        Pawn->LaunchCharacterJump(FVector(X, Y, Z), false, false, true, true);

        _this->ClientMessage(FString(L"Launched player!"), FName(), 1.f);
    }
    else if (command == "botdebug")
    {
        if (!_this->CheatManager)
        {
            UClass* CheatClass = _this->CheatClass.Get();
            if (!CheatClass)
                CheatClass = UFortCheatManager::StaticClass();
        }

        auto CheatManager = (UFortCheatManager*)_this->CheatManager;

        UKismetSystemLibrary::ExecuteConsoleCommand(UWorld::GetWorld(), FString(L"Phoebe.Minimap 1"), _this);

        if (CheatManager)
            CheatManager->BotToggleDebugMiniMap();

        _this->ClientMessage(FString(CheatManager ? L"Bot debug minimap toggled." : L"Could not create cheat manager."), FName(L"System"), 5.f);
    }
    else if (command == "s" || command == "savewaypoint")
    {
        if (args.size() < 2)
        {
            _this->ClientMessage(FString(L"Usage: cheat savewaypoint <name> [override]"), FName(), 1.f);
            return;
        }

        if (!_this->Pawn)
        {
            _this->ClientMessage(FString(L"Couldn't find a pawn!"), FName(), 1.f);
            return;
        }

        FVector PawnLocation = _this->Pawn->K2_GetActorLocation();

        if (PawnLocation.X == 0.0 && PawnLocation.Y == 0.0 && PawnLocation.Z == 0.0)
        {
            _this->ClientMessage(FString(L"Failed to save a waypoint."), FName(), 1.f);
            return;
        }

        auto It = Waypoints.find(args[1]);

        if (It != Waypoints.end())
        {
            if (args.size() >= 3 && (args[2] == "override" || args[2] == "o"))
            {
                It->second.clear();
                It->second.push_back(PawnLocation);
                _this->ClientMessage(FString(L"Waypoint overridden successfully!"), FName(), 1.f);
            }
            else
            {
                _this->ClientMessage(FString(L"A waypoint with this name already exists! Add 'override' to replace it."), FName(), 1.f);
            }
        }
        else
        {
            Waypoints[args[1]] = { PawnLocation };
            _this->ClientMessage(FString(L"Waypoint saved! Use cheat waypoint <name> to teleport there."), FName(), 1.f);
        }
        }
    else if (command == "w" || command == "waypoint")
    {
        if (args.size() < 2)
        {
            _this->ClientMessage(FString(L"Usage: cheat waypoint <name>"), FName(), 1.f);
            return;
        }

        auto It = Waypoints.find(args[1]);

        if (It == Waypoints.end() || It->second.empty())
        {
            _this->ClientMessage(FString(L"A saved waypoint with this name was not found!"), FName(), 1.f);
            return;
        }

        if (!_this->Pawn)
        {
            _this->ClientMessage(FString(L"Couldn't find a pawn to teleport!"), FName(), 1.f);
            return;
        }

        FVector Destination = It->second.back();

        if (args.size() >= 3 && (args[2] == "previous" || args[2] == "p"))
        {
            if (It->second.size() < 2)
            {
                _this->ClientMessage(FString(L"No previous waypoint available for this name!"), FName(), 1.f);
                return;
            }

            Destination = It->second[It->second.size() - 2];
        }

        auto Pawn = (AFortPawn*)_this->Pawn;
        Pawn->K2_TeleportTo(Destination, Pawn->K2_GetActorRotation());
        Pawn->LaunchCharacterJump(FVector(0.0, 0.0, -10000000.0), false, false, true, true);

        _this->ClientMessage(FString(L"Teleported to waypoint!"), FName(), 1.f);
        }
    else if (command == "flare")
    {
        if (!_this->Pawn || !_this->PlayerState)
            return;

        auto MyTeam = ((AFortPlayerStateAthena*)_this->PlayerState)->TeamIndex;
        FVector MyLoc = _this->Pawn->K2_GetActorLocation();

        TArray<AFortPlayerPawnAthena*> Pawns;
        GetAll<AFortPlayerPawnAthena>(Pawns);

        AFortPlayerPawnAthena* Nearest = nullptr;
        double BestDist = 1e300;

        for (auto& Pawn : Pawns)
        {
            if (!Pawn || Pawn == _this->Pawn || !Pawn->PlayerState || Pawn->GetHealth() <= 0.f)
                continue;

            auto PS = (AFortPlayerStateAthena*)Pawn->PlayerState;

            if (PS->TeamIndex == MyTeam)
                continue;

            FVector P = Pawn->K2_GetActorLocation();
            double Dx = P.X - MyLoc.X, Dy = P.Y - MyLoc.Y, Dz = P.Z - MyLoc.Z;
            double Dist = Dx * Dx + Dy * Dy + Dz * Dz;

            if (Dist < BestDist)
            {
                BestDist = Dist;
                Nearest = Pawn;
            }
        }

        Pawns.Free();

        if (Nearest)
        {
            MarkActorWithFlare(Nearest, MyTeam);
        }

        _this->ClientMessage(FString(Nearest ? L"Marked nearest enemy." : L"No enemy found."), FName(L"System"), 5.f);
        }
    else if (command == "tpbot")
    {
        auto GameMode = (AFortGameModeAthena*)UWorld::GetWorld()->AuthorityGameMode;

        if (!_this->Pawn || !GameMode)
        {
            _this->ClientMessage(FString(L"You don't have a pawn. Please jump out of the bus"), FName(), 1.f);
            return;
        }

        FVector MyLoc = _this->Pawn->K2_GetActorLocation();
        AFortAthenaAIBotController* NearestBot = nullptr;
        double BestDist = 1e300;

        for (auto& Bot : GameMode->AliveBots)
        {
            if (!Bot || !Bot->PlayerBotPawn)
                continue;

            FVector Loc = ((AFortPlayerPawnAthena*)Bot->PlayerBotPawn)->K2_GetActorLocation();
            double Dx = Loc.X - MyLoc.X, Dy = Loc.Y - MyLoc.Y, Dz = Loc.Z - MyLoc.Z;
            double Dist = Dx * Dx + Dy * Dy + Dz * Dz;

            if (Dist < BestDist)
            {
                BestDist = Dist;
                NearestBot = Bot;
            }
        }

        if (NearestBot)
        {
            FVector Fwd = _this->Pawn->GetActorForwardVector();
            FVector Dest(MyLoc.X + Fwd.X * 350.0, MyLoc.Y + Fwd.Y * 350.0, MyLoc.Z);

            NearestBot->StopMovement();
            ((AFortPlayerPawnAthena*)NearestBot->PlayerBotPawn)->K2_TeleportTo(Dest, _this->Pawn->K2_GetActorRotation());
        }

        _this->ClientMessage(FString(NearestBot ? L"Nearest bot teleported." : L"No living bot found."), FName(L"System"), 5.f);
        }
    else if (command == "startaircraft")
    {
        auto GamePhaseLogic = UFortGameStateComponent_BattleRoyaleGamePhaseLogic::Get(_this);

        if (!GamePhaseLogic)
        {
            _this->ClientMessage(FString(L"Game phase logic not found."), FName(), 1.f);
            return;
        }

        StartAircraftPhase(GamePhaseLogic);
        _this->ClientMessage(FString(L"Started the aircraft phase."), FName(), 1.f);
        }
    else
    {
        _this->ClientMessage(FString(L"Unknown command. Type 'cheat help' for the list."), FName(L"System"), 5.f);
    }
}
static FIndicatedActorData FlareIndicatorData{};
static bool bFlareIndicatorBuilt = false;

static UObject* LoadAssetByPath(const wchar_t* Path)
{
    auto SoftPath = UKismetSystemLibrary::MakeSoftObjectPath(FString(Path));
    auto Asset = UKismetSystemLibrary::LoadAsset_Blocking(UKismetSystemLibrary::Conv_SoftObjPathToSoftObjRef(SoftPath));

    if (!Asset)
        printf("[Load] failed to load %ls\n", Path);

    return Asset;
}

// Same marker the shadow tracker (wid_waffletruck_pistol_tracking, group 'ReconGun') sends,
// copied from its [MarkDump] so flares work without firing a tracker first.
static FIndicatedActorData& GetFlareIndicatorData()
{
    static int32 ParticleIndex = -1, SoundIndex = -1;
    auto Alive = [](UObject* Object, int32 Index) { return Object && Index >= 0 && UObject::GObjects->GetByIndex(Index) == Object; };

    if (bFlareIndicatorBuilt)
    {
        // garbage collection may have freed the effect/sound since: load them again
        auto& D = FlareIndicatorData;

        if (!Alive((UObject*)D.ParticleSystemData.ParticleSystem, ParticleIndex))
        {
            D.ParticleSystemData.ParticleSystem = (UParticleSystem*)LoadAssetByPath(L"/Game/Athena/Items/Gameplay/Lotus/Scooter/FX/P_Lotus_Scooter_Flare.P_Lotus_Scooter_Flare");
            ParticleIndex = D.ParticleSystemData.ParticleSystem ? ((UObject*)D.ParticleSystemData.ParticleSystem)->GetIndex() : -1;
        }

        if (!Alive((UObject*)D.Sound, SoundIndex))
        {
            D.Sound = (USoundBase*)LoadAssetByPath(L"/Game/Athena/Sounds/Weapons/WaffleTruck_Pistol_Tracking/WaffleTruck_Player_Indicated_Cue.WaffleTruck_Player_Indicated_Cue");
            SoundIndex = D.Sound ? ((UObject*)D.Sound)->GetIndex() : -1;
        }

        return FlareIndicatorData;
    }

    bFlareIndicatorBuilt = true;

    auto& D = FlareIndicatorData;
    D.GroupIdentifier = FString(L"FlareMarker"); // own group so tracker group removals don't clear flare marks
    D.duration = 20.f;
    D.StepTime = 0.1f;
    D.IndicatorOffset = FVector(0.f, 0.f, 90.f);
    D.IndicatorDBNOOffset = FVector(0.f, 0.f, 30.f);
    D.ShareActorWith = EShareActorWith::AllTeam;
    D.ShareActorWithMask = 0;
    D.DisplayTeamOverride = 255;

    D.ScaleAndOpacityData.SmallSizeDistance = 7500.f;
    D.ScaleAndOpacityData.LargestSizeDistance = 10.f;
    D.ScaleAndOpacityData.SmallScale = 0.5f;
    D.ScaleAndOpacityData.LargestScale = 0.8f;
    D.ScaleAndOpacityData.FarAwayScale = 0.35f;
    D.ScaleAndOpacityData.FarAwayOpacity = 1.f;
    D.ScaleAndOpacityData.MaxScaleAndFadePercent = 0.1f;

    D.ParticleSystemData.ParticleSystem = (UParticleSystem*)LoadAssetByPath(L"/Game/Athena/Items/Gameplay/Lotus/Scooter/FX/P_Lotus_Scooter_Flare.P_Lotus_Scooter_Flare");
    D.ParticleSystemData.ParticleSystemActorParamName = FName(L"BoneSocketActor");
    D.ParticleSystemData.ParticleSystemVectorParamName = FName(L"WorldOffset");
    D.ParticleSystemData.ParticleSystemOffset = FVector(0.f, 0.f, 100.f);
    D.ParticleSystemData.ParticleSystemDBNOOffset = FVector(0.f, 0.f, 0.f);

    D.Sound = (USoundBase*)LoadAssetByPath(L"/Game/Athena/Sounds/Weapons/WaffleTruck_Pistol_Tracking/WaffleTruck_Player_Indicated_Cue.WaffleTruck_Player_Indicated_Cue");
    ParticleIndex = D.ParticleSystemData.ParticleSystem ? ((UObject*)D.ParticleSystemData.ParticleSystem)->GetIndex() : -1;
    SoundIndex = D.Sound ? ((UObject*)D.Sound)->GetIndex() : -1;
    D.StateImageOverride = (EIndicatorStateImage)29;
    D.StateIndexOverride = -1;
    D.bClampToScreen = 1;
    D.bHideStateImage = 0;
    D.bOnlyDisplayWhenStencilingIsDisabled = 0;

    return FlareIndicatorData;
}

void MarkActorWithFlare(AActor* Actor, uint8 OnlyTeam = 255)
{
    if (!Actor)
        return;

    auto& Data = GetFlareIndicatorData();

    TArray<AFortPlayerControllerAthena*> Players;
    GetAll<AFortPlayerControllerAthena>(Players);

    for (auto& PC : Players)
    {
        if (!PC || !PC->PlayerState)
            continue;

        if (OnlyTeam != 255 && ((AFortPlayerStateAthena*)PC->PlayerState)->TeamIndex != OnlyTeam)
            continue;

        TArray<AActor*> Actors;
        Actors.Add(Actor);

        UFortIndicatedActorManagementLibrary::AddActorsToIndicatedList(PC, Actors, Data,
            /*bAddAsUnique*/ true, /*bAllowOwningPlayer*/ false, /*bReplaceExistingEntry*/ true, /*bRefreshExistingEntry*/ true);

        Actors.Free();
    }

    Players.Free();
}
// ---- Player map icons (ported from Magnesium's "Player Map Icons") ----
// Gives every player/bot pawn a replicated FortMiniMapComponent with their character's portrait,
// so they show up on the map and minimap. Toggle with 'cheat mapicons'.

bool bPlayerMapIcons = true;
static constexpr float PlayerMapIconViewableDistance = 500000.f;
static std::unordered_map<AFortPlayerPawnAthena*, UFortMiniMapComponent*> PlayerMapIcons;
static std::unordered_map<AFortPlayerPawnAthena*, int> PlayerMapIconFailures;
static UWorld* PlayerMapIconWorld = nullptr;
static ULONGLONG LastPlayerMapIconScan = 0;

static UTexture2D* GetPlayerMapIconTexture(AFortPlayerPawnAthena* Pawn)
{
    UAthenaCharacterItemDefinition* Character = Pawn->CosmeticLoadout.Character;

    if (!Character && Pawn->Controller && Pawn->Controller->IsA(AFortPlayerControllerAthena::StaticClass()))
        Character = ((AFortPlayerControllerAthena*)Pawn->Controller)->CosmeticLoadoutPC.Character;

    if (Character)
    {
        auto SoftImage = Character->GetSmallPreviewImage();

        if (auto Texture = SoftImage.Get())
            return Texture;

        if (auto Loaded = UKismetSystemLibrary::LoadAsset_Blocking(*(TSoftObjectPtr<UObject>*)&SoftImage))
            if (Loaded->IsA(UTexture2D::StaticClass()))
                return (UTexture2D*)Loaded;
    }

    // same generic fallback portrait Magnesium uses
    static UTexture2D* Fallback = nullptr;
    static bool bTriedFallback = false;

    if (!bTriedFallback)
    {
        bTriedFallback = true;
        auto Loaded = LoadAssetByPath(L"/Game/UI/Foundation/Textures/Icons/Heroes/Athena/Soldier/T-Soldier-HID-001-Athena-Commando-F-L.T-Soldier-HID-001-Athena-Commando-F-L");
        Fallback = Loaded && Loaded->IsA(UTexture2D::StaticClass()) ? (UTexture2D*)Loaded : nullptr;
    }

    return Fallback;
}

static void ApplyPlayerMapIconVisibility(UFortMiniMapComponent* Component, AFortPlayerPawnAthena* Pawn)
{
    Component->SetMiniMapIndicatorIsVisible(bPlayerMapIcons);
    Component->SetMiniMapIndicatorIsVisibleOnMap(bPlayerMapIcons);
    Component->SetMiniMapIndicatorIsVisibleOnMiniMap(bPlayerMapIcons);
    Component->OnRep_MiniMapData();
    Pawn->ForceNetUpdate();
}

static bool EnsurePlayerMapIcon(AFortPlayerPawnAthena* Pawn)
{
    auto Texture = GetPlayerMapIconTexture(Pawn);
    if (!Texture)
        return false;

    auto Component = (UFortMiniMapComponent*)Pawn->GetComponentByClass(UFortMiniMapComponent::StaticClass());

    if (!Component)
    {
        FTransform Transform{};
        Transform.Rotation.W = 1.0;
        Transform.Scale3D = FVector(1.0, 1.0, 1.0);

        Component = (UFortMiniMapComponent*)Pawn->AddComponentByClass(UFortMiniMapComponent::StaticClass(), false, Transform, false);
    }

    if (!Component)
        return false;

    Component->SetIsReplicated(true);
    Component->Activate(true);

    FLinearColor White{};
    White.R = White.G = White.B = White.A = 1.f;

    Component->SetupMiniMapComponent(Texture, White, White, 0.f, 0.f);
    Component->SetMiniMapIcon(Texture);
    Component->SetMiniMapViewableDistance(PlayerMapIconViewableDistance);
    ApplyPlayerMapIconVisibility(Component, Pawn);

    PlayerMapIcons[Pawn] = Component;
    return true;
}

void UpdatePlayerMapIcons()
{
    auto World = UWorld::GetWorld();

    if (World != PlayerMapIconWorld)
    {
        PlayerMapIconWorld = World;
        PlayerMapIcons.clear();
        PlayerMapIconFailures.clear();
    }

    if (!World || !bPlayerMapIcons)
        return;

    auto Now = GetTickCount64();
    if (Now - LastPlayerMapIconScan < 1000)
        return;

    LastPlayerMapIconScan = Now;

    TArray<AFortPlayerPawnAthena*> Pawns;
    GetAll<AFortPlayerPawnAthena>(Pawns);

    int Configured = 0;

    for (auto Pawn : Pawns)
    {
        if (!Pawn || Pawn->IsDefaultObject() || !Pawn->PlayerState)
            continue;

        auto It = PlayerMapIcons.find(Pawn);

        // pawn already done (and it's still the same component, not a recycled pawn address)
        if (It != PlayerMapIcons.end() && Pawn->GetComponentByClass(UFortMiniMapComponent::StaticClass()) == It->second)
            continue;

        auto& Failures = PlayerMapIconFailures[Pawn];
        if (Failures >= 10)
            continue;

        if (!EnsurePlayerMapIcon(Pawn))
            Failures++;

        // spread the work out a bit
        if (++Configured >= 8)
            break;
    }

    Pawns.Free();
}

void SetPlayerMapIconsEnabled(bool bEnabled)
{
    bPlayerMapIcons = bEnabled;

    TArray<AFortPlayerPawnAthena*> Pawns;
    GetAll<AFortPlayerPawnAthena>(Pawns);

    for (auto Pawn : Pawns)
    {
        auto It = Pawn ? PlayerMapIcons.find(Pawn) : PlayerMapIcons.end();

        if (It != PlayerMapIcons.end() && Pawn->GetComponentByClass(UFortMiniMapComponent::StaticClass()) == It->second)
            ApplyPlayerMapIconVisibility(It->second, Pawn);
    }

    Pawns.Free();
}

void AFortPlayerControllerAthena__PostLoad()
{
    auto PlayerControllerClass = AFortPlayerControllerAthena::StaticClass();

    auto DefaultPlayerControllerZone = AFortPlayerControllerZone::GetDefaultObj();
    Hook(ImageBase + 0x1C9AC68, GetPlayerViewPoint, GetPlayerViewPointOG);
    Hook<AFortPlayerControllerAthena>(uint32(0x12D), DefaultPlayerControllerZone->VTable[0x12D]);
    Hook<AFortPlayerControllerAthena>(uint32(0x28C), DefaultPlayerControllerZone->VTable[0x28C]);
    ExecHook(PlayerControllerClass->FindFunction("ServerAcknowledgePossession"), ServerAcknowledgePossession);
    Hook<AFortPlayerControllerAthena>(uint32(0x1FB), ServerCheat);
    Hook<AFortPlayerControllerAthena>(uint32(0x283), AFortPlayerController::GetDefaultObj()->VTable[0x283]);
    Hook(ImageBase + 0x921754C, OnPawnDied, OnPawnDiedOG);
    Rel32Hook(ImageBase + 0x925B829 + 1, StartRespawnTimer);
    ExecHook(PlayerControllerClass->FindFunction("ServerSetMultiProductCosmeticLoadout"), ServerSetMultiProductCosmeticLoadout);
    ExecHook(PlayerControllerClass->FindFunction("ServerPlaySquadQuickChatMessage"), ServerPlaySquadQuickChatMessage);
    Hook<AFortPlayerControllerAthena>(uint32(0x1FB), ServerCheat);
}
