#include "pch.h"
#include "Shared.h"
#include "FortniteGame/Source/FortniteGame/Public/Components/FortControllerComponent_IndicatedActorManagement.h"

INIT_POSTLOAD(UFortIndicatedActorManagementLibrary);

static void AddActorsToIndicatedList(UObject* Context, FFrame& Stack)
{
    AController* InstigatingController;
    TArray<AActor*> IndicatedActors;
    FIndicatedActorData IndicatedActorData{};
    bool bAddAsUnique;
    bool bAllowOwningPlayer;
    bool bReplaceExistingEntry;
    bool bRefreshExistingEntry;

    Stack.StepCompiledIn(&InstigatingController);
    Stack.StepCompiledIn(&IndicatedActors);
    Stack.StepCompiledIn(&IndicatedActorData);
    Stack.StepCompiledIn(&bAddAsUnique);
    Stack.StepCompiledIn(&bAllowOwningPlayer);
    Stack.StepCompiledIn(&bReplaceExistingEntry);
    Stack.StepCompiledIn(&bRefreshExistingEntry);
    Stack.IncrementCode();

    if (auto Component = InstigatingController ? GetIndicatedActorManagement(InstigatingController) : nullptr)
        AddIndicatedActors(Component, IndicatedActors, IndicatedActorData, bAddAsUnique, bReplaceExistingEntry, bRefreshExistingEntry, bAllowOwningPlayer);

    FreeData(IndicatedActorData);
    IndicatedActors.Free();
}

static void AddActorsToStenciledList(UObject* Context, FFrame& Stack)
{
    AController* InstigatingController;
    TArray<AActor*> StenciledActors;
    FStenciledActorData StenciledActorData{};
    bool bAddAsUnique;
    bool bReplaceExistingEntry;
    bool bRefreshExistingEntry;

    Stack.StepCompiledIn(&InstigatingController);
    Stack.StepCompiledIn(&StenciledActors);
    Stack.StepCompiledIn(&StenciledActorData);
    Stack.StepCompiledIn(&bAddAsUnique);
    Stack.StepCompiledIn(&bReplaceExistingEntry);
    Stack.StepCompiledIn(&bRefreshExistingEntry);
    Stack.IncrementCode();

    if (auto Component = InstigatingController ? GetIndicatedActorManagement(InstigatingController) : nullptr)
        AddStenciledActors(Component, StenciledActors, StenciledActorData, bAddAsUnique, bReplaceExistingEntry, bRefreshExistingEntry);

    FreeData(StenciledActorData);
    StenciledActors.Free();
}

static void AddActorsInRadiusToIndicatedList(UObject* Context, FFrame& Stack)
{
    AddActorsInRadius(Stack, false);
}

static void AddActorsInRadiusToStenciledList(UObject* Context, FFrame& Stack)
{
    AddActorsInRadius(Stack, true);
}

// ---- Ported from Magnesium: remove hooks (library) ----

static void RemoveActorFromIndicatedList(UObject* Context, FFrame& Stack)
{
    AController* InstigatingController;
    AActor* IndicatedActor;
    bool bIncludeSquad;

    Stack.StepCompiledIn(&InstigatingController);
    Stack.StepCompiledIn(&IndicatedActor);
    Stack.StepCompiledIn(&bIncludeSquad);
    Stack.IncrementCode();

    if (auto Component = InstigatingController ? GetIndicatedActorManagement(InstigatingController) : nullptr)
        RemoveIndicatedActor(Component, IndicatedActor, bIncludeSquad);
}

static void RemoveActorFromStenciledList(UObject* Context, FFrame& Stack)
{
    AController* InstigatingController;
    AActor* StenciledActor;
    bool bIncludeSquad;

    Stack.StepCompiledIn(&InstigatingController);
    Stack.StepCompiledIn(&StenciledActor);
    Stack.StepCompiledIn(&bIncludeSquad);
    Stack.IncrementCode();

    if (auto Component = InstigatingController ? GetIndicatedActorManagement(InstigatingController) : nullptr)
        RemoveStenciledActor(Component, StenciledActor, bIncludeSquad);
}

