#include "pch.h"
#include "Shared.h"

INIT_MODULE(AFortPhysicsPawn);

// ---- Vehicle bumps (ported from Magnesium's FortVehicleBump) ----
// Driving into someone on foot launches them along the vehicle's travel direction and, if they're an enemy of the
// driver, deals speed-scaled bump damage. Vertical momentum counts too: a vehicle coming down on someone (or flying
// up into them) launches them upward; one landing on them (a boat, a baller...) sends them up a random height.
// Driven vehicles are checked on every ServerMove; vehicles moving without
// driver input (rolling, AI) are sampled from TickVehicleBumps().

// Adjustable in-game with 'cheat bumps'.
bool bVehicleBumps = true;
bool bVehicleBumpDamage = false; // on with 'cheat bumps damage'
double VehicleBumpMinSpeedKmh = 10.0;
double VehicleBumpForce = 2.0; // 1 = the vehicle's own launch strength (Magnesium defaults to 5)
double VehicleBumpBoatUp = 2.0; // boats launch people this many times higher ('cheat bumps boat <n>')
double VehicleBumpFallMinMeters = 195.0; // a vehicle landing on someone sends them up a random height
double VehicleBumpFallMaxMeters = 345.0; // between these ('cheat bumps fall <min> <max>')

namespace VehicleBump
{
    const bool& bLaunch = bVehicleBumps;
    const bool& bDamage = bVehicleBumpDamage;
    const double& MinSpeedKmh = VehicleBumpMinSpeedKmh;
    const double& ForceMultiplier = VehicleBumpForce;
    const double& BoatUpMultiplier = VehicleBumpBoatUp;
    const double& FallMinMeters = VehicleBumpFallMinMeters;
    const double& FallMaxMeters = VehicleBumpFallMaxMeters;

    constexpr double KmhToCmPerSecond = 27.7777778;
    constexpr double DegreesToRadians = 0.017453292519943295;

    constexpr double HullFront = 320.0;
    constexpr double HullRear = 130.0;
    constexpr double HullSide = 165.0;
    constexpr double HullVertical = 170.0;
    constexpr double MinDirectionTestDistance = 60.0;

    // vertical bumps: a vehicle moving up or down into someone (landing on them, jumping into them).
    // Both directions launch the player UP. 700 cm/s (~25 km/h) so driving up a hill doesn't count.
    constexpr double MinVerticalSpeed = 700.0;
    constexpr double VerticalMomentumScale = 0.9;   // launch-up speed per unit of the vehicle's vertical speed
    constexpr double VerticalSidePush = 0.15;       // small push out from under the vehicle
    constexpr double VerticalReach = 120.0;         // extra hull height in the direction it's moving
    constexpr double FootprintHalfLength = 260.0;   // hull when it's mostly moving up/down (not along the ground)

    // landing on someone: coming down with the vehicle above them (or falling more than driving), so driving down a
    // hill into someone still counts as a normal bump
    constexpr double LandedOnMinHeight = 60.0;      // vehicle's center at least this far above theirs
    constexpr double LandedOnSidePush = 150.0;      // cm/s out from under the vehicle while they fly up

    // A vehicle coming down right on top of someone stops on their head (it collides with them), often before a check
    // sees it close while still falling fast. So look further ahead the faster it falls, remember a fast fall for a
    // moment after it stops, and move them out from under it before launching (straight up would hit the vehicle).
    constexpr double FallLookAheadSeconds = 0.12;
    constexpr double MaxFallLookAhead = 450.0;
    constexpr ULONGLONG FallMemoryMs = 300;
    constexpr double UnderVehicleMargin = 60.0;     // how far past the vehicle's edge to put them
    constexpr double MaxMoveOutDistance = 800.0;

