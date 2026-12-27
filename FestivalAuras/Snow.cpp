// Season 7 snow (from Velora). The server places the game's own winter actor, which snows on buildings and everything far away.
// The ground, cliffs, trees, bushes and grass near the player, and the map screen, are done here while that actor says so.
// Without the actor (every match the server doesn't snow in) nothing here changes anything.

#include "pch.h"
#include "BushLights.h"
#include "ModShared.h"


// ---------------------------------------------------------------------------------------------------------------
// objects

static bool IsDying(const UObject* Object)
{
    return (uint32)Object->Flags & ((uint32)EObjectFlags::BeginDestroyed | (uint32)EObjectFlags::FinishDestroyed | (uint32)EObjectFlags::MirroredGarbage);
}

// The SDK's weak pointer, which starts empty and leaves out what the game is about to delete.
struct FWeak
{
    FWeakObjectPtr Pointer;

    FWeak(UObject* Object = nullptr)
    {
        Pointer.ObjectIndex = -1;
        Pointer.ObjectSerialNumber = 0;

        if (Object)
            Pointer = FWeakObjectPtr(Object);
    }

    UObject* Get() const
    {
        auto Object = Pointer.Get();
        return Object && !IsDying(Object) ? Object : nullptr;
    }

    template <typename T>
    T* As() const { return (T*)Get(); }
};

template <typename T>
static bool Is(const UObject* Object)
{
    static auto Class = T::StaticClass();
    return Object && Object->IsA(Class);
}

static bool Contains(const std::string& Text, const char* Part)
{
    return Text.find(Part) != std::string::npos;
}

static UWorld* GetWorldOf(UObject* Object)
{
    while (Object && !Is<ULevel>(Object))
        Object = Object->Outer;

    return Object ? ((ULevel*)Object)->OwningWorld : nullptr;
}

template <typename T>
static T* LoadKept(const wchar_t* Path)
{
    struct FLoaded
    {
        FWeak Object;
        bool bMissing = false;
    };

    static std::unordered_map<std::wstring, FLoaded> Known;

    auto& Loaded = Known[Path];

    if (auto Object = Loaded.Object.Get(); Object || Loaded.bMissing)
        return (T*)Object;

    auto Object = LoadPath(Path);

    if (Object && !Is<T>(Object))
        Object = nullptr;

    Loaded.Object = Object;
    Loaded.bMissing = !Object;

    if (Object)
        KeepLoaded(Object);
    else
        Log("snow: couldn't load %ls", Path);

    return (T*)Object;
}

// What the snow made or changed. The game would unload it (and bring it back green), so it is kept until the snow is gone.
static std::vector<UObject*> KeptForSnow;

static TArray<UObject*>* GetKeptObjects()
{
    auto World = UWorld::GetWorld();
    return World && World->OwningGameInstance ? &World->OwningGameInstance->ReferencedObjects : nullptr;
}

static void KeepForSnow(UObject* Object)
{
    if (auto Kept = GetKeptObjects())
    {
        Kept->Add(Object);
        KeptForSnow.push_back(Object);
    }
}

static void ReleaseKeptForSnow()
{
    std::unordered_map<UObject*, int32> Ours; // how often, what the game or the auras keep as well has to stay in there

    for (auto Object : KeptForSnow)
        Ours[Object]++;

    if (auto Kept = GetKeptObjects(); Kept && !Ours.empty())
    {
        // Backwards, ours came last.
        for (int32 Index = Kept->Num() - 1; Index >= 0; Index--)
        {
            auto Found = Ours.find((*Kept)[Index]);

            if (Found == Ours.end() || Found->second-- <= 0)
                continue;

            memmove(Kept->Data + Index, Kept->Data + Index + 1, (size_t)(Kept->NumElements - Index - 1) * sizeof(UObject*));
            Kept->NumElements--;
        }
    }

    KeptForSnow.clear();
}

static void Redraw(USceneComponent* Component)
{
    if (!Component->bVisible)
        return;

    // Both happen before the next frame is drawn, so nothing blinks.
    Component->SetVisibility(false, false);
    Component->SetVisibility(true, false);
}

// ---------------------------------------------------------------------------------------------------------------
// materials

static UMaterialInterface* GetParent(UMaterialInterface* Material)
{
    return Is<UMaterialInstance>(Material) ? ((UMaterialInstance*)Material)->Parent : nullptr;
}

// The material everything else in the chain is based on.
static UMaterialInterface* GetBaseMaterial(UMaterialInterface* Material)
{
    for (int32 Depth = 0; Material && Depth < 16; Depth++)
    {
        if (!Is<UMaterialInstance>(Material))
            return Material;

        Material = GetParent(Material);
    }

    return nullptr;
}

static UMaterialInstanceDynamic* CreateDynamic(UMaterialInterface* Original, UWorld* World)
{
    // A dynamic material can't be based on another one, so a copy of one starts from the same parent.
    const bool bCopy = Is<UMaterialInstanceDynamic>(Original);
    auto Material = UKismetMaterialLibrary::CreateDynamicMaterialInstance(World, bCopy ? GetParent(Original) : Original, FName(), EMIDCreationFlags::None);

    if (Material)
        KeepForSnow(Material);

    if (Material && bCopy)
        Material->K2_CopyMaterialInstanceParameters(Original, false);

    return Material;
}

static UTexture* GetSnowTexture()
{
    return LoadKept<UTexture2D>(L"/Game/Environments/Asteria/Terrain/Textures/T_Asteria_WindBlownSnow_01_D.T_Asteria_WindBlownSnow_01_D");
}

// The snow for the ground. Oasis and Battle Royale tint what is on it, so theirs is the game's whitest one.
static UTexture* GetGroundSnow(UMaterialInterface* Material)
{
    const auto Name = GetBaseMaterial(Material)->GetName();

    if (Contains(Name, "Athena_Terrain") || Contains(Name, "M_BB_"))
        return GetSnowTexture();

    return LoadKept<UTexture2D>(L"/Game/Athena/WinterArt/Textures/T_Snow01_D.T_Snow01_D");
}

static void SwapTexture(UMaterialInstanceDynamic* Material, const wchar_t* Name, UTexture* Texture)
{
    auto Current = Material->K2_GetTextureParameterValue(FName(Name));

    // A streaming virtual texture cannot be swapped for a normal one.
    if (Current && Texture && !Current->VirtualTextureStreaming)
        Material->SetTextureParameterValue(FName(Name), Texture);
}

// The material the game uses instead of this one on players that have Nanite on.
static FMaterialOverrideNanite& GetNanite(UMaterialInterface* Material)
{
    return Is<UMaterialInstance>(Material) ? ((UMaterialInstance*)Material)->NaniteOverrideMaterial : ((UMaterial*)Material)->NaniteOverrideMaterial;
}

static UMaterialInterface* FindNaniteMaterial(UMaterialInterface* Material)
{
    for (int32 Depth = 0; Material && Depth < 16; Depth++)
    {
        if (auto& Nanite = GetNanite(Material); Nanite.bEnableOverride)
            return Nanite.OverrideMaterial;

        Material = GetParent(Material);
    }

    return nullptr;
}

// A copy of a material that Change makes white, and the same for the one it has for Nanite.
template <typename FunctionType>
static UMaterialInstanceDynamic* Paint(UMaterialInterface* Material, UWorld* World, FunctionType Change)
{
    auto Painted = CreateDynamic(Material, World);

    if (!Painted)
        return nullptr;

    Change(Painted);

    if (auto Nanite = FindNaniteMaterial(Material))
    {
        if (auto PaintedNanite = CreateDynamic(Nanite, World))
        {
            Change(PaintedNanite);
            Painted->NaniteOverrideMaterial.OverrideMaterial = PaintedNanite;
            Painted->NaniteOverrideMaterial.bEnableOverride = true;
        }
    }

    return Painted;
}

using FColors = std::initializer_list<const wchar_t*>;

// Names a material does not have are skipped by the game.
static void SetColors(UMaterialInstanceDynamic* Material, const FLinearColor& Color, FColors Names)
{
    for (auto Name : Names)
        Material->SetVectorParameterValue(FName(Name), Color);
}

struct FBuiltInTexture
{
    FWeak Material;
    int32 Index = 0;
    FWeak Original;
};

static std::vector<FBuiltInTexture> BuiltInTextures;

// The textures that are built into a material, not the ones that are parameters.
static TArray<UObject*>* GetBuiltInTextures(UMaterialInterface* Material)
{
    // UMaterialInterface::GetCachedExpressionData, the argument is an empty TMicRecursionGuard
    uint8 Guard[16] = {};
    auto Data = (*(FMaterialCachedExpressionData* (***)(UMaterialInterface*, void*))Material)[0x2F8 / 8](Material, Guard);

    return Data && Data->ReferencedTextures.Num() > 0 && Data->ReferencedTextures.Num() < 256 ? &Data->ReferencedTextures : nullptr;
}

// Sand has no parameter for its texture, so the snow goes into the ground material itself.
static UTexture2D* LoadPicture(UWorld* World, int32 Id);

// Some grass of Battle Royale has its green fixed in the shader and multiplies it with a picture of the island. A picture this much
// brighter than white makes it plain white, whatever the green is.
static UTexture* GetBrightTexture(UWorld* World)
{
    static FWeak Bright;

    if (!Bright.Get())
    {
        // It lives in the game instance, in the world it would keep the whole map in memory.
        auto Texture = World ? UKismetRenderingLibrary::CreateRenderTarget2D(World->OwningGameInstance, 4, 4, ETextureRenderTargetFormat::RTF_RGBA16f, { 16.f, 16.f, 16.f, 1.f }, false, false) : nullptr;

        if (Texture)
            KeepLoaded(Texture);

        Bright = Texture;
        Log("snow: bright picture for the grass, %s", Texture ? "ready" : "could not be made");
    }

    return Bright.As<UTexture>();
}

static void SwapBuiltInTextures(UMaterialInterface* Material)
{
    static const std::unordered_set<std::string> Names =
    {
        "T_Helios_Sand_01_D", "T_Athena_Arid_MudVariant_01",                                           // Venture
        "T_desert_sand_base_C", "T_desert_sand_wavy_C", "T_Grasslands_AD_D1",                          // Oasis
        "T_Apollo_Sand_D_01", "T_Apollo_Dirt_D_01", "T_Apollo_Dirt_D_02", "T_Apollo_Grass_D_01", "T_Apollo_Forest_Floor_D_01", // Battle Royale
        "T_Apollo_Gravel_D_01", "T_Apollo_Scree_D_01", "T_Apollo_Swamp_Floor_D_01", "T_TRV_Grass_01_D", "T_Artemis_Frontier_Moss_01_D",
    };

    // Which region of Battle Royale is where. Each has a fixed tint in the shader, black is none of them.
    static const std::unordered_set<std::string> Masks = { "T_ApolloLandscapeBiomeMask", "T_ApolloGrass_ColorMask" };

    const auto Snow = GetGroundSnow(Material);
    const auto Black = LoadKept<UTexture2D>(L"/Engine/EngineResources/Black.Black");

    const auto Base = Material ? GetBaseMaterial(Material) : nullptr;
    const bool bBlades = Base && Contains(Base->GetName(), "M_LS_GrassMaster"); // grass that stands on the ground

    for (; Snow && Black && Material; Material = GetParent(Material))
    {
        auto Textures = GetBuiltInTextures(Material);

        for (int32 Index = 0; Textures && Index < Textures->Num(); Index++)
        {
            auto Texture = (*Textures)[Index];

            if (!Texture || !Is<UTexture2D>(Texture) || ((UTexture2D*)Texture)->VirtualTextureStreaming)
                continue;

            const bool bMask = Masks.contains(Texture->GetName());

            const bool bPatches = Texture->GetName() == "T_ApolloLandscapeMask"; // how bright the grass is, one picture for the whole island

            const bool bRegions = bBlades && Texture->GetName() == "T_ApolloBiome2";
            const bool bBladeColor = bBlades && Texture->GetName() == "T_Apollo_Grass_D_02";

            if (!bMask && !bPatches && !bRegions && !bBladeColor && !Names.contains(Texture->GetName()))
                continue;

            static FWeak Drifts; // the game's own makes the snow grey, this one has soft drifts in it

            if (bPatches && !Drifts.Get())
                Drifts = LoadPicture(UWorld::GetWorld(), 105);

            auto NewTexture = bMask ? (UTexture*)Black : bPatches ? Drifts.As<UTexture>() : bRegions ? GetBrightTexture(UWorld::GetWorld()) : Snow;

            if (!NewTexture)
                continue;

            Log("snow: %s in %s is snow now", Texture->GetName().c_str(), Material->GetName().c_str());
            KeepForSnow(Material);
            KeepForSnow(Texture);
            BuiltInTextures.push_back({ Material, Index, Texture });
            (*Textures)[Index] = NewTexture;
        }
    }
}