static void RemoveGroupFromIndicatedList(UObject* Context, FFrame& Stack)
{
    AController* InstigatingController;
    FString GroupIdentifier;
    bool bIncludeSquad;

    Stack.StepCompiledIn(&InstigatingController);
    Stack.StepCompiledIn(&GroupIdentifier);
    Stack.StepCompiledIn(&bIncludeSquad);
    Stack.IncrementCode();

    if (auto Component = InstigatingController ? GetIndicatedActorManagement(InstigatingController) : nullptr)
        RemoveIndicatedGroup(Component, GroupIdentifier, bIncludeSquad);

    GroupIdentifier.Free();
}

static void RemoveGroupFromStenciledList(UObject* Context, FFrame& Stack)
{
    AController* InstigatingController;
    FString GroupIdentifier;
    bool bIncludeSquad;

    Stack.StepCompiledIn(&InstigatingController);
    Stack.StepCompiledIn(&GroupIdentifier);
    Stack.StepCompiledIn(&bIncludeSquad);
    Stack.IncrementCode();

    if (auto Component = InstigatingController ? GetIndicatedActorManagement(InstigatingController) : nullptr)
        RemoveStenciledGroup(Component, GroupIdentifier, bIncludeSquad);

    GroupIdentifier.Free();
}

// ---- Ported from Magnesium: hooks on FortControllerComponent_IndicatedActorManagement ----
// Newer builds (incl. 32.11) call the controller component directly instead of the library,
// so without these the native function runs and nothing gets marked server-side.

static void ComponentAddActorsToIndicatedList(UObject* Context, FFrame& Stack)
{
    TArray<AActor*> IndicatedActorsTemp{};
    auto& IndicatedActors = Stack.StepCompiledInRef(&IndicatedActorsTemp);
    FIndicatedActorData Data{};
    bool bAddAsUnique;
    bool bAllowOwningPlayer;
    bool bReplaceExistingEntry;
    bool bRefreshExistingEntry;

    Stack.StepCompiledIn(&Data);
    Stack.StepCompiledIn(&bAddAsUnique);
    Stack.StepCompiledIn(&bAllowOwningPlayer);
    Stack.StepCompiledIn(&bReplaceExistingEntry);
    Stack.StepCompiledIn(&bRefreshExistingEntry);
    Stack.IncrementCode();

    if (Context && Context->IsA(UFortControllerComponent_IndicatedActorManagement::StaticClass()))
        AddIndicatedActors((UFortControllerComponent_IndicatedActorManagement*)Context, IndicatedActors, Data, bAddAsUnique, bReplaceExistingEntry, bRefreshExistingEntry, bAllowOwningPlayer);

    FreeData(Data);
}

static void ComponentAddActorsToStenciledList(UObject* Context, FFrame& Stack)
{
    TArray<AActor*> StenciledActorsTemp{};
    auto& StenciledActors = Stack.StepCompiledInRef(&StenciledActorsTemp);
    FStenciledActorData Data{};
    bool bAddAsUnique;
    bool bReplaceExistingEntry;
    bool bRefreshExistingEntry;

    Stack.StepCompiledIn(&Data);
    Stack.StepCompiledIn(&bAddAsUnique);
    Stack.StepCompiledIn(&bReplaceExistingEntry);
    Stack.StepCompiledIn(&bRefreshExistingEntry);
    Stack.IncrementCode();

    if (Context && Context->IsA(UFortControllerComponent_IndicatedActorManagement::StaticClass()))
        AddStenciledActors((UFortControllerComponent_IndicatedActorManagement*)Context, StenciledActors, Data, bAddAsUnique, bReplaceExistingEntry, bRefreshExistingEntry);

    FreeData(Data);
}

static void ComponentRemoveActorFromIndicatedList(UObject* Context, FFrame& Stack)
{
    AActor* IndicatedActor;
    bool bIncludeSquad;

    Stack.StepCompiledIn(&IndicatedActor);
    Stack.StepCompiledIn(&bIncludeSquad);
    Stack.IncrementCode();

    if (Context && Context->IsA(UFortControllerComponent_IndicatedActorManagement::StaticClass()))
        RemoveIndicatedActor((UFortControllerComponent_IndicatedActorManagement*)Context, IndicatedActor, bIncludeSquad);
}