    constexpr ULONGLONG CooldownMs = 750;
    constexpr ULONGLONG PawnCacheLifetimeMs = 500;
    constexpr ULONGLONG VehicleScanLifetimeMs = 2000;
    constexpr ULONGLONG DriverMoveGraceMs = 400;
    constexpr ULONGLONG MinSampleIntervalMs = 60;
    constexpr ULONGLONG MaxSampleIntervalMs = 500;
    constexpr double MaxMeasuredSpeed = 12000.0;

    struct FProfile
    {
        const char* ClassNameFragment;
        double ForwardScale;
        double VerticalScale;
        double MaxSpeed;
    };

    // used when the vehicle's own config has no launch tuning; last entry is the default
    constexpr FProfile Profiles[] =
    {
        { "octopus", 2.56, 3.83, 9200.0 },
        { "baller", 2.56, 3.83, 9200.0 },
        { "saucer", 0.45, 4.20, 9000.0 },
        { "ufo", 0.45, 4.20, 9000.0 },
        { nullptr, 0.25, 0.65, 3200.0 },
    };

    struct FTuning
    {
        double ForwardScale = 0.0;
        double VerticalScale = 0.0;
        double MaxSpeed = 0.0;
        double MinDirection = -0.35;
        double UpMultiplier = 1.0;      // extra upward launch for this vehicle (boats)
        double AngleAdjustmentDegrees = 0.0;

        double MinSpeedToDamage = 700.0;
        double MaxSpeedToDamage = 2800.0;
        double MinSpeedDamage = 15.0;
        double MaxSpeedDamage = 90.0;
    };

    // object pointer + its object-table slot, so a destroyed object is never touched
    template <typename T>
    struct FSafePtr
    {
        T* Object = nullptr;
        int32 Index = -1;

        FSafePtr() = default;
        FSafePtr(T* InObject) : Object(InObject), Index(InObject ? InObject->GetIndex() : -1) {}

        T* Get() const
        {
            return Object && UObject::GObjects->GetByIndex(Index) == (UObject*)Object ? Object : nullptr;
        }
    };

    struct FVehicleState
    {
        FSafePtr<AFortAthenaVehicle> Vehicle;
        FVector LastLocation{};
        ULONGLONG LastSampleTimeMs = 0;
        ULONGLONG LastDriverMoveTimeMs = 0;
        bool bHasSample = false;
        ULONGLONG LastFastFallMs = 0; // when it was last falling fast, and how fast
        double LastFallSpeed = 0.0;
    };

    std::vector<FSafePtr<AFortPlayerPawnAthena>> PawnCache;
    std::vector<std::pair<FSafePtr<AFortPlayerPawnAthena>, ULONGLONG>> Cooldowns;
    std::vector<FVehicleState> VehicleStates;
    ULONGLONG PawnCacheExpiryMs = 0;
    ULONGLONG VehicleScanExpiryMs = 0;
    UWorld* LastWorld = nullptr;
    bool bScanInProgress = false;

    const FProfile& ResolveProfile(AActor* Vehicle)
    {
        std::string ClassName = Vehicle->Class ? Vehicle->Class->GetName() : std::string();
        std::transform(ClassName.begin(), ClassName.end(), ClassName.begin(), [](unsigned char c) { return (char)std::tolower(c); });

        for (const auto& Profile : Profiles)
            if (!Profile.ClassNameFragment || ClassName.find(Profile.ClassNameFragment) != std::string::npos)
                return Profile;

        return Profiles[std::size(Profiles) - 1];
    }