static void ClearBuiltInTextures()
{
    // Backwards, what has no textures of its own answers with the ones of its parent.
    for (auto Swapped = BuiltInTextures.rbegin(); Swapped != BuiltInTextures.rend(); ++Swapped)
    {
        auto Material = Swapped->Material.As<UMaterialInterface>();
        auto Original = Swapped->Original.Get();
        auto Textures = Material && Original ? GetBuiltInTextures(Material) : nullptr;

        if (Textures && Swapped->Index < Textures->Num())
            (*Textures)[Swapped->Index] = Original;
    }

    BuiltInTextures.clear();
}

// The ground of Battle Royale and the grass on it. Both get their colors from a picture of the island, which is plain white by now,
// and divide it by what each kind of ground has on average.
static void MakeApolloWhite(UMaterialInstanceDynamic* Material)
{
    SetColors(Material, { 0.88f, 0.90f, 0.93f, 1.f },
    {
        L"GrassMacroColorA", L"GrassMacroColorB", L"yellowish", L"SSC-1", L"SSC-2", L"SSC-3", L"GrassLSLayerEdgeColorA", L"GrassLSLayerEdgeColorB",
        L"TestNewColors", L"TestNewGrassColor", L"NoBiomes-DefaultGrassColor", L"NewGrass-TipsColor", L"FarmGrassColorA", L"FarmGrassColorB", L"FarmGrassColorC",
        L"GrasslandsGrassColorB", L"Mobile-StaticTerrainBaseColor", L"Mobile-BiomeGrassColorOverride_KL", L"Mobile-GrassEdgeColor", L"DirtColor", L"DirtColor1", L"DirtColor-dark1",
        L"GrassEdgeColorA", L"GrassEdgeColorB", L"GrassEdgeColorA_Swamp", L"GrassEdgeColorB_Swamp", L"Wheat-ColorA", L"Wheat-ColorB", L"Wheat-ColorC",
        L"Heather-ColorA", L"Heather-ColorB", L"Heather-ColorC", L"BiomeSandColor", L"MountainBiomeMudColor", L"Biome-SandColor", L"Biome-MudColor",
        L"Biome-SandColor_Swamp", L"Biome-MudColor_Swamp", L"Biome-WetMudColor", L"Biome-WetMudColorDark",
        L"FrontierMossDetailColor", L"Moss_Color_01", L"Moss_Color_02", L"Moss_Color_03", L"Moss_Color_04",
    });
    SetColors(Material, { 0.91f, 0.91f, 0.91f, 1.f }, // how bright the snow texture is
    {
        L"GrassAveragedColor-Div", L"BiomeSandDiv", L"MountainBiomeMudDiv", L"Biome-SandDiv", L"Biome-MudDiv", L"Biome-SandDiv_Swamp", L"Biome-MudDiv_Swamp", L"Biome-WetMudDiv",
    });
    SetColors(Material, { 1.f, 1.f, 1.f, 1.f },
    {
        L"Autumn-MudBiomeColorDiv", L"Frontier-MudBiomeColorDiv", L"Mountain-Mud", L"Tropical-Mud", L"Desert-Mud",
        L"Autumn-SandBiomeColorDiv", L"Frontier-SandBiomeColorDiv", L"Mountain-Sand", L"Tropical-Sand", L"Desert-Sand",
        L"Autumn-GrassEdge", L"Frontier-GrassEdge", L"Mountain-GrassEdge", L"Tropical-GrassEdge", L"Desert-GrassEdge", L"Common-GrassEdge",
    });
    SetColors(Material, { 2.f, 2.f, 2.f, 1.f }, { L"Autumn-GravelBiomeColorDiv", L"Frontier-GravelBiomeColorDiv", L"Mountain-Gravel", L"Tropical-Gravel", L"Desert-Gravel" }); // stays grey
}

// Fortnite's own wind-blown snow on grass, forest floor, dirt and sand. Roads and rock keep their look, so the map stays readable.
static void MakeGroundWhite(UMaterialInstanceDynamic* Material)
{
    auto Snow = GetGroundSnow(Material);

    SwapBuiltInTextures(Material);

    for (auto Name : { L"Grass", L"Forest", L"Mud", L"Mud_Diffuse", L"Mud Base Color", L"Arid Sand Base Color", L"Golf Grass Base Color" })
        SwapTexture(Material, Name, Snow);

    for (auto Name : { L"BiomeColormap", L"BiomeTexture" })
        SwapTexture(Material, Name, LoadKept<UTexture2D>(L"/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture"));

    for (auto Name : { L"Farm_Grass_Desat", L"Mountrain_Grass_Desat", L"Swamp_Grass_Desat", L"Grass_Tint" }) // the game's spelling
        Material->SetScalarParameterValue(FName(Name), 1.f);

    // The texture is a light grey blue, this brings it up to fresh snow.
    SetColors(Material, { 1.35f, 1.30f, 1.28f, 1.f }, { L"FarmGrass_Tint", L"MountainGrass_Tint", L"SwampGrass_Tint", L"Grass_Tint" });
    SetColors(Material, { 0.95f, 0.97f, 1.02f, 1.f }, { L"MudTint" });

    // Venture mixes these greens over the texture. The last one has how much of it in its alpha.
    SetColors(Material, { 1.f, 1.f, 1.f, 1.f }, { L"GrassMacroColorA", L"SSC-1", L"SSC-2", L"SSC-3", L"BottomGradient_Tint", L"565", L"fdsd" });
    SetColors(Material, { 0.93f, 0.96f, 1.f, 0.6f }, { L"GrassLerpColor" });

    // Oasis tints its sand, dirt and three kinds of grass. A little warm, its light turns plain white into purple grey.
    SetColors(Material, { 1.08f, 1.06f, 1.f, 1.f }, { L"Sand_ColotTint", L"Mud_ColorTint", L"Mud_ColorTint2", L"mud tint" }); // the game's spelling
    SetColors(Material, { 1.f, 1.f, 1.f, 1.f },
    {
        L"GrassMacroColorB", L"Golf_GrassColor", L"Golf Grass Macro ColorA", L"Golf Grass Macro ColorB", L"Grass_DesatRecolor",
        L"Arid_GrassMacroColorA", L"Arid_GrassMacroColorB", L"Arid_GrassMacroColor_Base", L"Arid_Grass_DesatRecolor",
    });
    SetColors(Material, { 0.93f, 0.96f, 1.f, 0.6f }, { L"Golf Grass Lerp Color", L"DefaultGrass_LerpColor", L"GolfGrass_LerpColor", L"AridGrassLerpColor" });
    SetColors(Material, { 1.f, 0.98f, 0.94f, 1.f }, { L"Arid_Grass_RecolorLow", L"Arid_Grass_RecolorHigh" });

    const auto Base = GetBaseMaterial(Material)->GetName();

    if (Contains(Base, "Apollo") || Contains(Base, "M_CommonLandscape") || Contains(Base, "M_Biome_"))
        MakeApolloWhite(Material);
}

static bool IsGround(UMaterialInterface* Base)
{
    const auto Name = Base->GetName();

    return Contains(Name, "Athena_Terrain") || Contains(Name, "M_BB_Landscape") || Contains(Name, "M_BB_Terrain_Mat")
        || Contains(Name, "M_PB_Landscape") || Contains(Name, "AridSM_Master")                    // Oasis
        || Contains(Name, "M_CommonLandscape") || Contains(Name, "Apollo_Terrain_Mat") || Contains(Name, "M_Biome_"); // Battle Royale
}

template <typename FunctionType>
static void ForEachGroundList(UPrimitiveComponent* Component, FunctionType Function)
{
    if (Is<ULandscapeComponent>(Component))
        Function((TArray<UMaterialInterface*>&)((ULandscapeComponent*)Component)->MaterialInstances);
    else
        Function(((UMeshComponent*)Component)->OverrideMaterials); // the one for Nanite is a mesh
}

static bool SnowOnLandscape(UPrimitiveComponent* Component, UWorld* World)
{
    bool bChanged = false;

    ForEachGroundList(Component, [&](TArray<UMaterialInterface*>& Materials)
    {
        for (int32 Index = 0; Index < Materials.Num(); Index++)
        {
            auto Material = Materials[Index];
            auto Base = Material && !Is<UMaterialInstanceDynamic>(Material) ? GetBaseMaterial(Material) : nullptr;
            auto Snowy = Base && IsGround(Base) ? Paint(Material, World, MakeGroundWhite) : nullptr;

            if (!Snowy)
                continue;

            Materials[Index] = Snowy;
            bChanged = true;
        }
    });

    if (bChanged)
        Redraw(Component);

    return bChanged;
}

static void ClearLandscape(UPrimitiveComponent* Component)
{
    ForEachGroundList(Component, [](TArray<UMaterialInterface*>& Materials)
    {
        for (int32 Index = 0; Index < Materials.Num(); Index++)
        {
            if (Is<UMaterialInstanceDynamic>(Materials[Index]))
                Materials[Index] = GetParent(Materials[Index]);
        }
    });

    Redraw(Component);
}

