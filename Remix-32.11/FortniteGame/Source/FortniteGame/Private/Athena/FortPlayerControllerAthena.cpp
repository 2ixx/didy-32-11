#include "pch.h"
#include "Shared.h"
#include "Config.h"
#include "FortniteGame/Source/FortniteGame/Public/Athena/FortPlayerControllerAthena.h"
#include "FortniteGame/Plugins/GameFeatures/VictoryCrownsGameplay/Source/VictoryCrownsRuntime/Public/FortControllerComponent_VictoryCrowns.h"
#include "FortniteGame/Source/FortniteGame/Public/Athena/ControllerComponents/FortControllerComponent_TournamentStatsTracker.h"
#include "FortniteGame/Source/FortniteGame/Public/FortKismetLibrary.h"
#include "FortniteGame/Source/FortniteGame/Public/Items/FortInventory.h"
#include "FortniteGame/Source/FortniteGame/Public/Items/FortPickup.h"
#include "FortniteGame/Source/FortniteGame/Public/Quests/FortQuestManager.h"
#include "FortniteGame/Source/FortniteAI/Public/AI/FortAthenaAIBotController.h"


INIT_POSTLOAD(AFortPlayerControllerAthena);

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
    if (auto ViewTarget = PlayerController->GetViewTarget())
    {
        ViewTarget->GetActorEyesViewPoint(&Location, &Rotation);
        return;
    }

    GetPlayerViewPointOG(PlayerController, Location, Rotation);
}