    FTuning ResolveTuning(AFortAthenaVehicle* Vehicle)
    {
        const auto& Profile = ResolveProfile(Vehicle);

        FTuning Tuning{};
        Tuning.ForwardScale = Profile.ForwardScale;
        Tuning.VerticalScale = Profile.VerticalScale;
        Tuning.MaxSpeed = Profile.MaxSpeed;

        std::string ClassName = Vehicle->Class ? Vehicle->Class->GetName() : std::string();
        std::transform(ClassName.begin(), ClassName.end(), ClassName.begin(), [](unsigned char c) { return (char)std::tolower(c); });

        if (ClassName.find("boat") != std::string::npos || ClassName.find("meatball") != std::string::npos)
            Tuning.UpMultiplier = (std::max)(BoatUpMultiplier, 0.0);

        if (auto Configs = Vehicle->FortPhysicsVehicleConfigs)
        {
            if (std::isfinite(Configs->PawnLaunchForwardVelocityScale) && Configs->PawnLaunchForwardVelocityScale > 0.f)
                Tuning.ForwardScale = Configs->PawnLaunchForwardVelocityScale;

            if (std::isfinite(Configs->PawnLaunchVerticalVelocityScale) && Configs->PawnLaunchVerticalVelocityScale > 0.f)
                Tuning.VerticalScale = Configs->PawnLaunchVerticalVelocityScale;

            if (std::isfinite(Configs->PawnLaunchMaxSpeed) && Configs->PawnLaunchMaxSpeed > 0.f)
                Tuning.MaxSpeed = Configs->PawnLaunchMaxSpeed;

            if (std::isfinite(Configs->PawnLaunchMinDirection) && Configs->PawnLaunchMinDirection >= -1.f && Configs->PawnLaunchMinDirection <= 1.f && Configs->PawnLaunchMinDirection != 0.f)
                Tuning.MinDirection = Configs->PawnLaunchMinDirection;

            if (std::isfinite(Configs->PawnLaunchAngleAdjustment))
                Tuning.AngleAdjustmentDegrees = std::clamp((double)Configs->PawnLaunchAngleAdjustment, -89.0, 89.0);
        }

        double MinSpeed = Vehicle->VehicleMinHorSpeedToDamage, MaxSpeed = Vehicle->VehicleMaxHorSpeedToDamage;
        double MinDamage = Vehicle->VehicleMinHorSpeedDamage, MaxDamage = Vehicle->VehicleMaxHorSpeedDamage;

        if (std::isfinite(MinSpeed) && std::isfinite(MaxSpeed) && std::isfinite(MinDamage) && std::isfinite(MaxDamage) &&
            MinSpeed >= 0.0 && MaxSpeed > MinSpeed && MinDamage >= 0.0 && MaxDamage >= MinDamage && MaxDamage > 0.0)
        {
            Tuning.MinSpeedToDamage = MinSpeed;
            Tuning.MaxSpeedToDamage = MaxSpeed;
            Tuning.MinSpeedDamage = MinDamage;
            Tuning.MaxSpeedDamage = MaxDamage;
        }

        return Tuning;
    }

    double ResolveDamage(double Speed, const FTuning& Tuning)
    {
        if (Speed <= Tuning.MinSpeedToDamage)
            return Tuning.MinSpeedDamage;

        if (Speed >= Tuning.MaxSpeedToDamage)
            return Tuning.MaxSpeedDamage;

        double Alpha = (Speed - Tuning.MinSpeedToDamage) / (Tuning.MaxSpeedToDamage - Tuning.MinSpeedToDamage);
        return Tuning.MinSpeedDamage + (Tuning.MaxSpeedDamage - Tuning.MinSpeedDamage) * Alpha;
    }

    // FlatSpeed = speed along the ground, VerticalSpeed = |up/down speed|; vertical momentum always launches up
    FVector BuildLaunchVelocity(const FVector& Direction, double FlatSpeed, double VerticalSpeed, const FTuning& Tuning)
    {
        double Horizontal = FlatSpeed * Tuning.ForwardScale + VerticalSpeed * VerticalSidePush;
        double Vertical = FlatSpeed * Tuning.VerticalScale + VerticalSpeed * VerticalMomentumScale;

        if (Tuning.AngleAdjustmentDegrees != 0.0)
        {
            double Magnitude = std::sqrt(Horizontal * Horizontal + Vertical * Vertical);
            double Angle = std::atan2(Vertical, Horizontal) + Tuning.AngleAdjustmentDegrees * DegreesToRadians;

            Horizontal = Magnitude * std::cos(Angle);
            Vertical = Magnitude * std::sin(Angle);
        }

        double Magnitude = std::sqrt(Horizontal * Horizontal + Vertical * Vertical);

        if (Tuning.MaxSpeed > 0.0 && Magnitude > Tuning.MaxSpeed)
        {
            double Scale = Tuning.MaxSpeed / Magnitude;
            Horizontal *= Scale;
            Vertical *= Scale;
        }

        // boats: boost the upward part after the speed cap, so the cap doesn't eat it
        if (Vertical > 0.0)
            Vertical *= Tuning.UpMultiplier;

        return FVector(Direction.X * Horizontal * ForceMultiplier, Direction.Y * Horizontal * ForceMultiplier, Vertical * ForceMultiplier);
    }