namespace SnowPaths
{
    static const wchar_t* const Pine1 = L"/Game/Environments/Props/Trees/Materials/PP2/MI_Pine_01_Ambient_Leaves_Snow.MI_Pine_01_Ambient_Leaves_Snow";
    static const wchar_t* const Pine2 = L"/Game/Athena/Environments/Materials/MI_Pine_05_Ambient_Leaves_Snow.MI_Pine_05_Ambient_Leaves_Snow";
    static const wchar_t* const LargeLeaves = L"/Game/Environments/Props/Trees/Materials/PP2/MI_Tree_Large_01_Ambient_Leaves_Snow.MI_Tree_Large_01_Ambient_Leaves_Snow";
    static const wchar_t* const LargeBark = L"/Game/Environments/Props/Trees/Materials/PP2/MI_Tree_Large_01_Ambient_LowDetail_Snow.MI_Tree_Large_01_Ambient_LowDetail_Snow";
    static const wchar_t* const MediumLeaves = L"/Game/Environments/Props/Trees/Materials/PP2/MI_Tree_Medium_01_Ambient_Leaves_Snow.MI_Tree_Medium_01_Ambient_Leaves_Snow";
    static const wchar_t* const MediumFar = L"/Game/Environments/Props/Trees/Materials/PP2/MI_Tree_Medium_04_Ambient_LOD_Snow.MI_Tree_Medium_04_Ambient_LOD_Snow";
    static const wchar_t* const Bush = L"/Game/Creative/BuildingActors/Props/Materials/CP_MI_Bush_Solid_2_Ambient_Winter.CP_MI_Bush_Solid_2_Ambient_Winter";
    static const wchar_t* const ShrubAtlas = L"/Game/Creative/Environments/Props/Shrubs/Materials/MI_CP_Shrub_Winter_01.MI_CP_Shrub_Winter_01";
    static const wchar_t* const HedgeRectangle = L"/Game/Creative/Environments/AthenaHedges/Materials/CP_MI_Rectangle192_Ambient_Snow.CP_MI_Rectangle192_Ambient_Snow";
    static const wchar_t* const HedgeCorner = L"/Game/Creative/Environments/AthenaHedges/Materials/CP_MI_LShaped192_Ambient_Snow.CP_MI_LShaped192_Ambient_Snow";
    static const wchar_t* const HedgeHigh = L"/Game/Creative/Environments/AthenaHedges/Materials/CP_MI_Square384_Ambient_Snow.CP_MI_Square384_Ambient_Snow";
    static const wchar_t* const Log1 = L"/Game/Environments/Props/Trees/Materials/M_Tree_Log_1_Inst_Winter.M_Tree_Log_1_Inst_Winter";
    static const wchar_t* const Log2 = L"/Game/Environments/Props/Trees/Materials/MI_FallenTree_01_Inst_Winter.MI_FallenTree_01_Inst_Winter";
    static const wchar_t* const Log3 = L"/Game/Environments/Props/Trees/Materials/MI_FallenTree_02_Inst_Winter.MI_FallenTree_02_Inst_Winter";
    static const wchar_t* const Stump = L"/Game/Environments/Props/Trees/Materials/MI_StumpSet_Inst_Winter.MI_StumpSet_Inst_Winter";
    static const wchar_t* const PineFar1 = L"/Game/ImpostorBaker/ImpostorLODs/AthenaTreeXmasPine_02/MI_AthenaTreeXmasPine_01_Impostor_Snow.MI_AthenaTreeXmasPine_01_Impostor_Snow";
    static const wchar_t* const PineFar2 = L"/Game/ImpostorBaker/ImpostorLODs/AthenaTreeXmasPine_02/MI_AthenaTreeXmasPine_02_Impostor_Snow.MI_AthenaTreeXmasPine_02_Impostor_Snow";
    static const wchar_t* const LargeTreeFar = L"/Game/ImpostorBaker/ImpostorLODs/AthenaTreeLarge_01/MI_AthenaTreeLarge_01_Impostor_Snow.MI_AthenaTreeLarge_01_Impostor_Snow";
    static const wchar_t* const MediumTreeFar = L"/Game/ImpostorBaker/ImpostorLODs/AthenaTreeMedium_01/MI_AthenaTreeMedium_01_Impostor_Snow.MI_AthenaTreeMedium_01_Impostor_Snow";
    static const wchar_t* const HeroTreeFar = L"/Game/ImpostorBaker/ImpostorLODs/AthenaHeroTree_02/MI_AthenaHeroTree_02_Impostor_Snow.MI_AthenaHeroTree_02_Impostor_Snow";
    static const wchar_t* const BigBush = L"/Game/Environments/Apollo/Foliage/BigBush/Materials/M_BigBush_Snow.M_BigBush_Snow";
    static const wchar_t* const BigBushCore = L"/Game/Environments/Apollo/Foliage/BigBush/Materials/M_BigBush_Opaque_Snow.M_BigBush_Opaque_Snow";
    static const wchar_t* const BigBushFar = L"/Game/ImpostorBaker/ImpostorLODs/Apollo_BigBush/MI_Apollo_BigBush_Snow.MI_Apollo_BigBush_Snow";
    static const wchar_t* const ApolloPine = L"/Game/Environments/Apollo/Foliage/PineTree/Materials/M_PineTree_Large_2_Snow.M_PineTree_Large_2_Snow";
    static const wchar_t* const ApolloMedium = L"/Game/Environments/Apollo/Foliage/Medium_Tree/Materials/M_Apollo_Medium_Tree_Leaves_2Snow.M_Apollo_Medium_Tree_Leaves_2Snow";
    static const wchar_t* const RedAlder = L"/Game/Environments/Apollo/Foliage/RedAlder/Materials/M_RedAlder2_Snow.M_RedAlder2_Snow";
}

enum class ESnowMatch : uint8
{
    Same,        // made for the same tree
    KeepLook,    // made for a similar one, so textures and wind come from the material it replaces
    WholeTree,   // like KeepLook, for a material that draws the whole tree without Nanite and only its bark with it
    OtherMaster, // the game's own replacement, although it is built from something else
};

struct FSnowMatch
{
    const char* Name;
    const wchar_t* Snow;
    ESnowMatch Match;
};

// The game still has the snowy materials of the old trees. The ones that only have the older "UseSnow" switch show no snow any more
// on trees, bushes and hedges, so those are not in here.
static const FSnowMatch SnowMatches[] =
{
    { "MI_Pine_01_Ambient_Leaves", SnowPaths::Pine1, ESnowMatch::Same },
    { "MI_Pine_02_Ambient_Leaves", SnowPaths::Pine2, ESnowMatch::Same },
    { "MI_Pine_03_Ambient_Leaves_Inst", SnowPaths::Pine2, ESnowMatch::Same },
    { "MI_Pine_05_Ambient_Leaves_Inst", SnowPaths::Pine2, ESnowMatch::KeepLook },
    { "TRV_Pine_01_Inst_leaf1", SnowPaths::Pine1, ESnowMatch::KeepLook },
    { "TRV_Pine_02_Inst_leaf", SnowPaths::Pine1, ESnowMatch::KeepLook },
    { "MI_Tree_Large_01_Ambient_Leaves", SnowPaths::LargeLeaves, ESnowMatch::Same },
    { "MI_Tree_Large_01_Ambient_Leaves2", SnowPaths::LargeLeaves, ESnowMatch::KeepLook },
    { "MI_Tree_Large_01_Ambient_LowDetail", SnowPaths::LargeBark, ESnowMatch::Same },
    { "MI_Tree_Large_01_Ambient_LowDetail_Bright", SnowPaths::LargeBark, ESnowMatch::KeepLook },
    { "MI_Tree_Medium_01_Ambient_Leaves", SnowPaths::MediumLeaves, ESnowMatch::Same },
    { "MI_Athena_Tree_Medium_01_Ambient_Leaves", SnowPaths::MediumLeaves, ESnowMatch::Same },
    { "MI_Tree_Medium_03_Ambient_Leaves", SnowPaths::MediumLeaves, ESnowMatch::KeepLook },
    { "MI_Athena_Tree_Medium_03_Ambient_Leaves", SnowPaths::MediumLeaves, ESnowMatch::KeepLook },
    { "MI_Tree_Medium_04_Ambient_Leaves", SnowPaths::MediumLeaves, ESnowMatch::KeepLook },
    { "MI_Athena_Tree_Medium_04_Ambient_Leaves", SnowPaths::MediumLeaves, ESnowMatch::KeepLook },
    { "MI_Tree_Medium_04_Ambient_LOD", SnowPaths::MediumFar, ESnowMatch::Same },
    { "MI_Tree_Medium_04_Ambient_LOD_FM", SnowPaths::MediumFar, ESnowMatch::Same },
    { "Athena_Tree_Willow_01_Leaves", SnowPaths::LargeLeaves, ESnowMatch::KeepLook },
    { "MI_Tree04_Ambient_Inst_leaf", SnowPaths::LargeLeaves, ESnowMatch::KeepLook },
    { "MI_Tree24a_Ambient_Leaves", SnowPaths::Bush, ESnowMatch::KeepLook },
    { "MI_Tree_Small_1a_Ambient_Leaves", SnowPaths::Bush, ESnowMatch::KeepLook },
    { "MI_Tree_Small_2a_Ambient_Leaves", SnowPaths::Bush, ESnowMatch::KeepLook },
    { "MI_Bush_Solid_1_Ambient_Leaves", SnowPaths::Bush, ESnowMatch::KeepLook },
    { "MI_Bush_Solid_2_Ambient_Leaves", SnowPaths::Bush, ESnowMatch::KeepLook },
    { "MI_Bush_Solid_3_Ambient_Leaves", SnowPaths::Bush, ESnowMatch::KeepLook },
    { "MI_Bush_Solid_2_Ambient", SnowPaths::Bush, ESnowMatch::Same },
    { "MI_Shrub_05_Atlas_Ambient", SnowPaths::ShrubAtlas, ESnowMatch::OtherMaster },
    { "MI_Rectangle192_Ambient", SnowPaths::HedgeRectangle, ESnowMatch::Same },
    { "MI_LShaped192_Ambient", SnowPaths::HedgeCorner, ESnowMatch::Same },
    { "MI_Square192_Ambient", SnowPaths::HedgeCorner, ESnowMatch::KeepLook },
    { "MI_Square384_Ambient", SnowPaths::HedgeHigh, ESnowMatch::Same },
    { "MI_Rectangle384_Ambient", SnowPaths::HedgeHigh, ESnowMatch::Same },
    { "MI_LShaped384_Ambient", SnowPaths::HedgeHigh, ESnowMatch::Same },
    { "M_Tree_Log_1", SnowPaths::Log1, ESnowMatch::Same },
    { "MI_FallenTree_01", SnowPaths::Log2, ESnowMatch::Same },
    { "MI_FallenTree_02", SnowPaths::Log3, ESnowMatch::Same },
    { "MI_StumpSet", SnowPaths::Stump, ESnowMatch::Same },
    { "MI_AthenaTreeXmasPine_01_Impostor", SnowPaths::PineFar1, ESnowMatch::Same },
    { "MI_AthenaTreeXmasPine_01_Impostor_MT", SnowPaths::PineFar1, ESnowMatch::Same },
    { "MI_AthenaTreeXmasPine_02_Impostor", SnowPaths::PineFar2, ESnowMatch::Same },
    { "MI_AthenaTreeXmasPine_02_Impostor_MT", SnowPaths::PineFar2, ESnowMatch::Same },
    { "MI_AthenaTreeXmasPine_06_Impostor_MT", SnowPaths::PineFar2, ESnowMatch::Same },
    { "MI_AthenaTreeLarge_01_Impostor", SnowPaths::LargeTreeFar, ESnowMatch::Same },
    { "MI_AthenaTreeLarge_01_Impostor_02", SnowPaths::LargeTreeFar, ESnowMatch::KeepLook },
    { "MI_AthenaTreeMedium_01_Impostor", SnowPaths::MediumTreeFar, ESnowMatch::Same },
    { "MI_AthenaTreeMedium_01_Impostor_FM", SnowPaths::MediumTreeFar, ESnowMatch::Same },
    { "MI_AthenaTreeMedium_03_01_Impostor", SnowPaths::LargeTreeFar, ESnowMatch::KeepLook },
    { "MI_AthenaTreeMedium_03_01_Impostor_FM", SnowPaths::LargeTreeFar, ESnowMatch::KeepLook },
    { "MI_AthenaTreePine_01_Impostor", SnowPaths::LargeTreeFar, ESnowMatch::KeepLook },
    { "MI_AthenaTreePine_02_Impostor", SnowPaths::LargeTreeFar, ESnowMatch::KeepLook },
    { "MI_AthenaTreeWillow_01_Impostor", SnowPaths::LargeTreeFar, ESnowMatch::KeepLook },
    { "MI_Tree_02b_Impostor", SnowPaths::LargeTreeFar, ESnowMatch::KeepLook },
    { "MI_AthenaHeroTree_02_Impostor", SnowPaths::HeroTreeFar, ESnowMatch::Same },
    { "TRV_Pine_02", SnowPaths::Pine1, ESnowMatch::WholeTree },
    { "TRV_Pine_03", SnowPaths::Pine1, ESnowMatch::WholeTree },
    { "Athena_Tree_Willow_01_Ambient", SnowPaths::LargeLeaves, ESnowMatch::WholeTree },
    { "MI_Tree04_Ambient", SnowPaths::LargeLeaves, ESnowMatch::WholeTree },
    // Venture
    { "MI_Rufus_Tree24a_Ambient_Leaves", SnowPaths::Bush, ESnowMatch::KeepLook },
    { "MI_Tree24b_Ambient_Leaves", SnowPaths::Bush, ESnowMatch::KeepLook },
    { "M_BigBush", SnowPaths::BigBush, ESnowMatch::Same },
    { "M_BigBush_LOD2", SnowPaths::BigBush, ESnowMatch::Same },
    { "M_BigBush_Opaque", SnowPaths::BigBushCore, ESnowMatch::Same },
    { "MI_Apollo_BigBush", SnowPaths::BigBushFar, ESnowMatch::Same },
    { "MI_Cylindrical192_Ambient", SnowPaths::HedgeHigh, ESnowMatch::KeepLook },
    // Oasis and Battle Royale
    { "MI_Palm_Tree_06", SnowPaths::LargeLeaves, ESnowMatch::WholeTree },
    { "MI_Palm_Tree_06a", SnowPaths::LargeLeaves, ESnowMatch::WholeTree },
    { "MI_Palm_Tree_06b", SnowPaths::LargeLeaves, ESnowMatch::WholeTree },
    { "MI_Palm_Tree_06c", SnowPaths::LargeLeaves, ESnowMatch::WholeTree },
    { "MI_Palm_Tree_06_Inst_leaf", SnowPaths::LargeLeaves, ESnowMatch::KeepLook },
    { "MI_Palm_Tree_06c_leaf", SnowPaths::LargeLeaves, ESnowMatch::KeepLook },
    { "M_PalmTree_A_Ambient", SnowPaths::LargeLeaves, ESnowMatch::WholeTree },
    { "M_PalmTree_B_Ambient", SnowPaths::LargeLeaves, ESnowMatch::WholeTree },
    { "M_PalmTree_C_Ambient", SnowPaths::LargeLeaves, ESnowMatch::WholeTree },
    { "M_PalmTree_A_Leaves_Ambient", SnowPaths::LargeLeaves, ESnowMatch::KeepLook },
    { "M_PalmTree_B_Leaves_Ambient", SnowPaths::LargeLeaves, ESnowMatch::KeepLook },
    { "M_PalmTree_C_Leaves_Ambient", SnowPaths::LargeLeaves, ESnowMatch::KeepLook },
    { "MI_PalmTree_01", SnowPaths::LargeTreeFar, ESnowMatch::KeepLook },
    { "MI_PalmTree_A", SnowPaths::LargeTreeFar, ESnowMatch::KeepLook },
    { "MI_PalmTree_B", SnowPaths::LargeTreeFar, ESnowMatch::KeepLook },
    { "MI_PalmTree_C", SnowPaths::LargeTreeFar, ESnowMatch::KeepLook },
    { "MI_PalmTreec_01", SnowPaths::LargeTreeFar, ESnowMatch::KeepLook },
    { "MI_JoshuaTree_01", SnowPaths::LargeTreeFar, ESnowMatch::KeepLook },
    { "Joshua_01_Leaf_Ambient", SnowPaths::LargeLeaves, ESnowMatch::KeepLook },
    { "M_ARI_Arid_Tree_01", SnowPaths::LargeLeaves, ESnowMatch::KeepLook },
    { "M_ARI_Dead_Tree_01", SnowPaths::LargeLeaves, ESnowMatch::KeepLook },
    { "MI_DES_CactusA", SnowPaths::LargeLeaves, ESnowMatch::KeepLook },
    { "MI_DES_Cactus_04", SnowPaths::LargeLeaves, ESnowMatch::KeepLook },
    { "MI_DES_Cactus_06_Intense", SnowPaths::LargeLeaves, ESnowMatch::KeepLook },
    { "MI_DES_Cactus_02_Impostor", SnowPaths::LargeTreeFar, ESnowMatch::KeepLook },
    { "M_Apollo_Medium_Tree_Leaves_2", SnowPaths::ApolloMedium, ESnowMatch::Same }, // its twin has no _ before the Snow
    { "M_PineTree_Small", SnowPaths::ApolloPine, ESnowMatch::KeepLook },
    { "M_RedAlder", SnowPaths::RedAlder, ESnowMatch::KeepLook },
    { "M_RedAlder_UnderGrowth", SnowPaths::RedAlder, ESnowMatch::KeepLook },
};

