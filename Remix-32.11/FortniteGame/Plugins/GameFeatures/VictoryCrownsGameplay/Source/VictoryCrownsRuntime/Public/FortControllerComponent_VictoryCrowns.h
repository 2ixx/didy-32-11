#pragma once
#include "pch.h"

void GrantVictoryCrownAwards(AFortPlayerControllerAthena* PlayerController);

// Magnesium's crown win: gives every human on the winning team a crown, or a Crowned Victory Royale if they won
// while holding one. Returns true if anyone got a Crowned Victory Royale (win screen should wait a moment).
bool AwardVictoryCrownWin(AFortPlayerControllerAthena* Winner);
void TickVictoryCrowns();    // catches wins that didn't come from a kill, gives crowns after the bus
void TickDeferredWinRpcs();  // re-sends held-back win screen RPCs (every frame)
void SnapshotCrownHolders(); // call before an elimination is processed (who held a crown before winning)
void PrepareCrownWinBeforeFinalElimination(AFortGameModeAthena* GameMode, AFortPlayerStateAthena* Victim);
void DropBotCrown(AFortAthenaAIBotController* Controller, AFortPawn* Pawn); // a bot's crown drops where it died