    // a vehicle landed on them: straight up to a random height between FallMinMeters and FallMaxMeters
    FVector BuildLandedOnLaunchVelocity(AFortPlayerPawnAthena* Pawn, const FVector& OutDirection)
    {
        static std::mt19937 Random{ std::random_device{}() };

        double Low = (std::max)(0.0, (std::min)(FallMinMeters, FallMaxMeters));
        double High = (std::max)(Low, (std::max)(FallMinMeters, FallMaxMeters));
        double Meters = Low < High ? std::uniform_real_distribution<double>(Low, High)(Random) : Low;

        // the speed that reaches that height under this pawn's gravity (v = sqrt(2gh))
        double Gravity = 980.0;

        if (auto Movement = Pawn->CharacterMovement)
        {
            double PawnGravity = -(double)Movement->GetGravityZ();

            if (std::isfinite(PawnGravity) && PawnGravity > 100.0)
                Gravity = PawnGravity;
        }

        double Up = std::sqrt(2.0 * Gravity * Meters * 100.0);
        return FVector(OutDirection.X * LandedOnSidePush, OutDirection.Y * LandedOnSidePush, Up);
    }

    // someone the vehicle is landing on: put them just past its nearest side, so the launch up isn't blocked by it
    // (returns the direction they were moved, or false if they weren't under it)
    bool MoveOutFromUnder(AFortPlayerPawnAthena* Pawn, AFortAthenaVehicle* Vehicle, FVector& OutDirection)
    {
        FVector Origin{}, Extent{};
        Vehicle->GetActorBounds(true, &Origin, &Extent, false);

        if (!std::isfinite(Extent.X) || !std::isfinite(Extent.Y) || Extent.X < 1.0 || Extent.Y < 1.0)
            return false;

        double Radius = Pawn->CapsuleComponent ? Pawn->CapsuleComponent->GetScaledCapsuleRadius() : 42.0;
        FVector PawnLoc = Pawn->K2_GetActorLocation();

        double Rx = PawnLoc.X - Origin.X, Ry = PawnLoc.Y - Origin.Y;
        double Ex = Extent.X + Radius, Ey = Extent.Y + Radius;

        // already clear of it
        if (std::fabs(Rx) >= Ex || std::fabs(Ry) >= Ey)
            return false;

        double ToSideX = Ex - std::fabs(Rx), ToSideY = Ey - std::fabs(Ry);
        double Dx = 0.0, Dy = 0.0;

        if (ToSideX < ToSideY)
            Dx = Rx >= 0.0 ? 1.0 : -1.0;
        else
            Dy = Ry >= 0.0 ? 1.0 : -1.0;

        double Distance = (std::min)(ToSideX, ToSideY) + UnderVehicleMargin;

        if (Distance > MaxMoveOutDistance)
            return false;

        FVector Target(PawnLoc.X + Dx * Distance, PawnLoc.Y + Dy * Distance, PawnLoc.Z + 10.0);

        // TeleportTo nudges them to a free spot if that one's blocked, and fails if there isn't one
        if (!Pawn->K2_TeleportTo(Target, Pawn->K2_GetActorRotation()))
            return false;

        OutDirection = FVector(Dx, Dy, 0.0);
        return true;
    }