struct FSnowAnswer
{
    FWeak Material;
    FWeak Snow;
    bool bNone = true;
};

static std::unordered_map<UObject*, FSnowAnswer> SnowAnswers;

// The snow of one material with the textures, colors and wind of another.
static UMaterialInstanceDynamic* MixSnow(UMaterialInterface* Snow, UMaterialInterface* Look, UWorld* World)
{
    auto Mixed = CreateDynamic(Snow, World);

    if (!Mixed)
        return nullptr;

    static const wchar_t* const Names[] = { L"SnowNormal_Bias", L"SnowDiffuseContrast1", L"SnowDiffuseContrast2", L"SnowNormalContrast1", L"SnowNormalContrast2" };
    float Values[std::size(Names)];

    for (size_t Index = 0; Index < std::size(Names); Index++)
        Values[Index] = Mixed->K2_GetScalarParameterValue(FName(Names[Index]));

    Mixed->K2_CopyMaterialInstanceParameters(Look, false);

    for (size_t Index = 0; Index < std::size(Names); Index++)
    {
        if (Values[Index] != 0.f)
            Mixed->SetScalarParameterValue(FName(Names[Index]), Values[Index]);
    }

    return Mixed;
}

// For leaves without a snowy version. Their shape comes from another texture, so only the color changes.
static void MakeLeavesWhite(UMaterialInstanceDynamic* Material)
{
    for (auto Name : { L"BiomeTexture", L"Diffuse" })
        SwapTexture(Material, Name, GetSnowTexture());

    SetColors(Material, { 0.70f, 0.76f, 0.85f, 1.f }, { L"BiomeColor", L"Color1_Base", L"Green Vertex Channel Color", L"Color2_Lit" }); // from the third on for the Nanite bush and Battle Royale's hedges
    SetColors(Material, { 0.70f, 0.76f, 0.85f, 1.f }, { L"FlatColor" }); // Battle Royale's small bush, and its lower part
    SetColors(Material, { 0.42f, 0.50f, 0.62f, 1.f }, { L"Color3_Shadows", L"FlatColor2" });
    SetColors(Material, { 0.22f, 0.25f, 0.30f, 1.f }, { L"BiomeSSColor", L"SSS Color" }); // the light that shines through the leaves
}

// The holiday bush. Its lights are part of the material and stay as they are.
static void MakeHolidayBushWhite(UMaterialInstanceDynamic* Material)
{
    SwapTexture(Material, L"Diffuse", GetSnowTexture());
    SetColors(Material, { 0.70f, 0.76f, 0.85f, 1.f }, { L"Color1_Base" });
    SetColors(Material, { 0.80f, 0.85f, 0.92f, 1.f }, { L"Color2_Lit" });
    SetColors(Material, { 0.42f, 0.50f, 0.62f, 1.f }, { L"Color3_Shadows" });
    SetColors(Material, { 0.22f, 0.25f, 0.30f, 1.f }, { L"SSSColor" });
}

// Grass and the flowers in it. On Venture most of it takes the color of the ground under it, so that part is white already.
static void MakeGrassWhite(UMaterialInstanceDynamic* Material)
{
    for (auto Name : { L"GrassTextureToMatch", L"T_Grasslands_D", L"T_Athena_Grass_Farm_ColorMatched_D", L"T_Athena_Terrain_GroundColor",
        L"ColorGradient_Farm", L"ColorGradient_Mountain", L"ColorGradient_Standard", L"ColorGradient_Swamp" })
        SwapTexture(Material, Name, GetSnowTexture());

    SetColors(Material, { 0.93f, 0.96f, 1.f, 1.f },
    {
        L"GrassColor_FallBack", L"GrassColor_NoRVT", L"Grass_DefaultTint", L"Grass_DefaultTipTint", L"Grass_DefaultMobileTint", L"Grass_DefaultMobileTipTint",
        L"Grass_DefaultMobileMountainTint", L"MountainGrass_Tint", L"GrassSample_Tint", L"GrassSample_Tint_Arid", L"Arid_SandGrass_Tint", L"Grass_Tint",
        L"GrassTipTint", L"NeutralGrassColor", L"BottomGradient_Tint", L"Flower_BaseColor",
        L"CenterColor_Farm", L"CenterColor_Mountain", L"CenterColor_Standard", L"CenterColor_Swamp",
    });
    SetColors(Material, { 0.22f, 0.25f, 0.30f, 1.f }, { L"SSSColor" });
}

static void MakeApolloGrassWhite(UMaterialInstanceDynamic* Material)
{
    SwapTexture(Material, L"BiomeTexture", LoadKept<UTexture2D>(L"/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture"));
    SwapBuiltInTextures(Material);
    MakeApolloWhite(Material);
    SetColors(Material, { 0.88f, 0.92f, 0.98f, 1.f },
        { L"Color", L"Color2", L"Color_naniteBlend", L"Heather-UnderColor", L"Heather-ColorA", L"Heather-ColorB", L"Heather-ColorB2", L"HeatherGrasslands-ColorB", L"HeatherGrasslands-ColorB2" });
}

// The dry grass of Oasis
static void MakeDesertGrassWhite(UMaterialInstanceDynamic* Material)
{
    MakeGrassWhite(Material);
    SetColors(Material, { 0.88f, 0.92f, 0.98f, 1.f }, { L"ColorA", L"ColorB", L"ColorC", L"ColorD", L"LeafColor", L"LeafColor_1", L"SandGrass_NeutralColor", L"AridGrassColor1", L"AridGrassColor2" });
    SetColors(Material, { 0.42f, 0.50f, 0.62f, 1.f }, { L"ShadCol" });
}

// The grass around sidewalks and caves, in materials that have no snow of their own.
static void MakeGrassEdgeWhite(UMaterialInstanceDynamic* Material)
{
    for (auto Name : { L"T_Grasslands_D", L"GrassDiffuse" })
        SwapTexture(Material, Name, GetSnowTexture());
}

// The game has a snowy twin for nearly every tree of Battle Royale, close up and far away. It has the same name with _Snow behind it.
static UMaterialInterface* FindOwnSnow(UMaterialInterface* Material, UMaterialInterface* Base)
{
    if (Is<UMaterialInstanceDynamic>(Material))
        Material = GetParent(Material);

    const auto BaseName = Base->GetName();

    if (!Material || (BaseName != "M_Apollo_Tree_Master" && BaseName != "M_ImposterBump01_SimpleGrid"))
        return nullptr;

    const auto Name = Material->GetName();

    if (Contains(Name, "Snow"))
        return nullptr;

    // The name of its package is the path, ToString would cut the folders off.
    const auto SnowPath = std::format("{0}_Snow.{1}_Snow", Material->Outer->Name.GetRawString(), Name);
    auto Snow = LoadKept<UMaterialInterface>(std::wstring(SnowPath.begin(), SnowPath.end()).c_str());

    return Snow && GetBaseMaterial(Snow) == Base ? Snow : nullptr;
}

static std::vector<FWeak> FarModels; // dynamic materials that still have their green picture

struct FFarPicture
{
    FWeak Material;
    FWeak Original;
};

static std::vector<FFarPicture> FarPictures; // changed ones
static std::unordered_map<std::string, FWeak> SnowyPictures; // towns come and go while you move, each is only loaded once

struct FPackedPicture
{
    char Name[80];
    uint32 Start;
    uint32 Size;
};

static uint8* GetPackedPictures()
{
    static auto Pack = []
    {
        auto Module = (HMODULE)&__ImageBase;
        auto Resource = FindResourceW(Module, MAKEINTRESOURCEW(104), MAKEINTRESOURCEW(10)); // RCDATA
        auto Loaded = Resource ? LoadResource(Module, Resource) : nullptr;

        return Loaded ? (uint8*)LockResource(Loaded) : nullptr;
    }();

    return Pack;
}

// From far away a town is one model with a baked picture, lawns included. SnowFarPictures.bin has the ones with lawns, those are snow in it.
// Painting them during the match made the game wait for the graphics card each time.
static const FPackedPicture* FindPackedPicture(UObject* Texture)
{
    auto Pack = GetPackedPictures();
    const auto Name = Texture->GetName();

    for (uint32 Index = 0; Pack && Index < *(uint32*)Pack; Index++)
    {
        if (auto Picture = (const FPackedPicture*)(Pack + 4) + Index; Name == Picture->Name)
            return Picture;
    }

    return nullptr;
}

