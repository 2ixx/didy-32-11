#include "pch.h"
#include "ModShared.h"

// One window for all mods: adds a "Mods" tab with the options of the car jump mod and the auras to the console's own window, and keeps
// the car jump mod's window closed. Neither has source, so their functions and settings are used by address. The addresses fit the
// two files in Embedded\ only, a new version of either needs them looked up again (InstallModsTab checks two texts and refuses).

static uint8* Console = nullptr;
static uint8* CarMod = nullptr;

template <typename T>
static T& At(uint8* Module, uint32 Offset)
{
    return *(T*)(Module + Offset);
}

template <typename Ret = void, typename... Args>
static Ret Call(uint8* Module, uint32 Offset, Args... Arguments)
{
    return ((Ret(*)(Args...))(Module + Offset))(Arguments...);
}

// ---------------------------------------------------------------------------------------------------------------
// the console's drawing functions (Dear ImGui and its own look on top of it)

struct FVec2
{
    float X, Y;
};

struct FVec4
{
    float X, Y, Z, W;
};

static float ItemWidth = 1.f;

static void BeginSection(const char* Title)
{
    Call(Console, 0x138F40, Title);
    Call(Console, 0x126490);
}

static void EndSection()
{
    Call(Console, 0x140C4, 3);     // PopStyleVar
    Call(Console, 0x3AF30, 10.f); // Unindent
}

static void Hint(const char* Text)
{
    FVec4 Gray{ 0.353f, 0.388f, 0.478f, 1.f }; // the console's own color for these

    Call(Console, 0xC3A1, 0, &Gray); // PushStyleColor
    ((void (*)(const char*, ...))(Console + 0x27ED))("%s", Text); // TextWrapped
    Call(Console, 0x3C3A8, 1); // PopStyleColor
}

static bool Toggle(const char* Label, bool& Value)
{
    return Call<bool>(Console, 0x1C049, Label, &Value);
}

static bool Slider(const char* Label, const char* Id, int& Value, int Min, int Max, const char* Format)
{
    Call(Console, 0x2EED8, Label, (const char*)nullptr); // TextUnformatted
    Call(Console, 0x12602, ItemWidth); // SetNextItemWidth
    return Call<bool>(Console, 0x18214, Id, &Value, Min, Max, Format, 0x600); // SliderInt with the flags the console uses
}

static bool Combo(const char* Label, const char* Id, int& Value, const char* const* Items, int Count)
{
    Call(Console, 0x2EED8, Label, (const char*)nullptr);
    Call(Console, 0x12602, ItemWidth);
    return Call<bool>(Console, 0x45011, Id, &Value, Items, Count, -1);
}

static bool Button(const char* Label)
{
    FVec2 Size{ ItemWidth, 0.f };
    return Call<bool>(Console, 0x6203, Label, &Size);
}

// ---------------------------------------------------------------------------------------------------------------
// the car jump mod's settings

static void SaveCarMod()
{
    Call(CarMod, 0x9A50);
}

static void CarToggle(const char* Label, uint32 Offset)
{
    bool bValue = At<volatile bool>(CarMod, Offset);

    if (Toggle(Label, bValue))
    {
        At<volatile bool>(CarMod, Offset) = bValue;
        SaveCarMod();
    }
}

static bool CarSlider(const char* Label, const char* Id, uint32 Offset, int Min, int Max, const char* Format)
{
    int Value = At<volatile int>(CarMod, Offset);

    if (!Slider(Label, Id, Value, Min, Max, Format))
        return false;

    At<volatile int>(CarMod, Offset) = Value;
    SaveCarMod();
    return true;
}

// Slot: what the car mod calls this key, it takes the next key or controller button that is pressed and saves it itself
static void CarKey(const char* Label, int Slot, uint32 Offset)
{
    auto& Waiting = At<volatile long>(CarMod, 0x9AED4);

    if (Waiting == Slot)
    {
        Button("Press any key...  (Esc to cancel)");
        return;
    }

    char Text[96];
    snprintf(Text, sizeof(Text), "%s [%s]", Label, Call<const char*>(CarMod, 0xBD10, At<volatile int>(CarMod, Offset)));

    if (Button(Text))
        Waiting = Slot;
}

static void DrawCarMod()
{
    BeginSection("Sprint Launch");
    CarToggle("Sprint Launch", 0x9A374);
    Hint("Press your sprint key the set number of times within the time below, then jump within that time too, and you get launched straight up.");
    CarKey("Sprint Key", 2, 0x9A378);
    CarKey("Jump Key", 3, 0x9A36C);
    CarSlider("Sprint Presses", "##presses", 0x9A370, 1, 10, "%d");
    CarSlider("Time Window", "##window", 0x9A364, 250, 5000, "%d ms");
    EndSection();

    BeginSection("Snoop Car Hydraulics");
    CarToggle("Hydraulics Launch", 0x8E4E0);
    Hint("Every press boosts your Snoop car. More presses in the last second give more height. Works in the air too.");
    CarKey("Hydraulics Key", 1, 0x9A37C);

    if (CarSlider("Sound Volume", "##hydraulicsvolume", 0x8E4DC, 0, 100, "%d%%") && At<volatile bool>(CarMod, 0x9B1C8)) // its sound is set up
    {
        auto Voice = At<void*>(CarMod, 0x9B1B0);
        (*(long(***)(void*, float, uint32))Voice)[12](Voice, At<int>(CarMod, 0x8E4DC) / 100.f, 0); // IXAudio2Voice::SetVolume
    }

    EndSection();

    BeginSection("Victory and Damage");
    CarToggle("Instant Win Lines", 0x8E4D8);
    CarToggle("Legacy Damage Numbers", 0x8E4D0);
    EndSection();
}