    bool IsOnCooldown(AFortPlayerPawnAthena* Pawn, ULONGLONG Now)
    {
        for (auto It = Cooldowns.begin(); It != Cooldowns.end();)
        {
            auto Tracked = It->first.Get();

            if (!Tracked || Now >= It->second)
            {
                if (Tracked == Pawn)
                {
                    It->second = Now + CooldownMs;
                    return false;
                }

                It = Cooldowns.erase(It);
                continue;
            }

            if (Tracked == Pawn)
                return true;

            ++It;
        }

        Cooldowns.push_back({ Pawn, Now + CooldownMs });
        return false;
    }

    const std::vector<FSafePtr<AFortPlayerPawnAthena>>& GetPawns(ULONGLONG Now)
    {
        if (Now < PawnCacheExpiryMs)
            return PawnCache;

        PawnCacheExpiryMs = Now + PawnCacheLifetimeMs;
        PawnCache.clear();

        TArray<AFortPlayerPawnAthena*> Pawns;
        GetAll<AFortPlayerPawnAthena>(Pawns);

        for (auto Pawn : Pawns)
            if (Pawn)
                PawnCache.push_back(Pawn);

        Pawns.Free();
        return PawnCache;
    }

    bool CanBump(AFortPlayerPawnAthena* Pawn, AFortAthenaVehicle* Vehicle)
    {
        if (Pawn->GetVehicleActor() || Vehicle->FindSeatIndex(Pawn) >= 0)
            return false;

        return !Pawn->IsDBNO() && !Pawn->bIsSkydiving && Pawn->GetHealth() > 0.f;
    }

    bool TryGetTeam(AFortPlayerPawn* Pawn, uint8& OutTeam)
    {
        auto PlayerState = Pawn ? Pawn->PlayerState : nullptr;

        if (!PlayerState || !PlayerState->IsA(AFortPlayerStateAthena::StaticClass()))
            return false;

        OutTeam = ((AFortPlayerStateAthena*)PlayerState)->TeamIndex;
        return true;
    }

    bool ShouldDamage(AFortPlayerPawnAthena* Victim, AFortPlayerPawn* Driver)
    {
        // nobody driving: rolling/abandoned vehicles still hurt
        if (!Driver)
            return true;

        if (Driver == Victim)
            return false;

        uint8 DriverTeam = 0, VictimTeam = 0;

        if (TryGetTeam(Driver, DriverTeam) && TryGetTeam(Victim, VictimTeam))
            return DriverTeam != VictimTeam;

        return true;
    }

    void ApplyDamage(AFortPlayerPawnAthena* Pawn, AFortAthenaVehicle* Vehicle, AFortPlayerPawn* Driver, double Damage)
    {
        if (!std::isfinite(Damage) || Damage <= 0.0 || !Pawn->bCanBeDamaged) // bCanBeDamaged off = 'cheat god'
            return;

        float Health = Pawn->GetHealth();
        float Shield = Pawn->GetShield();

        if (!std::isfinite(Health) || Health <= 0.f || !std::isfinite(Shield) || Shield < 0.f)
            return;

        auto Remaining = (float)Damage;

        if (Shield > 0.f)
        {
            float ShieldDamage = (std::min)(Shield, Remaining);
            Pawn->SetShield(Shield - ShieldDamage);
            Remaining -= ShieldDamage;
        }

        if (Remaining <= 0.f)
            return;

        if (Health > Remaining)
        {
            Pawn->SetHealth(Health - Remaining);
            return;
        }

        auto DriverController = Driver ? Driver->Controller : nullptr;
        Pawn->ForceKill(FGameplayTag{}, DriverController, Vehicle);
    }

    FVehicleState* FindVehicleState(AFortAthenaVehicle* Vehicle)
    {
        for (auto& State : VehicleStates)
            if (State.Vehicle.Get() == Vehicle)
                return &State;

        return nullptr;
    }

