#pragma once
#include "pch.h"
#include "SDK/SDK/BlastBerryRuntime_classes.hpp"

void SetReboots(UFortGameStateComponent_BlastBerryManager* Manager, bool bOn);
bool AreRebootsOn(); // before their time in this match counts as on