static void DrawTimeOfDay()
{
    BeginSection("Time Of Day");

    if (int Hour = TimeOfDay; Hour < 0)
        Hint("Join a match to change the time.");
    else if (Slider("Time", "##timeofday", Hour, 0, 23, "%d:00"))
        TimeOfDay = WantedTime = Hour;

    Hint("Changes it for everyone in the match.");
    EndSection();
}

static void DrawAuras()
{
    BeginSection("Festival Auras");

    int Aura = 0;

    for (int i = 0; i < AuraCount; i++)
        if (!_stricmp(AuraNames[i], Settings.Aura.c_str()))
            Aura = i;

    if (Combo("Aura", "##aura", Aura, AuraNames, AuraCount))
        PickedAura = Aura;

    int Seconds = (int)Settings.Seconds;
    bool bChanged = Slider("Aura Time", "##auraseconds", Seconds, 1, 30, "%d s");

    if (bChanged)
        Settings.Seconds = (float)Seconds;

    bChanged |= Toggle("Only On The Winning Kill", Settings.bWinningKillOnly);
    bChanged |= Toggle("Auras For Everyone's Kills", Settings.bEveryone);
    bChanged |= Toggle("Hide Siphon Effect", Settings.bHideSiphonEffect);
    bChanged |= Toggle("Hide Own Map Icon", Settings.bHideOwnMapIcon);

    if (bChanged)
        bSaveSettings = true;

    Hint("F6 = next aura, F10 = show your aura.");
    EndSection();
}

// ---------------------------------------------------------------------------------------------------------------
// hooks

constexpr int ModsTab = 4; // the console's own tabs are 0 to 3, it draws nothing for any other

static bool (*TabOG)(const char*, int, float) = nullptr;
static void (*EndChildOG)() = nullptr;
static int (*KeyPressesOG)(int, int*) = nullptr;

static bool TabHook(const char* Label, int Index, float Height)
{
    const bool bClicked = TabOG(Label, Index, Height);

    if (Index == ModsTab - 1)
    {
        FVec2 Position{ 0.f, ModsTab * Height + 12.f }; // the console places its own the same way
        Call(Console, 0x19FBF, &Position); // SetCursorPos
        TabOG("Mods", ModsTab, Height);
    }

    return bClicked;
}

static void EndChildHook()
{
    // the end of the console's page area, every other panel ends through here too
    if (_ReturnAddress() == Console + 0x12F948 && At<volatile int>(Console, 0xEAD608) == ModsTab)
    {
        FVec2 Available;
        Call<FVec2*>(Console, 0x15C7B, &Available); // GetContentRegionAvail
        ItemWidth = (std::max)(1.f, Available.X - 32.f); // the indent, and the same gap on the right as the other tabs

        if (At<volatile bool>(CarMod, 0x9B1A0))
            Hint("The car mod was unloaded with F7. Restart the game to get it back.");
        else
            DrawCarMod();

        DrawTimeOfDay();
        DrawAuras();
    }

    EndChildOG();
}

// how often a key of the car mod was pressed since the last frame, State tells which of its keys it is
static int KeyPressesHook(int Key, int* State)
{
    const int Presses = KeyPressesOG(Key, State);
    const bool bMenuKey = (uint8*)State == CarMod + 0x9AD60;
    const bool bJoinKey = (uint8*)State == CarMod + 0x9AD70; // the console has the same one

    return bMenuKey || bJoinKey || At<volatile bool>(Console, 0xEAD604) /* its window is open */ ? 0 : Presses;
}

static bool Hook(void* Target, void* Detour, void** Original)
{
    return MH_CreateHook(Target, Detour, Original) == MH_OK && MH_EnableHook(Target) == MH_OK;
}

void InstallModsTab(HMODULE ConsoleModule, HMODULE CarModule)
{
    Console = (uint8*)ConsoleModule;
    CarMod = (uint8*)CarModule;

    if (strcmp((char*)Console + 0xBAE4B0, "##content") || strcmp((char*)CarMod + 0x7B898, "Sprint Presses"))
    {
        Log("Mods tab: other version of the console or the car jump mod, they keep their own windows");
        return;
    }

    // F7 would free the car mod's memory, which the tab still reads
    HMODULE Pinned;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)CarMod, &Pinned);

    // the car mod's own window goes last, so it is still there if the tab couldn't be added
    const bool bOk = Hook(Console + 0x15F5A0, EndChildHook, (void**)&EndChildOG) && Hook(Console + 0x139150, TabHook, (void**)&TabOG)
        && Hook(CarMod + 0xC1E0, KeyPressesHook, (void**)&KeyPressesOG);

    Log("Mods tab %s", bOk ? "added to the console" : "couldn't be added");
}