static void TickFarModels(UWorld* World)
{
    static uint64 NextPicture = 0;

    const uint64 Now = GetTickCount64();

    if (FarModels.empty() || Now < NextPicture)
        return;

    auto Material = FarModels.front().As<UMaterialInstanceDynamic>();
    FarModels.erase(FarModels.begin());

    auto Texture = Material ? Material->K2_GetTextureParameterValue(FName(L"DiffuseTexture")) : nullptr;
    auto Packed = Is<UTexture2D>(Texture) ? FindPackedPicture(Texture) : nullptr;

    if (!Packed)
        return;

    auto& Snowy = SnowyPictures[Packed->Name];

    if (!Snowy.Get())
    {
        // shortcut: the new picture has no smaller versions for far away, make them if towns flicker from the bus
        auto Picture = UKismetRenderingLibrary::ImportBufferAsTexture2D(World, TArray<uint8>(GetPackedPictures() + Packed->Start, (int32)Packed->Size, (int32)Packed->Size));

        if (Picture)
            KeepForSnow(Picture);

        Snowy = Picture;
        NextPicture = Now + 50;
        Log("snow: far picture %s %s", Packed->Name, Picture ? "is snowy now" : "could not be made");
    }

    if (auto Picture = Snowy.As<UTexture2D>())
    {
        Material->SetTextureParameterValue(FName(L"DiffuseTexture"), Picture);
        FarPictures.push_back({ Material, Texture });
    }
}

static UMaterialInterface* FindSnowMaterial(UMaterialInterface* Material, UWorld* World)
{
    auto Base = GetBaseMaterial(Material);

    if (!Base)
        return nullptr;

    if (Contains(Base->GetName(), "BaseFlattenMaterialAthena"))
    {
        // Towns that can be destroyed already have a dynamic material that the game keeps using, so that one is changed itself. Ours come
        // by here too, their picture is not a lawn anymore.
        const bool bDynamic = Is<UMaterialInstanceDynamic>(Material);
        auto Painted = bDynamic ? (UMaterialInstanceDynamic*)Material : CreateDynamic(Material, World);
        auto Texture = Painted ? Painted->K2_GetTextureParameterValue(FName(L"DiffuseTexture")) : nullptr;

        if (!Is<UTexture2D>(Texture) || !FindPackedPicture(Texture))
            return nullptr;

        FarModels.push_back(Painted);

        if (bDynamic)
            Log("snow: %s is changed in the game's own material", Texture->GetName().c_str());

        return bDynamic ? nullptr : Painted;
    }

    if (auto Snow = FindOwnSnow(Material, Base))
        return Snow;

    // Most trunks are based on the leaves of their tree, so they would get leaves as bark further down.
    if (Base->GetName() == "M_Apollo_Tree_Master" && Contains((Is<UMaterialInstanceDynamic>(Material) ? GetParent(Material) : Material)->GetName(), "Trunk"))
        return nullptr;

    bool bCliff = false, bSidewalk = false, bLeaveAlone = false;

    for (auto Part = Material; Part; Part = GetParent(Part))
    {
        const auto Name = Part->GetName();

        auto IsOneOf = [&](std::initializer_list<const char*> Names) { return std::ranges::any_of(Names, [&](auto Other) { return Name == Other; }); };
        auto HasOneOf = [&](std::initializer_list<const char*> Names) { return std::ranges::any_of(Names, [&](auto Other) { return Contains(Name, Other); }); };

        if (HasOneOf({ "Snow", "Winter" }))
            return nullptr;

        if (HasOneOf({ "MI_Grass_", "M_FieldGrass", "MI_Athena_Grass", "M_Athena_Grass", "M_Athena_Flower", "M_Rufus_Grass_Flower", "M_Rufus_Flower", "_BB_DefaultGrass" }))
            return Paint(Material, World, MakeGrassWhite);

        if (Contains(Name, "M_LS_GrassMaster"))
            return Paint(Material, World, MakeApolloGrassWhite);

        if (HasOneOf({ "M_Rufus_Athena_DesertGrass", "M_Athena_DesertGrass" }))
            return Paint(Material, World, MakeDesertGrassWhite);

        // Tilted's round trees, an old green look on a model the game has snow for
        if (Name == "MI_Tree02")
            return FindSnowMaterial(LoadKept<UMaterialInterface>(L"/Game/Environments/Props/Trees/Materials/PP2/MI_Tree04_Ambient.MI_Tree04_Ambient"), World);

        if (Name == "M_Small_Holiday_Bush")
            return Paint(Material, World, MakeHolidayBushWhite);

        // The small round bushes, the hero tree, the shrubs and the plants that grow in the grass
        if (IsOneOf({ "MI_Shrub_01Other_Ambient", "MI_Shrub_03_Ambient", "MI_Shrub_04_Ambient", "MI_Rufus_Shrub_04_Ambient", "MI_Shrub_21_Ambient", "MI_Shrub_21_Ambient_Athena", "MI_Shrub_22_Ambient",
            "MI_Shrub_23_Ambient", "MI_TreeForestBush_Ambient_Leaves", "MI_Tree_Bush_3_Inst", "MI_Athena_Bush_NoFade", "MI_Athena_HeroTree_leaf", "MI_Athena_Plants_01", "MI_TRV_Plants_02_Ambient", "M_TRV_SWP_Plants_01B_Ambient",
            "MI_Hedge", "MI_Apollo_Bush", "MI_DES_Shrubs_03_Ambient", "MI_AridBursh_03", "MI_Athena_Bush_Fade_01" })) // the game's spelling
            return Paint(Material, World, MakeLeavesWhite);

        if (IsOneOf({ "M_Sidewalk_GrassTerrain", "M_Terrain_SidewalkAndStreets_Grass", "M_Terrain_Cave_Grass" }))
            return Paint(Material, World, MakeGrassEdgeWhite);

        for (auto& Match : SnowMatches)
        {
            if (Name != Match.Name)
                continue;

            auto Snow = LoadKept<UMaterialInterface>(Match.Snow);

            if (!Snow)
                return nullptr;

            if (Match.Match != ESnowMatch::OtherMaster && GetBaseMaterial(Snow) != Base)
            {
                Log("snow: %s is built differently in this version, it stays green", Match.Name);
                return nullptr;
            }

            if (Match.Match == ESnowMatch::WholeTree)
            {
                auto Mixed = MixSnow(Snow, Material, World);

                if (auto Bark = Mixed ? FindNaniteMaterial(Material) : nullptr)
                {
                    Mixed->NaniteOverrideMaterial.OverrideMaterial = Bark;
                    Mixed->NaniteOverrideMaterial.bEnableOverride = true;
                }

                return Mixed;
            }

            return Match.Match == ESnowMatch::KeepLook || (Is<UMaterialInstanceDynamic>(Material) && Match.Match == ESnowMatch::Same) ? MixSnow(Snow, Material, World) : Snow;
        }

        bCliff |= Contains(Name, "Cliff");
        bSidewalk |= Contains(Name, "Sidewalk");
        bLeaveAlone |= HasOneOf({ "Stream", "River", "Cliff_Asph", "Concerte", "Concrete" });
    }

    if (bLeaveAlone || !IsGround(Base))
        return nullptr;

    auto SnowGround = LoadKept<UMaterialInterface>(L"/Game/Athena/Environments/Landscape/Material/Athena_Terrain_Mat_Biome_ForceSnow.Athena_Terrain_Mat_Biome_ForceSnow");
    auto SnowCliff = LoadKept<UMaterialInterface>(L"/Game/Athena/Environments/Landscape/Material/Athena_Terrain_Mat_Biome_Cliff_ForceSnow.Athena_Terrain_Mat_Biome_Cliff_ForceSnow");

    // Only what is made from the same material can show the game's own snow. Venture has its own ground materials, those are painted.
    if (!bSidewalk && SnowGround && SnowCliff && GetBaseMaterial(SnowGround) == Base)
        return bCliff ? SnowCliff : SnowGround;

    return Paint(Material, World, MakeGroundWhite);
}

static UMaterialInterface* GetSnowMaterial(UMaterialInterface* Material, UWorld* World)
{
    if (auto Known = SnowAnswers.find(Material); Known != SnowAnswers.end() && Known->second.Material.Get() == Material)
    {
        if (Known->second.bNone)
            return nullptr;

        if (auto Snow = Known->second.Snow.As<UMaterialInterface>())
            return Snow;
    }

    auto Snow = FindSnowMaterial(Material, World);

    SnowAnswers[Material] = { Material, Snow, !Snow };

    if (Snow)
        SnowAnswers[Snow] = { Snow, nullptr, true }; // it is snowy already

    return Snow;
}

// ---------------------------------------------------------------------------------------------------------------
// the ground far away

// Close up the ground is painted by the game while it runs. Further away it shows a small picture of the whole island that was
// painted when the map was made, and that one is green. Without it the game paints the far ground as well, with the snow on it.
struct FFarGround
{
    FWeak Component;
    FWeak Picture;
};

static std::vector<FFarGround> FarGrounds;

static void SnowOnFarGround(URuntimeVirtualTextureComponent* Component)
{
    // There is one for the height of the ground too, snow does not change that.
    if (!Component->VirtualTexture || !Component->StreamingTexture || Contains(Component->VirtualTexture->GetName(), "Height"))
        return;

    KeepForSnow(Component->StreamingTexture);
    FarGrounds.push_back({ Component, Component->StreamingTexture });
    Log("snow: the far ground %s is painted with snow now", Component->VirtualTexture->GetName().c_str());

    Component->StreamingTexture = nullptr;
    Redraw(Component);
}

static void ClearFarGround()
{
    for (auto& Far : FarGrounds)
    {
        if (auto Component = Far.Component.As<URuntimeVirtualTextureComponent>())
        {
            Component->StreamingTexture = Far.Picture.As<UVirtualTextureBuilder>();
            Redraw(Component);
        }
    }

    FarGrounds.clear();
}

// ---------------------------------------------------------------------------------------------------------------
// models and what grows on the ground

struct FSnowyModel
{
    FWeak Model;
    int32 Index = 0;
    FWeak Original;
};

static std::vector<FSnowyModel> SnowyModels;
static std::unordered_map<UObject*, uint64> ModelChanged; // when, for the models that are snowy now

// Snow on the model itself. Whatever the game places after this is snowy from the first moment.
static int32 SnowOnModel(UStaticMesh* Model, UWorld* World)
{
    if (ModelChanged.count(Model))
        return 0;

    int32 Changed = 0;

    for (int32 Index = 0; Index < Model->StaticMaterials.Num() && Index < 16; Index++)
    {
        auto Original = Model->StaticMaterials[Index].MaterialInterface;

        // The game bases a dynamic material on this one, that does not work with a dynamic one. SnowOnMesh does these.
        if (auto Base = Original ? GetBaseMaterial(Original) : nullptr; Base && Contains(Base->GetName(), "BaseFlattenMaterialAthena_MedHLOD"))
            continue;

        auto Snow = Original ? GetSnowMaterial(Original, World) : nullptr;

        if (!Snow)
            continue;

        KeepForSnow(Model);
        KeepForSnow(Original);
        SnowyModels.push_back({ Model, Index, Original });
        Model->StaticMaterials[Index].MaterialInterface = Snow;
        Changed++;
    }

    if (Changed)
        ModelChanged[Model] = GetTickCount64();

    return Changed;
}

static bool IsLoaded(UObject* Object)
{
    constexpr auto NotReady = (uint32)EObjectFlags::ClassDefaultObject | (uint32)EObjectFlags::ArchetypeObject | (uint32)EObjectFlags::NeedInitialization
        | (uint32)EObjectFlags::NeedLoad | (uint32)EObjectFlags::NeedPostLoad | (uint32)EObjectFlags::NeedPostLoadSubobjects;

    return !IsDying(Object) && !((uint32)Object->Flags & NotReady);
}

static void ClearModels()
{
    if (SnowyModels.empty())
        return;

    for (auto& Snowy : SnowyModels)
    {
        if (auto Model = Snowy.Model.As<UStaticMesh>())
            Model->StaticMaterials[Snowy.Index].MaterialInterface = Snowy.Original.As<UMaterialInterface>();
    }

    // What is on the map still shows the snow until it is drawn anew.
    for (int32 Index = 0; Index < UObject::GObjects->Num(); Index++)
    {
        auto Object = UObject::GObjects->GetByIndex(Index);

        if (Object && IsLoaded(Object) && Is<UStaticMeshComponent>(Object) && ModelChanged.count(((UStaticMeshComponent*)Object)->StaticMesh))
            Redraw((UStaticMeshComponent*)Object);
    }

    SnowyModels.clear();
    ModelChanged.clear();
}

struct FSnowyGrass
{
    FWeak Type;
    int32 Index = 0;
    int32 Slot = 0;
    FWeak Original;
};