    void Evaluate(AFortAthenaVehicle* Vehicle, const FVector& Location, const FVector& Velocity, ULONGLONG Now)
    {
        if (bScanInProgress)
            return;

        double Speed = std::sqrt(Velocity.X * Velocity.X + Velocity.Y * Velocity.Y + Velocity.Z * Velocity.Z);
        double Flat = std::sqrt(Velocity.X * Velocity.X + Velocity.Y * Velocity.Y);
        double VerticalSpeed = std::fabs(Velocity.Z);

        if (!std::isfinite(Speed))
            return;

        const double VerticalThreshold = (std::max)(MinVerticalSpeed, MinSpeedKmh * KmhToCmPerSecond);

        // it just stopped falling (maybe on someone's head): still counts as coming down, for a moment
        bool bJustLanded = false;

        if (auto State = FindVehicleState(Vehicle))
        {
            if (Velocity.Z <= -VerticalThreshold)
            {
                State->LastFastFallMs = Now;
                State->LastFallSpeed = -Velocity.Z;
            }
            else if (State->LastFastFallMs && Now - State->LastFastFallMs <= FallMemoryMs)
            {
                VerticalSpeed = State->LastFallSpeed;
                bJustLanded = true;
            }
        }

        const bool bGroundHit = Flat >= MinSpeedKmh * KmhToCmPerSecond;
        const bool bVerticalHit = VerticalSpeed >= VerticalThreshold;

        if (!bGroundHit && !bVerticalHit)
            return;

        const bool bMovingDown = Velocity.Z < 0.0 || bJustLanded;
        const bool bMostlyVertical = VerticalSpeed > Flat;

        // hull orientation: where it's driving, or where it's facing when it's mostly going up/down
        FVector Direction;

        if (Flat >= 50.0)
            Direction = FVector(Velocity.X / Flat, Velocity.Y / Flat, 0.0);
        else
        {
            FVector Forward = Vehicle->GetActorForwardVector();
            double Len = std::sqrt(Forward.X * Forward.X + Forward.Y * Forward.Y);
            Direction = Len > 0.01 ? FVector(Forward.X / Len, Forward.Y / Len, 0.0) : FVector(1.0, 0.0, 0.0);
        }

        double Front = bGroundHit && !bMostlyVertical ? HullFront : FootprintHalfLength;
        double Rear = bGroundHit && !bMostlyVertical ? HullRear : FootprintHalfLength;
        double Below = HullVertical + (bVerticalHit && bMovingDown ? VerticalReach + (std::min)(VerticalSpeed * FallLookAheadSeconds, MaxFallLookAhead) : 0.0);
        double Above = HullVertical + (bVerticalHit && !bMovingDown ? VerticalReach : 0.0);

        const auto& Pawns = GetPawns(Now);

        if (Pawns.empty())
            return;

        bool bTuned = false, bDriverLookedUp = false;
        FTuning Tuning{};
        AFortPlayerPawn* Driver = nullptr;

        bScanInProgress = true;

        for (const auto& SafePawn : Pawns)
        {
            auto Pawn = SafePawn.Get();

            if (!Pawn)
                continue;

            FVector PawnLoc = Pawn->K2_GetActorLocation();
            double Dx = PawnLoc.X - Location.X, Dy = PawnLoc.Y - Location.Y, Dz = PawnLoc.Z - Location.Z;

            if (Dz < -Below || Dz > Above)
                continue;

            double Along = Dx * Direction.X + Dy * Direction.Y;

            if (Along > Front || Along < -Rear)
                continue;

            double Side = Dx * Direction.Y - Dy * Direction.X;

            if (std::fabs(Side) > HullSide)
                continue;

            // which kind of hit is this? up/down only counts if they're on the side it's moving towards
            bool bVerticalContact = bVerticalHit && (bMovingDown ? Dz < 40.0 : Dz > -40.0);
            bool bGroundContact = bGroundHit && std::fabs(Dz) <= HullVertical;

            if (!bVerticalContact && !bGroundContact)
                continue;

            if (!bTuned)
            {
                bTuned = true;
                Tuning = ResolveTuning(Vehicle);
            }

            double HorizontalDistance = std::sqrt(Dx * Dx + Dy * Dy);

            // driving past someone behind/beside you doesn't count (landing on them does)
            if (!bVerticalContact && HorizontalDistance > MinDirectionTestDistance && Along / HorizontalDistance < Tuning.MinDirection)
                continue;

            if (!CanBump(Pawn, Vehicle) || IsOnCooldown(Pawn, Now))
                continue;

            // ground hits push along the travel direction; pure up/down hits push out from under the vehicle
            FVector LaunchDirection = Direction;

            if (bVerticalContact && (!bGroundContact || Flat < 50.0) && HorizontalDistance > 1.0)
                LaunchDirection = FVector(Dx / HorizontalDistance, Dy / HorizontalDistance, 0.0);

            bool bLandedOn = bVerticalContact && bMovingDown && (bMostlyVertical || Dz < -LandedOnMinHeight);

            if (bLandedOn)
                MoveOutFromUnder(Pawn, Vehicle, LaunchDirection);

            auto LaunchVelocity = bLandedOn ? BuildLandedOnLaunchVelocity(Pawn, LaunchDirection)
                                            : BuildLaunchVelocity(LaunchDirection, bGroundContact ? Flat : 0.0, bVerticalContact ? VerticalSpeed : 0.0, Tuning);

            // (no fall damage when they come back down)
            Pawn->LaunchCharacterJump(LaunchVelocity, true, true, true, true);

            if (bDamage)
            {
                if (!bDriverLookedUp)
                {
                    bDriverLookedUp = true;
                    Driver = Vehicle->GetDriver();
                }

                if (ShouldDamage(Pawn, Driver))
                    ApplyDamage(Pawn, Vehicle, Driver, ResolveDamage(Speed, Tuning));
            }

            Pawn->ForceNetUpdate();
        }

        bScanInProgress = false;
    }