static void ComponentRemoveActorFromStenciledList(UObject* Context, FFrame& Stack)
{
    AActor* StenciledActor;
    bool bIncludeSquad;

    Stack.StepCompiledIn(&StenciledActor);
    Stack.StepCompiledIn(&bIncludeSquad);
    Stack.IncrementCode();

    if (Context && Context->IsA(UFortControllerComponent_IndicatedActorManagement::StaticClass()))
        RemoveStenciledActor((UFortControllerComponent_IndicatedActorManagement*)Context, StenciledActor, bIncludeSquad);
}

static void ComponentRemoveGroupFromIndicatedList(UObject* Context, FFrame& Stack)
{
    FString GroupIdentifier;
    bool bIncludeSquad;

    Stack.StepCompiledIn(&GroupIdentifier);
    Stack.StepCompiledIn(&bIncludeSquad);
    Stack.IncrementCode();

    if (Context && Context->IsA(UFortControllerComponent_IndicatedActorManagement::StaticClass()))
        RemoveIndicatedGroup((UFortControllerComponent_IndicatedActorManagement*)Context, GroupIdentifier, bIncludeSquad);

    GroupIdentifier.Free();
}

static void ComponentRemoveGroupFromStenciledList(UObject* Context, FFrame& Stack)
{
    FString GroupIdentifier;
    bool bIncludeSquad;

    Stack.StepCompiledIn(&GroupIdentifier);
    Stack.StepCompiledIn(&bIncludeSquad);
    Stack.IncrementCode();

    if (Context && Context->IsA(UFortControllerComponent_IndicatedActorManagement::StaticClass()))
        RemoveStenciledGroup((UFortControllerComponent_IndicatedActorManagement*)Context, GroupIdentifier, bIncludeSquad);

    GroupIdentifier.Free();
}

void UFortIndicatedActorManagementLibrary__PostLoad()
{
    auto LibraryClass = UFortIndicatedActorManagementLibrary::StaticClass();

    ExecHook(LibraryClass->FindFunction("AddActorsToIndicatedList"), AddActorsToIndicatedList);
    ExecHook(LibraryClass->FindFunction("AddActorsToStenciledList"), AddActorsToStenciledList);
    ExecHook(LibraryClass->FindFunction("AddActorsInRadiusToIndicatedList"), AddActorsInRadiusToIndicatedList);
    ExecHook(LibraryClass->FindFunction("AddActorsInRadiusToStenciledList"), AddActorsInRadiusToStenciledList);
    ExecHook(LibraryClass->FindFunction("RemoveActorFromIndicatedList"), RemoveActorFromIndicatedList);
    ExecHook(LibraryClass->FindFunction("RemoveActorFromStenciledList"), RemoveActorFromStenciledList);
    ExecHook(LibraryClass->FindFunction("RemoveGroupFromIndicatedList"), RemoveGroupFromIndicatedList);
    ExecHook(LibraryClass->FindFunction("RemoveGroupFromStenciledList"), RemoveGroupFromStenciledList);

    auto ComponentClass = UFortControllerComponent_IndicatedActorManagement::StaticClass();

    ExecHook(ComponentClass->FindFunction("AddActorsToIndicatedList"), ComponentAddActorsToIndicatedList);
    ExecHook(ComponentClass->FindFunction("AddActorsToStenciledList"), ComponentAddActorsToStenciledList);
    ExecHook(ComponentClass->FindFunction("RemoveActorFromIndicatedList"), ComponentRemoveActorFromIndicatedList);
    ExecHook(ComponentClass->FindFunction("RemoveActorFromStenciledList"), ComponentRemoveActorFromStenciledList);
    ExecHook(ComponentClass->FindFunction("RemoveGroupFromIndicatedList"), ComponentRemoveGroupFromIndicatedList);
    ExecHook(ComponentClass->FindFunction("RemoveGroupFromStenciledList"), ComponentRemoveGroupFromStenciledList);
}