static std::vector<FSnowyGrass> SnowyGrass;

struct FHolidayBush
{
    FWeak Type;
    int32 Index = 0;
    FWeak Model;
    EGrassScaling Scaling = EGrassScaling::Uniform;
    FFloatInterval Width{};
    FFloatInterval Height{};
};

static std::vector<FHolidayBush> HolidayBushes;

// Whether the game can draw a material on many copies at once. If it cannot, everything with it would be plain grey.
static bool CanBeRepeated(UMaterialInterface* Material)
{
    auto Base = Material ? GetBaseMaterial(Material) : nullptr;

    return Base && ((UMaterial*)Base)->bUsedWithInstancedStaticMeshes;
}

// A few kinds of bushes grow out of the ground like grass, and where each of them stands is not known here. They grow as the small
// holiday bush of the game, which has its lights built in, in the size of the bush they replace.
static bool GrowHolidayBush(ULandscapeGrassType* Type, int32 Index, UWorld* World)
{
    struct FReplaced
    {
        const char* Model;
        float Width;
        float Height;
    };

    static const FReplaced Replaced[] = { { "Athena_Shrub_21", 0.96f, 0.72f }, { "Shrub_04", 0.50f, 0.54f }, { "Shrub_01_Other_Searched", 0.15f, 0.19f }, { "SM_Athena_Bush_01", 0.86f, 0.81f } };

    auto& Kind = Type->GrassVarieties[Index];

    if (!Kind.GrassMesh)
        return false;

    const auto Name = Kind.GrassMesh->GetName();
    auto Bush = std::ranges::find_if(Replaced, [&](auto& Other) { return Name == Other.Model; });

    if (Bush == std::end(Replaced))
        return false;

    auto Holiday = LoadKept<UStaticMesh>(L"/Game/Environments/Apollo/Foliage/BigBush/Meshes/Small_Bush_Holiday.Small_Bush_Holiday");

    if (!Holiday || Holiday->StaticMaterials.Num() == 0 || !CanBeRepeated(Holiday->StaticMaterials[0].MaterialInterface))
    {
        static bool bTold = false;

        if (!std::exchange(bTold, true))
            Log("snow: the holiday bush can't grow here, the growing bushes stay without lights");

        return false;
    }

    KeepForSnow(Type);
    KeepForSnow(Kind.GrassMesh);
    HolidayBushes.push_back({ Type, Index, Kind.GrassMesh, Kind.Scaling, Kind.ScaleX, Kind.ScaleZ });
    SnowOnModel(Holiday, World);

    const auto Width = Kind.ScaleX;
    const auto Height = Kind.Scaling == EGrassScaling::Uniform ? Width : Kind.ScaleZ;

    // The materials that were put on the old bush would go on the new one too.
    for (int32 Slot = 0; Slot < Kind.OverrideMaterials.Num(); Slot++)
    {
        if (Kind.OverrideMaterials[Slot])
            KeepForSnow(Kind.OverrideMaterials[Slot]);

        SnowyGrass.push_back({ Type, Index, Slot, Kind.OverrideMaterials[Slot] });
        Kind.OverrideMaterials[Slot] = Holiday->StaticMaterials[0].MaterialInterface;
    }

    Kind.GrassMesh = Holiday;
    Kind.Scaling = EGrassScaling::LockXY;
    Kind.ScaleX = { Width.Min * Bush->Width, Width.Max * Bush->Width };
    Kind.ScaleZ = { Height.Min * Bush->Height, Height.Max * Bush->Height };
    Log("snow: %s grows as a bush with Christmas lights", Name.c_str());

    return true;
}

// The ground grows grass around the player all the time. With this it is white from the start, wherever it grows.
static int32 SnowOnGrassType(ULandscapeGrassType* Type, UWorld* World)
{
    int32 Changed = 0;

    for (int32 Index = 0; Index < Type->GrassVarieties.Num() && Index < 32; Index++)
    {
        Changed += GrowHolidayBush(Type, Index, World);

        auto& Materials = Type->GrassVarieties[Index].OverrideMaterials;

        for (int32 Slot = 0; Slot < Materials.Num() && Slot < 16; Slot++)
        {
            auto Original = Materials[Slot];
            auto Snow = Original ? GetSnowMaterial(Original, World) : nullptr;

            if (!Snow)
                continue;

            KeepForSnow(Type);
            KeepForSnow(Original);
            SnowyGrass.push_back({ Type, Index, Slot, Original });
            Materials[Slot] = Snow;
            Changed++;
        }
    }

    return Changed;
}

// What has grown already still has the old look, this lets it grow again.
static void FlushGrass(UWorld* World)
{
    UKismetSystemLibrary::ExecuteConsoleCommand(World, L"grass.FlushCache", nullptr);
}

static void ClearGrass(UWorld* World)
{
    if (SnowyGrass.empty() && HolidayBushes.empty())
        return;

    for (auto& Bush : HolidayBushes)
    {
        auto Type = Bush.Type.As<ULandscapeGrassType>();
        auto Original = Bush.Model.As<UStaticMesh>();

        if (!Type || !Original)
            continue;

        auto& Kind = Type->GrassVarieties[Bush.Index];

        Kind.GrassMesh = Original;
        Kind.Scaling = Bush.Scaling;
        Kind.ScaleX = Bush.Width;
        Kind.ScaleZ = Bush.Height;
    }

    for (auto& Grass : SnowyGrass)
    {
        if (auto Type = Grass.Type.As<ULandscapeGrassType>())
            Type->GrassVarieties[Grass.Index].OverrideMaterials[Grass.Slot] = Grass.Original.As<UMaterialInterface>();
    }

    HolidayBushes.clear();
    SnowyGrass.clear();

    if (World)
        FlushGrass(World);
}

struct FChangedMesh
{
    FWeak Component;
    int32 Index = 0;
    FWeak Original;
};

struct FCheckedMesh
{
    FWeak Component;
    uint64 CheckAgain = 0;
};

static std::vector<FWeak> SnowyLandscapes;
static std::vector<FChangedMesh> SnowyMeshes;
static std::unordered_map<int32, FCheckedMesh> CheckedMeshes;

static int32 SnowOnMesh(UStaticMeshComponent* Component, UWorld* World)
{
    int32 Changed = 0;

    // Placed before its model got snow, so it still shows the green one.
    if (auto Model = ModelChanged.find(Component->StaticMesh); Model != ModelChanged.end() && GetTickCount64() - Model->second < 15000)
        Redraw(Component);

    const int32 Num = Component->GetNumMaterials();

    for (int32 Index = 0; Index < Num && Index < 16; Index++)
    {
        auto Material = Component->GetMaterial(Index);
        auto Snow = Material ? GetSnowMaterial(Material, World) : nullptr;

        if (!Snow)
            continue;

        SnowyMeshes.push_back({ Component, Index, Material });
        Component->SetMaterial(Index, Snow);
        Changed++;
    }

    return Changed;
}

// ---------------------------------------------------------------------------------------------------------------
// the map screen

// The pictures of the map are a parameter of these materials. The snowy ones are inside this DLL, under Resource.
struct FMapPicture
{
    const wchar_t* Materials[2];
    const wchar_t* Original;
    int32 Resource;

    FWeak Loaded[2];
    FWeak Green;
    FWeak Ours;
    bool bFailed = false;
};

static FMapPicture MapPictures[] =
{
    // Reload Venture
    { { L"/BlastBerry/Minimap/M_MiniMap_BlastBerry_MapBase1.M_MiniMap_BlastBerry_MapBase1", L"/BlastBerry/Minimap/M_MinimapBlastBerry_FOW.M_MinimapBlastBerry_FOW" },
        L"/BlastBerry/Minimap/Capture_Iteration_Discovered_BlastBerry.Capture_Iteration_Discovered_BlastBerry", 101 },
    // Reload Oasis
    { { L"/BlastBerry/Minimap/M_MiniMap_PunchBerry_MapBase1.M_MiniMap_PunchBerry_MapBase1", L"/BlastBerry/Minimap/M_MinimapPunchBerry_FOW.M_MinimapPunchBerry_FOW" },
        L"/BlastBerry/Minimap/Discovered_PunchBerry.Discovered_PunchBerry", 102 },
    // Battle Royale. The game has four pictures of it for different weeks, they are the same but for one spot on the west coast.
    { { L"/Game/Athena/Apollo/Maps/Clyde/M_MiniMap_ApolloRetro.M_MiniMap_ApolloRetro", L"/Game/Athena/Apollo/Maps/Clyde/M_MinimapApolloRetro_FOW.M_MinimapApolloRetro_FOW" },
        L"/Game/Athena/Apollo/Maps/Clyde/Textures/Week3_Adjusted.Week3_Adjusted", 103 },
};

struct FSnowyMap
{
    FWeak Material;
    FMapPicture* Map = nullptr;
};

static std::vector<FSnowyMap> SnowyMaps;

static UTexture2D* LoadPicture(UWorld* World, int32 Id)
{
    auto Module = (HMODULE)&__ImageBase;
    auto Resource = FindResourceW(Module, MAKEINTRESOURCEW(Id), MAKEINTRESOURCEW(10)); // RCDATA
    auto Loaded = Resource ? LoadResource(Module, Resource) : nullptr;
    const int32 Size = Resource ? (int32)SizeofResource(Module, Resource) : 0;

    // The game only reads the bytes.
    auto Picture = Loaded ? UKismetRenderingLibrary::ImportBufferAsTexture2D(World, TArray<uint8>((uint8*)LockResource(Loaded), Size, Size)) : nullptr;

    if (Picture)
        KeepLoaded(Picture);

    Log("snow: picture %d, %d bytes, %s", Id, Size, Picture ? "ready" : "could not be made");

    return Picture;
}

static void FindMapMaterials(UWorld* World)
{
    for (auto& Map : MapPictures)
    {
        for (int32 Index = 0; Index < 2; Index++)
            Map.Loaded[Index] = StaticFindObject(Map.Materials[Index], UMaterialInterface::StaticClass());

        Map.Green = StaticFindObject(Map.Original, UTexture2D::StaticClass());

        if (!Map.bFailed && !Map.Ours.Get() && (Map.Loaded[0].Get() || Map.Loaded[1].Get()))
        {
            Map.Ours = LoadPicture(World, Map.Resource);
            Map.bFailed = !Map.Ours.Get();
        }
    }
}

static FMapPicture* GetMapOf(UObject* Material)
{
    for (int32 Depth = 0; Material && Depth < 4; Depth++)
    {
        for (auto& Map : MapPictures)
        {
            if (Map.Ours.Get() && (Material == Map.Loaded[0].Get() || Material == Map.Loaded[1].Get()))
                return &Map;
        }

        Material = Is<UMaterialInstanceDynamic>(Material) ? GetParent((UMaterialInterface*)Material) : nullptr;
    }

    return nullptr;
}

static bool SnowOnMapMaterial(UMaterialInstanceDynamic* Material)
{
    auto Map = GetMapOf(Material);
    auto Picture = Map ? Map->Ours.As<UTexture>() : nullptr;

    if (!Picture || Material->K2_GetTextureParameterValue(FName(L"MapTexture")) == Picture)
        return false;

    Material->SetTextureParameterValue(FName(L"MapTexture"), Picture);

    if (std::ranges::none_of(SnowyMaps, [&](auto& Known) { return Known.Material.Get() == Material; }))
        SnowyMaps.push_back({ Material, Map });

    return true;
}

// An image that shows the material itself has no parameters yet, asking for its dynamic material gives it one.
static bool SnowOnMapImage(UImage* Image)
{
    auto Resource = Image->Brush.ResourceObject;

    if (!Resource || Is<UMaterialInstanceDynamic>(Resource) || !GetMapOf(Resource))
        return false;

    static auto GetDynamicMaterial = UImage::StaticClass()->GetFunction("Image", "GetDynamicMaterial"); // the SDK's UMG functions are not in this project
    struct { UMaterialInstanceDynamic* ReturnValue; } Params{};

    if (GetDynamicMaterial)
        Image->ProcessEvent(GetDynamicMaterial, &Params);

    return Params.ReturnValue && SnowOnMapMaterial(Params.ReturnValue);
}

