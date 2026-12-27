#include "pch.h"
#include "ModShared.h"
#include <fstream>

// The console and the car jump mod only exist as finished DLLs, so they travel inside this one. Windows can only load a DLL from a
// file, so each is written to %LOCALAPPDATA%\Remix Console first.

static bool HasContent(const std::wstring& Path, const char* Data, size_t Size)
{
    std::ifstream File(Path, std::ios::binary);
    std::vector<char> Current(Size + 1); // one more, so a longer file is noticed

    File.read(Current.data(), Current.size());
    return (size_t)File.gcount() == Size && !memcmp(Current.data(), Data, Size);
}

bool LoadBundledMod(int Id, const wchar_t* FileName)
{
    auto Module = (HMODULE)&__ImageBase;
    auto Resource = FindResourceW(Module, MAKEINTRESOURCEW(Id), MAKEINTRESOURCEW(10)); // RCDATA
    auto Loaded = Resource ? LoadResource(Module, Resource) : nullptr;
    auto Data = Loaded ? (const char*)LockResource(Loaded) : nullptr;
    const size_t Size = Resource ? SizeofResource(Module, Resource) : 0;

    wchar_t Folder[MAX_PATH] = {};
    const DWORD Length = GetEnvironmentVariableW(L"LOCALAPPDATA", Folder, MAX_PATH);

    if (!Data || !Length || Length >= MAX_PATH)
    {
        Log("%ls: %s", FileName, Data ? "no LOCALAPPDATA folder" : "not inside this DLL");
        return false;
    }

    const auto Directory = std::wstring(Folder) + L"\\Remix Console\\";
    const auto Path = Directory + FileName;

    CreateDirectoryW(Directory.c_str(), nullptr);

    if (!HasContent(Path, Data, Size))
    {
        std::ofstream(Path, std::ios::binary).write(Data, Size);

        // never load half a file, or an old one that another running game keeps locked
        if (!HasContent(Path, Data, Size))
        {
            Log("%ls: couldn't be written, close every other Fortnite and check the free disk space", FileName);
            return false;
        }
    }

    const bool bOk = LoadLibraryW(Path.c_str()) != nullptr;

    Log("%ls: %s (%lu)", FileName, bOk ? "loaded" : "Windows refused to load it", bOk ? 0 : GetLastError());
    return bOk;
}