    FVehicleState& GetVehicleState(AFortAthenaVehicle* Vehicle)
    {
        for (auto& State : VehicleStates)
            if (State.Vehicle.Get() == Vehicle)
                return State;

        VehicleStates.push_back({});
        VehicleStates.back().Vehicle = Vehicle;
        return VehicleStates.back();
    }

    void ResetIfNewWorld()
    {
        auto World = UWorld::GetWorld();

        if (World == LastWorld)
            return;

        LastWorld = World;
        PawnCache.clear();
        Cooldowns.clear();
        VehicleStates.clear();
        PawnCacheExpiryMs = VehicleScanExpiryMs = 0;
    }

    void OnVehicleMoved(AFortPhysicsPawn* Pawn, const FVector& Location, const FVector& LinearVelocity)
    {
        if (!bLaunch || !Pawn || !Pawn->IsA(AFortAthenaVehicle::StaticClass()))
            return;

        ResetIfNewWorld();

        auto Vehicle = (AFortAthenaVehicle*)Pawn;
        auto Now = GetTickCount64();

        auto& State = GetVehicleState(Vehicle);
        State.LastDriverMoveTimeMs = Now;
        State.LastLocation = Location;
        State.LastSampleTimeMs = Now;
        State.bHasSample = true;

        Evaluate(Vehicle, Location, LinearVelocity, Now);
    }
}