static void ClearMaps()
{
    for (auto& Snowy : SnowyMaps)
    {
        auto Material = Snowy.Material.As<UMaterialInstanceDynamic>();
        auto Green = Snowy.Map->Green.As<UTexture>();

        if (Material && Green)
            Material->SetTextureParameterValue(FName(L"MapTexture"), Green);
    }

    SnowyMaps.clear();
}

// ---------------------------------------------------------------------------------------------------------------
// Christmas lights on the bushes

// They glow by themselves and are not lamps, so they light nothing up. All the ones in a part of the map are drawn in one go,
// with the bulb and the material the game uses for the lights on its winter rails.
struct FLitBush
{
    FWeak Component;
    FWeak Model;
    int32 Count = 0;
    bool bVisible = false;
    std::vector<int64> Cells;
};

struct FBushPlace
{
    int32 Bush = 0;
    const FBushShape* Shape = nullptr;
    FTransform Transform;
};

struct FLightCell
{
    FWeak Lights;
    std::vector<FBushPlace> Places;
    uint64 UpdateAt = 0;
};

constexpr double LightCellSize = 4000.0;
constexpr int32 LightDistance = 11000;

static std::vector<FLitBush> LitBushes;
static std::unordered_map<UObject*, int32> LitBushOf;
static std::unordered_map<int64, FLightCell> LightCells;
static FWeak LightHolder;
static bool bLightsFailed = false;
static size_t NextLitBush = 0;

static const FBushShape* GetBushShape(UStaticMesh* Model)
{
    static std::unordered_map<UObject*, std::pair<FWeak, const FBushShape*>> Known;

    if (!Model)
        return nullptr;

    if (auto Found = Known.find(Model); Found != Known.end() && Found->second.first.Get() == Model)
        return Found->second.second;

    const auto Name = Model->GetName();
    auto Shape = std::ranges::find_if(BushShapes, [&](auto& Candidate) { return Name == Candidate.Model; });
    auto Result = Shape == std::end(BushShapes) ? nullptr : &*Shape;

    Known[Model] = { FWeak(Model), Result };

    return Result;
}

static FTransform MakePlace(double X, double Y, double Z, double Yaw = 0.0, double Scale = 1.0)
{
    FTransform Place{};

    Place.Rotation.Z = sin(Yaw / 2.0);
    Place.Rotation.W = cos(Yaw / 2.0);
    Place.Translation = { X, Y, Z };
    Place.Scale3D = { Scale, Scale, Scale };

    return Place;
}

static AActor* GetLightHolder(UWorld* World)
{
    if (auto Holder = LightHolder.As<AActor>())
        return Holder;

    const auto Place = MakePlace(0.0, 0.0, 0.0);
    auto Holder = UGameplayStatics::BeginDeferredActorSpawnFromClass(World, AActor::StaticClass(), Place, ESpawnActorCollisionHandlingMethod::AlwaysSpawn, nullptr, ESpawnActorScaleMethod::MultiplyWithRoot);

    if (Holder)
        UGameplayStatics::FinishSpawningActor(Holder, Place, ESpawnActorScaleMethod::MultiplyWithRoot);

    LightHolder = Holder;

    return Holder;
}

static UInstancedStaticMeshComponent* CreateLights(UWorld* World, const FTransform& Near)
{
    auto Bulb = LoadKept<UStaticMesh>(L"/Game/Environments/Helios/Props/Grindables/Meshes/SM_Proto_GrindWire_ChristmasLightBulb_01.SM_Proto_GrindWire_ChristmasLightBulb_01");
    auto Glow = LoadKept<UMaterialInterface>(L"/Game/Environments/Helios/Props/Grindables/Materials/M_ChristmasLifght_HISM.M_ChristmasLifght_HISM"); // the game's spelling
    auto Holder = Bulb && CanBeRepeated(Glow) ? GetLightHolder(World) : nullptr;
    auto Place = MakePlace(Near.Translation.X, Near.Translation.Y, Near.Translation.Z);
    auto Lights = Holder ? (UInstancedStaticMeshComponent*)Holder->AddComponentByClass(UInstancedStaticMeshComponent::StaticClass(), true, Place, false) : nullptr;

    if (!Lights)
        return nullptr;

    Lights->Mobility = EComponentMobility::Movable;
    Lights->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Lights->SetStaticMesh(Bulb);
    Lights->SetMaterial(0, Glow);
    Lights->SetCullDistance((float)LightDistance);
    Lights->SetCullDistances(LightDistance - 2000, LightDistance);
    Lights->SetCastShadow(false);

    return Lights;
}

static void UpdateLights(FLightCell& Cell, UWorld* World)
{
    Cell.UpdateAt = 0;

    auto Lights = Cell.Lights.As<UInstancedStaticMeshComponent>();

    if (!Lights && !Cell.Places.empty())
    {
        Lights = CreateLights(World, Cell.Places.front().Transform);
        Cell.Lights = Lights;

        if (!Lights)
        {
            bLightsFailed = true;
            Log("snow: the Christmas lights could not be made");
        }
    }

    if (!Lights)
        return;

    std::vector<FTransform> Bulbs;
    std::unordered_set<int64> Seen; // the game can have the same bush twice while it loads

    for (auto& Place : Cell.Places)
    {
        auto& Rotation = Place.Transform.Rotation;
        auto& Translation = Place.Transform.Translation;
        auto& Scale = Place.Transform.Scale3D;

        const int64 Spot = (int64)llround(Translation.X / 10.0) * 73856093LL ^ (int64)llround(Translation.Y / 10.0) * 19349663LL ^ (int64)llround(Translation.Z / 10.0) * 83492791LL;

        if (!Seen.insert(Spot).second)
            continue;

        const double Size = Place.Shape->Size * std::clamp((fabs(Scale.X) + fabs(Scale.Y) + fabs(Scale.Z)) / 3.0, 0.6, 1.6);

        for (int32 Index = 0; Index < Place.Shape->Num; Index++)
        {
            const auto& Bulb = Place.Shape->Bulbs[Index];
            const double X = Bulb.X * Scale.X, Y = Bulb.Y * Scale.Y, Z = Bulb.Z * Scale.Z;
            const double TX = 2.0 * (Rotation.Y * Z - Rotation.Z * Y), TY = 2.0 * (Rotation.Z * X - Rotation.X * Z), TZ = 2.0 * (Rotation.X * Y - Rotation.Y * X);

            // The bulb hangs down from its place, so it goes up by half its height.
            Bulbs.push_back(MakePlace(
                Translation.X + X + Rotation.W * TX + Rotation.Y * TZ - Rotation.Z * TY,
                Translation.Y + Y + Rotation.W * TY + Rotation.Z * TX - Rotation.X * TZ,
                Translation.Z + Z + Rotation.W * TZ + Rotation.X * TY - Rotation.Y * TX + 18.0 * Size, Index * 2.4, Size));
        }
    }

    Lights->ClearInstances();

    if (!Bulbs.empty())
        Lights->AddInstances(TArray<FTransform>(Bulbs.data(), (int32)Bulbs.size(), (int32)Bulbs.size()), false, true, false);
}

static bool IsOwnerGone(UActorComponent* Component)
{
    auto Owner = Component->GetOwner();

    return !Owner || Owner->bHidden || Owner->bActorIsBeingDestroyed;
}

static bool IsBushVisible(USceneComponent* Component)
{
    return Component->bVisible && !Component->bHiddenInGame && !IsOwnerGone(Component);
}

static void TakeLightsOff(int32 Bush)
{
    for (auto Key : LitBushes[Bush].Cells)
    {
        auto& Cell = LightCells[Key];

        std::erase_if(Cell.Places, [&](const FBushPlace& Place) { return Place.Bush == Bush; });
        Cell.UpdateAt = 1; // right away
    }

    LitBushes[Bush] = {};
}

// Returns how many bushes got lights.
static int32 PutLightsOn(UStaticMeshComponent* Component)
{
    auto Model = Component->StaticMesh;
    auto Shape = GetBushShape(Model);

    if (!Shape || bLightsFailed)
        return 0;

    auto Many = Is<UInstancedStaticMeshComponent>(Component) ? (UInstancedStaticMeshComponent*)Component : nullptr;
    const int32 Count = Many ? Many->GetInstanceCount() : -1;

    if (auto Known = LitBushOf.find(Component); Known != LitBushOf.end())
    {
        auto& Bush = LitBushes[Known->second];

        if (Bush.Component.Get() == Component && Bush.Model.Get() == Model && Bush.Count == Count)
            return 0;

        TakeLightsOff(Known->second);
        LitBushOf.erase(Known);
    }

    if (IsOwnerGone(Component))
        return 0;

    const int32 Id = (int32)LitBushes.size();
    int32 Placed = 0;

    LitBushes.push_back({ Component, Model, Count, IsBushVisible(Component) });
    LitBushOf[Component] = Id;

    for (int32 Index = 0; Index < (Many ? (std::min)(Count, 4000) : 1); Index++)
    {
        FTransform Place{};

        if (Many)
            Many->GetInstanceTransform(Index, &Place, true);
        else
            Place = Component->K2_GetComponentToWorld();

        if (fabs(Place.Scale3D.X) < 0.05 || fabs(Place.Scale3D.Z) < 0.05)
            continue;

        const int64 Key = ((int64)floor(Place.Translation.X / LightCellSize) << 32) ^ (uint32)(int32)floor(Place.Translation.Y / LightCellSize);
        auto& Cell = LightCells[Key];
        auto& Cells = LitBushes[Id].Cells;

        Cell.Places.push_back({ Id, Shape, Place });

        if (std::ranges::find(Cells, Key) == Cells.end())
            Cells.push_back(Key);

        if (!Cell.UpdateAt)
            Cell.UpdateAt = GetTickCount64() + 500; // the ones next to it are usually found right after

        Placed++;
    }

    return Placed;
}

static void TickBushLights(UWorld* World)
{
    // Bushes that were broken or are not loaded any more.
    for (int32 Looked = 0; Looked < 24 && !LitBushes.empty(); Looked++)
    {
        NextLitBush = (NextLitBush + 1) % LitBushes.size();

        auto& Bush = LitBushes[NextLitBush];

        if (Bush.Cells.empty())
            continue;

        auto Component = Bush.Component.As<USceneComponent>();

        if (!Component || (Bush.bVisible && !IsBushVisible(Component)))
            TakeLightsOff((int32)NextLitBush);
    }

    const uint64 Now = GetTickCount64();

    for (auto& [Key, Cell] : LightCells)
    {
        if (!Cell.UpdateAt || Now < Cell.UpdateAt || bLightsFailed)
            continue;

        UpdateLights(Cell, World);
        break; // one each frame is enough
    }
}

static void ClearBushLights(bool bMapIsThere)
{
    if (auto Holder = bMapIsThere ? LightHolder.As<AActor>() : nullptr)
        Holder->K2_DestroyActor();

    LightHolder = nullptr;
    LitBushes.clear();
    LitBushOf.clear();
    LightCells.clear();
    NextLitBush = 0;
    bLightsFailed = false;
}

// ---------------------------------------------------------------------------------------------------------------
// on and off

// After the match everything on the map is gone, so only what stays loaded has to be put back.
// Battle Royale mixes this much of its green into all grass, on the ground and on it. The brightness makes up for the green that is gone.
static struct { const wchar_t* Name; float Snowy; float Original; } GrassSettings[] = { { L"ClydeGrassSaturation", 1.f, 0.f }, { L"ClydeGrassBrighten", 2.2f, 0.f } };
static bool bGrassChanged = false;

static UMaterialParameterCollection* GetGrassSettings()
{
    return (UMaterialParameterCollection*)StaticFindObject(L"/Clyde/Athena/Environments/Landscape/MPC/MPC_Landscape.MPC_Landscape", UMaterialParameterCollection::StaticClass());
}