static void ApplyCosmeticLoadoutToPawn(AFortPlayerControllerAthena* PlayerController, APawn* Pawn)
{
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

    auto Pickaxe = PlayerController->CosmeticLoadoutPC.Pickaxe && PlayerController->CosmeticLoadoutPC.Pickaxe->WeaponDefinition ? (UFortItemDefinition*)PlayerController->CosmeticLoadoutPC.Pickaxe->WeaponDefinition
                                                                                                                                 : DefaultPickaxe;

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

void ReportElimination(AFortGameModeAthena* GameMode, AFortPlayerStateAthena* PlayerState, AFortPlayerStateAthena* KillerPlayerState, AFortPlayerPawnAthena* KillerPawn, UFortWeaponItemDefinition* KillerWeapon, EDeathCause DeathCause)
{
    static auto StartEndGamePhaseTeam = (bool (*)(AFortGameModeAthena*, uint8, AFortPlayerStateAthena*, int32, APawn*, UFortWeaponItemDefinition*, EDeathCause))(ImageBase + 0x918EFF4);

    auto GameState = (AFortGameStateAthena*)GameMode->GameState;
    auto KillerPlayerController = GetPlayerControllerAthena(KillerPlayerState);
    auto Playlist = GameState->CurrentPlaylistInfo.BasePlaylist;
    auto TeamAliveIndex = Playlist ? PlayerState->TeamIndex - Playlist->DefaultFirstTeam : -1;
    auto TeamInfo = ((AFortTeamInfo* (*)(AFortGameStateAthena*, uint8))GameState->VTable[0x136])(GameState, PlayerState->TeamIndex);
    auto bTeamPlaced = TeamInfo && TeamInfo->IsA(AFortTeamInfoAthena::StaticClass()) && *(int32*)(uint64(TeamInfo) + 0x410) > 0;

    if (PlayerState->Place == 0 && !bTeamPlaced && GameMode->TeamAlivePlayers.IsValidIndex(TeamAliveIndex) && GameMode->TeamAlivePlayers[TeamAliveIndex] <= 0)
        StartEndGamePhaseTeam(GameMode, PlayerState->TeamIndex, nullptr, GameState->TeamsLeft + 1, KillerPawn, KillerWeapon, DeathCause);

    TournamentPlayerEliminated(GameMode, PlayerState, KillerPlayerState == PlayerState ? nullptr : KillerPlayerState);
    SendPlacementUpdate(KillerPlayerController);

    if (KillerPlayerState && KillerPlayerState != PlayerState && KillerPlayerState->Place == 1)
    {
        if (KillerPlayerController)
        {
            GrantVictoryCrownAwards(KillerPlayerController);
            KillerPlayerController->PlayWinEffects(KillerPawn, KillerWeapon, DeathCause, false, ERoundVictoryAnimation::Default);
            KillerPlayerController->ClientNotifyWon(KillerPawn, KillerWeapon, DeathCause);
            KillerPlayerController->ClientNotifyTeamWon(KillerPawn, KillerWeapon, DeathCause);
        }

        GameState->WinningTeam = KillerPlayerState->TeamIndex;
        GameState->OnRep_WinningTeam();
        GameState->WinningPlayerState = KillerPlayerState;
        GameState->OnRep_WinningPlayerState();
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

static void ServerSetMultiProductCosmeticLoadout(UObject* Context, FFrame& Stack)
{
    FCosmeticLoadout LoadoutTemp{};
    auto& Loadout = Stack.StepCompiledInRef(&LoadoutTemp);
    TArray<FCosmeticLoadoutActiveArchetype> ArchetypesTemp{};
    auto& Archetypes = Stack.StepCompiledInRef(&ArchetypesTemp);

    Stack.IncrementCode();

    auto PlayerController = (AFortPlayerControllerAthena*)Context;
    auto CosmeticLoadoutComponent = PlayerController->CosmeticLoadoutComponent;

    if (!CosmeticLoadoutComponent)
        return;

    static auto SetCosmeticLoadout = (void (*)(UFortControllerComponent_CosmeticLoadout*, const FCosmeticLoadout*))(ImageBase + 0x9672F80);
    static auto BroadcastActiveArchetypesChanged = (void (*)(void*))(ImageBase + 0x4B6F354);
    static auto GetCosmeticLoadout = (FFortAthenaLoadout* (*)(AFortPlayerControllerAthena*, FFortAthenaLoadout*, bool, bool*))(ImageBase + 0xA22C2B8);
    static auto DestructAthenaLoadout = (void (*)(FFortAthenaLoadout*))(ImageBase + 0x25D5B28);
    static auto CachedLoadoutCharacterInfoName = FName(L"CachedLoadoutCharacterInfo");

    SetCosmeticLoadout(CosmeticLoadoutComponent, &Loadout);

    auto& ActiveArchetypes = CosmeticLoadoutComponent->ActiveArchetypes;

    if (ActiveArchetypes.Num() != Archetypes.Num() || (Archetypes.Num() != 0 && memcmp(ActiveArchetypes.Data, Archetypes.Data, Archetypes.Num() * sizeof(FCosmeticLoadoutActiveArchetype)) != 0))
    {
        ActiveArchetypes.Free();

        for (auto& Archetype : Archetypes)
            ActiveArchetypes.Add(Archetype);

        BroadcastActiveArchetypesChanged((uint8*)CosmeticLoadoutComponent + 0x360);
    }

    alignas(16) uint8 LoadoutData[0x400];
    auto AthenaLoadout = (FFortAthenaLoadout*)LoadoutData;
    bool bFromComponent = false;

    GetCosmeticLoadout(PlayerController, AthenaLoadout, false, &bFromComponent);

    if (bFromComponent)
    {
        auto CosmeticLoadoutInterface = (void**)(uint64(PlayerController) + 0x868);
        ((void (*)(void**, FFortAthenaLoadout*))(*(void***)CosmeticLoadoutInterface)[4])(CosmeticLoadoutInterface, AthenaLoadout);
    }

    DestructAthenaLoadout(AthenaLoadout);

    if (!bFromComponent)
        return;

    auto PlayerState = (AFortPlayerStateAthena*)PlayerController->PlayerState;

    PlayerState->CachedLoadoutCharacterInfo.CachedLoadoutCharacterUngated = PlayerController->CosmeticLoadoutPC.Character;
    UNetPushModelHelpers::MarkPropertyDirty(PlayerState, CachedLoadoutCharacterInfoName);

    auto MyFortPawn = PlayerController->MyFortPawn;
    auto WorldInventory = (AFortInventory*)PlayerController->WorldInventory.ObjectPointer;

    if (MyFortPawn)
        ApplyCosmeticLoadoutToPawn(PlayerController, MyFortPawn);

    auto Pickaxe = PlayerController->CosmeticLoadoutPC.Pickaxe;

    if (!WorldInventory || !Pickaxe || !Pickaxe->WeaponDefinition)
        return;

    std::vector<FGuid> OldPickaxes;
    bool bHasPickaxe = false;
    bool bWasEquipped = false;

    for (auto& Entry : WorldInventory->Inventory.ReplicatedEntries)
    {
        if (!Entry.ItemDefinition || ((UFortItemDefinition*)Entry.ItemDefinition)->ItemType != EFortItemType::WeaponHarvest)
            continue;

        if (Entry.ItemDefinition == Pickaxe->WeaponDefinition)
        {
            bHasPickaxe = true;
            continue;
        }

        if (MyFortPawn && MyFortPawn->CurrentWeapon && MyFortPawn->CurrentWeapon->ItemEntryGuid == Entry.ItemGuid)
            bWasEquipped = true;

        OldPickaxes.push_back(Entry.ItemGuid);
    }

    if (OldPickaxes.empty())
        return;

    for (auto& OldPickaxe : OldPickaxes)
        Remove(WorldInventory, OldPickaxe);

    auto NewPickaxe = bHasPickaxe ? FindItemInstance(WorldInventory, Pickaxe->WeaponDefinition) : GiveItem(WorldInventory, Pickaxe->WeaponDefinition);

    if (bWasEquipped && NewPickaxe && MyFortPawn)
        MyFortPawn->EquipWeaponDefinition((UFortWeaponItemDefinition*)NewPickaxe->ItemEntry.ItemDefinition, NewPickaxe->ItemEntry.ItemGuid, NewPickaxe->ItemEntry.TrackerGuid, false);
}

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

            std::wstring WPath(Path.begin(), Path.end());
            return FindObject<UClass>(WPath.c_str());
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

    if (command == "level")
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
    else if (command == "summon")
    {
        if (args.size() < 2 || !_this->Pawn)
        {
            _this->ClientMessage(FString(L"Usage: cheat summon <vehicle name>"), FName(L"System"), 5.f);
            return;
        }

        auto* Definition = ResolveVehicle(args[1]);
        UClass* VehicleClass = Definition ? ResolveSoftClass(Definition->VehicleActorClass) : nullptr;
        AFortAthenaVehicle* Vehicle = VehicleClass
            ? SpawnActor<AFortAthenaVehicle>(VehicleClass, GetSpawnLocation(), _this->Pawn->K2_GetActorRotation(), _this->Pawn)
            : nullptr;

        if (Vehicle)
        {
            Vehicle->SetShouldDealDamage(true);
            Vehicle->bDisableUpdateIngoredPawnsForDamage = false;
            Vehicle->ForceNetUpdate();
        }

        _this->ClientMessage(FString(Vehicle ? L"Vehicle spawned." : L"Vehicle definition/class was not found."), FName(L"System"), 5.f);
    }
    else if (command == "giveitem")
    {
        if (args.size() != 2 && args.size() != 3)
            return;

        std::wstring WideName(args[1].begin(), args[1].end());
        auto ItemDefinition = FindObject<UFortItemDefinition>(WideName.c_str());

        if (!ItemDefinition)
        {
            std::string Wanted = ToLower(args[1]);

            for (int i = 0; i < UObject::GObjects->Num(); i++)
            {
                auto Object = UObject::GObjects->GetByIndex(i);

                if (!Object || !Object->Class || Object->IsDefaultObject() || !Object->IsA(UFortItemDefinition::StaticClass()))
                    continue;

                if (ToLower(Object->Name.ToString()) == Wanted)
                {
                    ItemDefinition = (UFortItemDefinition*)Object;
                    break;
                }
            }
        }

        if (!ItemDefinition)
            return;

        int32 Count = 1;
        if (args.size() == 3)
        {
            Count = strtol(args[2].c_str(), nullptr, 10);
            if (Count <= 0)
                Count = 1;
        }

        auto Pawn = _this->MyFortPawn;
        if (!Pawn)
            return;

        FVector PawnLoc = Pawn->K2_GetActorLocation();
        FVector Forward = Pawn->GetActorForwardVector();

        const float RandomAngleVariation = ((float)rand() * 0.00109866634f) - 18.f;
        const float FinalAngle = RandomAngleVariation * 0.017453292519943295f;

        FVector FinalLoc(PawnLoc.X + Forward.X * 450.f + cos(FinalAngle) * 100.f,
            PawnLoc.Y + Forward.Y * 450.f + sin(FinalAngle) * 100.f,
            PawnLoc.Z + 50.f);

        auto Pickup = SpawnPickup(FinalLoc, ItemDefinition, Count, 0, EFortPickupSourceTypeFlag::Other, EFortPickupSpawnSource::Unset, Pawn);
        if (Pickup)
            Pawn->ServerHandlePickup(Pickup, Pickup->PickupLocationData.FlyTime, FVector(), true);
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
}

void AFortPlayerControllerAthena__PostLoad()
{
    auto PlayerControllerClass = AFortPlayerControllerAthena::StaticClass();

    auto DefaultPlayerControllerZone = AFortPlayerControllerZone::GetDefaultObj();
    printf("[PlayerController] PostLoad running\n");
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