// 32.11 cars (SK vehicles) don't send ServerMove: the client sends input commands and the server simulates the
// physics itself. So every vehicle is checked from here, using its real physics velocity.
void TickVehicleBumps()
{
    using namespace VehicleBump;

    if (!bLaunch || !UWorld::GetWorld())
        return;

    ResetIfNewWorld();

    auto Now = GetTickCount64();

    static ULONGLONG LastTick = 0;
    if (Now - LastTick < 30)
        return;

    LastTick = Now;

    if (Now >= VehicleScanExpiryMs)
    {
        VehicleScanExpiryMs = Now + VehicleScanLifetimeMs;

        TArray<AFortAthenaVehicle*> Vehicles;
        GetAll<AFortAthenaVehicle>(Vehicles);

        for (auto Vehicle : Vehicles)
            if (Vehicle)
                GetVehicleState(Vehicle);

        Vehicles.Free();
    }

    for (size_t i = 0; i < VehicleStates.size();)
    {
        auto& State = VehicleStates[i];
        auto Vehicle = State.Vehicle.Get();

        if (!Vehicle)
        {
            VehicleStates.erase(VehicleStates.begin() + i);
            continue;
        }

        ++i;

        // vehicles that do send ServerMove are already handled there
        if (Now - State.LastDriverMoveTimeMs < DriverMoveGraceMs)
            continue;

        FVector Location = Vehicle->K2_GetActorLocation();
        FVector Velocity = Vehicle->GetVelocity();
        double Speed = std::sqrt(Velocity.X * Velocity.X + Velocity.Y * Velocity.Y + Velocity.Z * Velocity.Z);

        // no physics velocity reported: fall back to how far it moved since the last check
        if (Speed < 1.0 && State.bHasSample)
        {
            auto Elapsed = Now - State.LastSampleTimeMs;

            if (Elapsed > 0 && Elapsed <= MaxSampleIntervalMs)
            {
                double Seconds = (double)Elapsed * 0.001;
                Velocity = FVector((Location.X - State.LastLocation.X) / Seconds, (Location.Y - State.LastLocation.Y) / Seconds, (Location.Z - State.LastLocation.Z) / Seconds);
                Speed = std::sqrt(Velocity.X * Velocity.X + Velocity.Y * Velocity.Y + Velocity.Z * Velocity.Z);
            }
        }

        State.LastLocation = Location;
        State.LastSampleTimeMs = Now;
        State.bHasSample = true;

        // (a vehicle that just stopped dead on someone is still checked for a moment)
        bool bJustFell = State.LastFastFallMs && Now - State.LastFastFallMs <= FallMemoryMs;

        if ((Speed > 1.0 || bJustFell) && Speed <= MaxMeasuredSpeed)
            Evaluate(Vehicle, Location, Velocity, Now);
    }
}

static void ServerMove(UObject* Context, FFrame& Stack, void* Ret)
{
    FReplicatedPhysicsPawnState InState{};
    Stack.StepCompiledIn(&InState);
    Stack.IncrementCode();

    auto Pawn = (AFortPhysicsPawn*)Context;
    auto Rotation = InState.Rotation;

    Rotation.X -= 0.3f;
    Rotation.Y /= -0.75f;
    Rotation.Z += 0.15f;
    Rotation.W /= 1.1f;

    auto RootComponent = Pawn->RootComponent && Pawn->RootComponent->IsA(UPrimitiveComponent::StaticClass()) ? (UPrimitiveComponent*)Pawn->RootComponent : nullptr;

    if (RootComponent)
    {
        FTransform Transform{};
        Transform.Rotation = Rotation;
        Transform.Translation = InState.Translation;
        Transform.Scale3D = FVector(1, 1, 1);

        RootComponent->K2_SetWorldTransform(Transform, false, nullptr, true);
        RootComponent->SetPhysicsLinearVelocity(InState.LinearVelocity, false, FName());
        RootComponent->SetPhysicsAngularVelocityInRadians(InState.AngularVelocity, false, FName());
    }

    VehicleBump::OnVehicleMoved(Pawn, InState.Translation, InState.LinearVelocity);
}

void AFortPhysicsPawn__Init()
{
    ExecHook(AFortPhysicsPawn::StaticClass()->FindFunction("ServerMove"), ServerMove);
    ExecHook(AFortPhysicsPawn::StaticClass()->FindFunction("ServerMoveReliable"), ServerMove);
}