static void SetGrassSettings(UWorld* World, bool bSnowy)
{
    auto Settings = GetGrassSettings();

    if (!Settings || (!bSnowy && !bGrassChanged))
        return;

    for (auto& Setting : GrassSettings)
    {
        const float Current = UKismetMaterialLibrary::GetScalarParameterValue(World, Settings, FName(Setting.Name));

        if (bSnowy && !bGrassChanged)
            Setting.Original = Current;

        if (const float Wanted = bSnowy ? Setting.Snowy : Setting.Original; Current != Wanted)
        {
            Log("snow: %ls was %.3f, is %.3f now", Setting.Name, Current, Wanted);
            UKismetMaterialLibrary::SetScalarParameterValue(World, Settings, FName(Setting.Name), Wanted);
        }
    }

    bGrassChanged = bSnowy;
}

static FWeak SnowLight;

// White snow has the color of the light on it: a little blue on a Battle Royale day, dark purple in the evening and deep blue at night.
// This makes the picture brighter and takes that color out.
static void TickSnowLight(UWorld* World)
{
    static constexpr float Lights[][5] = // saturation, red, green, blue, brightness
    {
        { 0.80f, 1.10f, 1.00f, 0.95f, 1.35f }, // 9:00 to 15:00
        { 0.65f, 0.95f, 1.15f, 1.03f, 1.80f }, // 6:00 and 18:00
        { 0.60f, 1.40f, 1.17f, 1.00f, 1.80f }, // 21:00 to 3:00
    };

    static float Evening = 0.f; // where in that list it is
    static int LastHour = -1;

    if (!GetGrassSettings())
        return; // not on Battle Royale

    const int Hour = TimeOfDay;
    const float Wanted = Hour < 0 ? Evening : (std::clamp)((std::abs(Hour - 12) - 3) / 3.f, 0.f, 2.f);
    auto Light = SnowLight.As<UPostProcessComponent>();

    if (!Light)
    {
        auto Holder = GetLightHolder(World);
        Light = Holder ? (UPostProcessComponent*)Holder->AddComponentByClass(UPostProcessComponent::StaticClass(), true, MakePlace(0.0, 0.0, 0.0), true) : nullptr;

        if (!Light)
            return;

        Light->Priority = 1.f; // over the time of day, under the storm and the like
        Light->bUnbound = true;
        Light->Settings.bOverride_ColorGain = true;
        Light->Settings.bOverride_ColorSaturation = true;
        Holder->FinishAddComponent(Light, true, MakePlace(0.0, 0.0, 0.0)); // only now, the game sorts by priority when it is added
        SnowLight = Light;
        Evening = Wanted;
        LastHour = -1;
    }

    Evening += (std::clamp)(Wanted - Evening, -0.02f, 0.02f); // four times a second, so it is never seen changing

    const int32 Before = Evening < 1.f ? 0 : 1;

    auto Mix = [&](int32 Column) { return (double)std::lerp(Lights[Before][Column], Lights[Before + 1][Column], Evening - Before); };

    Light->Settings.ColorSaturation = FVector4{ Mix(0), Mix(0), Mix(0), 1.0 };
    Light->Settings.ColorGain = FVector4{ Mix(1), Mix(2), Mix(3), Mix(4) };

    if (Hour != LastHour)
    {
        LastHour = Hour;
        Log("snow: the light is made for %d:00 now, %.2f of 2 towards night", Hour, Wanted);
    }
}

static void ClearSnow(UWorld* World, bool bMapIsThere)
{
    if (auto Light = SnowLight.As<UPostProcessComponent>(); Light && bMapIsThere)
        Light->bEnabled = false;

    SnowLight = {};

    // These belong to the world, a new one starts with the game's own.
    if (bMapIsThere)
        SetGrassSettings(World, false);

    bGrassChanged = false;
    FarModels.clear();

    if (bMapIsThere)
    {
        for (auto& Weak : SnowyLandscapes)
        {
            if (auto Component = Weak.As<UPrimitiveComponent>())
                ClearLandscape(Component);
        }

        for (auto& Picture : FarPictures)
        {
            auto Material = Picture.Material.As<UMaterialInstanceDynamic>();

            if (auto Original = Picture.Original.As<UTexture>(); Material && Original)
                Material->SetTextureParameterValue(FName(L"DiffuseTexture"), Original);
        }

        // Backwards, so a mesh that was changed twice ends up with its first material.
        for (auto Mesh = SnowyMeshes.rbegin(); Mesh != SnowyMeshes.rend(); ++Mesh)
        {
            if (auto Component = Mesh->Component.As<UPrimitiveComponent>())
                Component->SetMaterial(Mesh->Index, Mesh->Original.As<UMaterialInterface>());
        }
    }

    if (!SnowyLandscapes.empty() || !SnowyMeshes.empty())
        Log("snow: cleared %d ground tiles, %d single materials and %d maps", (int32)SnowyLandscapes.size(), (int32)SnowyMeshes.size(), (int32)SnowyMaps.size());

    FarPictures.clear();
    SnowyPictures.clear();
    ClearBushLights(bMapIsThere);
    ClearGrass(bMapIsThere ? World : nullptr);
    ClearFarGround();
    ClearModels();
    ClearBuiltInTextures();
    ClearMaps(); // the map screen can outlive the match
    SnowyLandscapes.clear();
    SnowyMeshes.clear();
    SnowAnswers.clear();
    CheckedMeshes.clear();
    ReleaseKeptForSnow();
}

static float GetSnowAmount(UWorld* World)
{
    // Looked up every time, the game loads and unloads this class.
    auto Class = (UClass*)StaticFindObject(L"/Game/Athena/Apollo/Environments/Blueprints/CalendarEvents/BP_ApolloSnowSetup.BP_ApolloSnowSetup_C", UClass::StaticClass());
    auto Actor = Class ? UGameplayStatics::GetActorOfClass(World, Class) : nullptr;

    if (!Actor)
        return 0.f;

    const FName Name(L"SnowAmount");

    // the game scrambles the first link and the offset, like in the server's Shared.h
    auto Link = (uint64)Class->ChildProperties;

    for (auto Field = Link ? (FField*)~_rotr64(Link ^ 0xAC0E7F64ull, 0x10) : nullptr; Field; Field = Field->GetNext())
    {
        if (Field->Name == Name)
            return (float)*(double*)((uint8*)Actor + (((FProperty*)Field)->Offset ^ 0xE026103B));
    }

    return 0.f;
}

void TickSnow()
{
    struct FCounts
    {
        int32 Tiles, Meshes, Maps, Models, Grass, Bushes;
    };

    static uint64 NextLook = 0;
    static UWorld* SnowWorld = nullptr;
    static bool bSnow = false;
    static int32 NextObject = 0;
    static FCounts Counts{};
    static bool bNewTiles = false, bNewGrass = false; // since the last round
    static uint64 LastSnow = 0;
    static uint64 BusyUntil = 0;
    static uint64 NextReport = 0;

    const uint64 Now = GetTickCount64();
    auto World = UWorld::GetWorld();

    if (!World || !World->OwningGameInstance)
        return;

    if (World != SnowWorld)
    {
        SnowWorld = World;
        ClearSnow(World, false);
        bSnow = false;
        NextLook = 0;
    }

    if (Now >= NextLook)
    {
        NextLook = Now + 250;

        const float Amount = GetSnowAmount(World);

        if (Amount > 0.05f)
            LastSnow = Now;

        // The winter actor drops to nothing for a moment when somebody joins, that is not the end of the snow.
        if (const bool bWanted = Amount > 0.05f || (bSnow && Now - LastSnow < 4000); bWanted != bSnow)
        {
            bSnow = bWanted;
            NextObject = 0;
            Counts = {};
            bNewTiles = bNewGrass = false;
            Log("snow: %s, amount %.2f", bSnow ? "on" : "off", Amount);

            if (!bSnow)
                ClearSnow(World, true);

            BusyUntil = Now + 10000;
            NextReport = 0;
        }

        if (bSnow)
        {
            FindMapMaterials(World);
            SetGrassSettings(World, true);
            TickSnowLight(World);
        }
    }

    if (!bSnow)
        return;

    TickBushLights(World);

    TickFarModels(World);

    static const int64 Frequency = [] { LARGE_INTEGER Value; QueryPerformanceFrequency(&Value); return Value.QuadPart; }();

    auto GetTime = [] { LARGE_INTEGER Value; QueryPerformanceCounter(&Value); return Value.QuadPart; };

    // The map streams in around the player, so this keeps going round, a part of all objects every frame. While there is a lot to
    // paint it may take 2 ms of a frame, after that no more than a third of a millisecond.
    const int32 NumObjects = UObject::GObjects->Num();
    const int64 StopAt = GetTime() + (Now < BusyUntil ? Frequency / 500 : Frequency / 3000);

    // An object the garbage collector is about to delete has this mark, but only if living ones do not have it too.
    constexpr int32 Unreachable = 1 << 28;
    auto WorldItem = UObject::GObjects->GetItemByIndex(World->GetIndex());
    const int32 DyingMark = WorldItem && !(WorldItem->GetFlags() & Unreachable) ? Unreachable : 0;

    for (int32 Looked = 0; NextObject < NumObjects;)
    {
        if ((++Looked & 63) == 0 && GetTime() >= StopAt)
            return;

        const int32 Index = NextObject++; // first, so an object that crashes this is not tried again right away
        auto Item = UObject::GObjects->GetItemByIndex(Index);
        auto Object = Item && !(Item->GetFlags() & DyingMark) ? Item->GetObject() : nullptr;

        if (!Object || !IsLoaded(Object))
            continue;

        if (Is<UMaterialInstanceDynamic>(Object))
            Counts.Maps += SnowOnMapMaterial((UMaterialInstanceDynamic*)Object);
        else if (Is<UImage>(Object))
            Counts.Maps += SnowOnMapImage((UImage*)Object);
        else if (Is<UStaticMesh>(Object))
            Counts.Models += SnowOnModel((UStaticMesh*)Object, World);
        else if (Is<ULandscapeGrassType>(Object))
        {
            const int32 Changed = SnowOnGrassType((ULandscapeGrassType*)Object, World);

            Counts.Grass += Changed;
            bNewGrass |= Changed > 0;
        }
        else if (Is<UPrimitiveComponent>(Object) || Is<URuntimeVirtualTextureComponent>(Object))
        {
            const bool bLandscape = Is<ULandscapeComponent>(Object) || Is<ULandscapeNaniteComponent>(Object);
            const bool bMesh = !bLandscape && Is<UStaticMeshComponent>(Object);

            if ((!bLandscape && !bMesh && !Is<URuntimeVirtualTextureComponent>(Object)) || GetWorldOf(Object) != World)
                continue;

            if (bLandscape)
            {
                if (SnowOnLandscape((UPrimitiveComponent*)Object, World))
                {
                    SnowyLandscapes.push_back(Object);
                    Counts.Tiles++;
                    bNewTiles = true;
                }
            }
            else if (!bMesh)
                SnowOnFarGround((URuntimeVirtualTextureComponent*)Object);
            else
            {
                auto& Checked = CheckedMeshes[Index];

                if (Checked.Component.Get() == Object && Now < Checked.CheckAgain)
                    continue;

                // The game puts the old material back on some of them, so they are looked at again now and then.
                Checked = { Object, Now + 60000 };
                Counts.Meshes += SnowOnMesh((UStaticMeshComponent*)Object, World);
                Counts.Bushes += PutLightsOn((UStaticMeshComponent*)Object);
                Looked |= 63; // painting takes longer than looking, so the clock is read again right after it
            }
        }
    }

    NextObject = 0;

    // What was painted before the last piece of ground had its snow is painted again.
    if (std::exchange(bNewTiles, false))
    {
        for (auto& Far : FarGrounds)
        {
            if (auto Component = Far.Component.As<USceneComponent>())
                Redraw(Component);
        }
    }

    if (std::exchange(bNewGrass, false))
        FlushGrass(World); // what has grown already is still green

    if ((Counts.Tiles || Counts.Meshes || Counts.Maps || Counts.Models || Counts.Grass || Counts.Bushes) && Now >= NextReport)
    {
        NextReport = Now + 30000;
        Log("snow: on %d ground tiles, %d kinds of growing grass, %d models, %d single trees, bushes and cliffs, and %d maps. %d bushes got Christmas lights",
            Counts.Tiles, Counts.Grass, Counts.Models, Counts.Meshes, Counts.Maps, Counts.Bushes);
        Counts = {};
    }
}
