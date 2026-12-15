#pragma once
#include "pch.h"
#include <optional>
extern bool bPermanentMarks;
void FreeData(FIndicatedActorData& Data);
void FreeData(FStenciledActorData& Data);
UFortControllerComponent_IndicatedActorManagement* GetIndicatedActorManagement(AActor* Controller);
// AllowOwningPlayer: std::nullopt keeps the old behaviour; a value applies Magnesium's bAllowOwningPlayer rules.
void AddIndicatedActors(UFortControllerComponent_IndicatedActorManagement* Component, TArray<AActor*>& IndicatedActors, FIndicatedActorData& Data, bool bAddAsUnique, bool bReplaceExistingEntry, bool bRefreshExistingEntry, std::optional<bool> AllowOwningPlayer = std::nullopt);
void AddStenciledActors(UFortControllerComponent_IndicatedActorManagement* Component, TArray<AActor*>& StenciledActors, FStenciledActorData& Data, bool bAddAsUnique, bool bReplaceExistingEntry, bool bRefreshExistingEntry);
void AddActorsInRadius(FFrame& Stack, bool bStenciled);
void RemoveIndicatedActor(UFortControllerComponent_IndicatedActorManagement* Component, AActor* Actor, bool bIncludeSquad);
void RemoveStenciledActor(UFortControllerComponent_IndicatedActorManagement* Component, AActor* Actor, bool bIncludeSquad);
void RemoveIndicatedGroup(UFortControllerComponent_IndicatedActorManagement* Component, const FString& GroupIdentifier, bool bIncludeSquad);
void RemoveStenciledGroup(UFortControllerComponent_IndicatedActorManagement* Component, const FString& GroupIdentifier, bool bIncludeSquad);
