#include "pch.h"
#include "Shared.h"
#include "Config.h"

INIT_TICKER(AFortGameStateAthena);

// Tells the winter actor a new value when it has another one. It reacts to the calendar on its own, so this is checked all the time.
static void TellSnowActor(AActor* Actor, const char* ValueName, const char* FunctionName, double Wanted)
{
    auto Value = FindProperty(Actor, ValueName);
    auto Function = Actor->Class->FindFunction(FunctionName);

    if (!Value || !Function)
        return;

    auto& Current = GetProperty<double>(Actor, Value);
    const double Before = Current;

    if (std::abs(Before - Wanted) < 0.005)
        return;

    double Params[8] = { Wanted }; // the only one it takes is Intensity, the rest is spare room

    Actor->ProcessEvent(Function, Params);
    Actor->ForceNetUpdate();
    printf("[Snow] %s was %.2f, wanted %.2f, is now %.2f\n", ValueName, Before, Wanted, Current);
}

// Season 7 snow, from Velora. The game's own winter actor snows on buildings and everything far away; the ground, trees and map
// near each player are painted by their own game when it sees that actor, which needs Remix Console.dll (see FestivalAuras\Snow.cpp).
void AFortGameStateAthena__Tick()
{
    static ULONGLONG NextTick = 0;
    static UWorld* SnowWorld = nullptr;
    static TWeakObjectPtr<AActor> SnowActor{ nullptr };
    static bool bFailed = false;

    auto World = UWorld::GetWorld();
    auto GameState = World ? World->GameState : nullptr;
    const auto Now = GetTickCount64();

    if (Now < NextTick || !GameState || !GameState->PlayerArray.Num())
        return;

    NextTick = Now + 1000;

    if (World != SnowWorld)
    {
        SnowWorld = World;
        SnowActor = nullptr;
        bFailed = false;
    }

    auto Actor = SnowActor.Get();

    if (!Actor && bSnow && !bFailed)
    {
        auto Class = FindObject<UClass>(L"/Game/Athena/Apollo/Environments/Blueprints/CalendarEvents/BP_ApolloSnowSetup.BP_ApolloSnowSetup_C");
        Actor = Class ? SpawnActorUnfinished(Class, FVector()) : nullptr;

        if (Actor)
        {
            Actor->bAlwaysRelevant = true;
            Actor->SetReplicates(true);
            FinishSpawnActor(Actor, FVector(), FRotator());
        }

        SnowActor = Actor;
        bFailed = !Actor;
        printf("[Snow] Winter actor: class %s, %s\n", Class ? "found" : "missing", Actor ? "placed" : "not placed");
    }

    if (Actor)
    {
        TellSnowActor(Actor, "SnowAmount", "SetSnow", bSnow ? SnowAmount : 0.0);
        TellSnowActor(Actor, "SnowFalling", "SetFallingSnow", bSnow && bSnowfall ? 1.0 : 0.0);
    }

    // The snowflakes from Winterfest, they follow whoever has this effect.
    static UClass* Snowflakes = nullptr;
    static bool bLoadFailed = false;
    static int32 Failures = 0; // somebody who is just spawning can miss it once
    const bool bFlakes = bSnow && bSnowfall;

    if (!Snowflakes && bFlakes && !bLoadFailed)
    {
        Snowflakes = FindObject<UClass>(L"/Game/Athena/Effects/Blueprints/Ash/GE_SnowFlakes_PlayerEffect.GE_SnowFlakes_PlayerEffect_C");
        bLoadFailed = !Snowflakes;

        if (Snowflakes)
        {
            World->OwningGameInstance->ReferencedObjects.Add(Snowflakes); // stays loaded for the whole session
            ((UGameplayEffect*)Snowflakes->ClassDefaultObject)->DurationPolicy = EGameplayEffectDurationType::Infinite;
        }

        printf("[Snow] Snowflake effect %s\n", Snowflakes ? "loaded" : "missing");
    }

    if (!Snowflakes || Failures >= 10)
        return;

    for (auto& PlayerState : GameState->PlayerArray)
    {
        auto Pawn = PlayerState && !PlayerState->bIsABot ? PlayerState->PawnPrivate : nullptr;
        auto AbilitySystemComponent = Pawn && Pawn->IsA(AFortPawn::StaticClass()) ? ((AFortPawn*)Pawn)->AbilitySystemComponent : nullptr;

        if (!AbilitySystemComponent)
            continue;

        auto HasSnowflakes = [&] { return AbilitySystemComponent->GetGameplayEffectCount(Snowflakes, nullptr, true) > 0; };

        if (HasSnowflakes() == bFlakes)
            continue;

        if (bFlakes)
        {
            AbilitySystemComponent->BP_ApplyGameplayEffectToSelf(Snowflakes, 1.f, FGameplayEffectContextHandle());

            const bool bOn = HasSnowflakes();
            Failures = bOn ? 0 : Failures + 1;
            printf("[Snow] Snowflakes for %s %s\n", PlayerState->GetName().c_str(), bOn ? "are on" : "did not stay");
        }
        else
            AbilitySystemComponent->RemoveActiveGameplayEffectBySourceEffect(Snowflakes, nullptr, -1);
    }
}
