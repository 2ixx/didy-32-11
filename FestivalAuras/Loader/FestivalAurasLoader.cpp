// FestivalAurasLoader: for playing without ATLAS Link, loads "Remix Console.dll" (from this exe's folder) into the running Fortnite game.
// The server runs as the same exe, so any Fortnite process that already has the server DLL (Remix-32.11.dll) loaded
// is skipped, as is one that already has the mod.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <cstdio>
#include <string>
#include <vector>

static bool HasModule(DWORD ProcessId, const wchar_t* ModuleName)
{
    HANDLE Snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, ProcessId);

    if (Snapshot == INVALID_HANDLE_VALUE)
        return false;

    MODULEENTRY32W Entry{ sizeof(Entry) };
    bool bFound = false;

    for (BOOL bMore = Module32FirstW(Snapshot, &Entry); bMore; bMore = Module32NextW(Snapshot, &Entry))
    {
        if (_wcsicmp(Entry.szModule, ModuleName) == 0)
        {
            bFound = true;
            break;
        }
    }

    CloseHandle(Snapshot);
    return bFound;
}

static bool LoadInto(DWORD ProcessId, const std::wstring& DllPath)
{
    HANDLE Process = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ, FALSE, ProcessId);

    if (!Process)
    {
        printf("  couldn't open the process (error %lu). Try running this as administrator.\n", GetLastError());
        return false;
    }

    size_t Bytes = (DllPath.size() + 1) * sizeof(wchar_t);
    void* Remote = VirtualAllocEx(Process, nullptr, Bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    bool bOk = false;

    if (Remote && WriteProcessMemory(Process, Remote, DllPath.c_str(), Bytes, nullptr))
    {
        auto LoadLibraryAddress = (LPTHREAD_START_ROUTINE)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW");
        HANDLE Thread = CreateRemoteThread(Process, nullptr, 0, LoadLibraryAddress, Remote, 0, nullptr);

        if (Thread)
        {
            WaitForSingleObject(Thread, 15000);
            DWORD Result = 0;
            GetExitCodeThread(Thread, &Result);
            bOk = Result != 0;
            CloseHandle(Thread);

            if (!bOk)
                printf("  the game refused to load the DLL.\n");
        }
        else
            printf("  couldn't start the loader thread (error %lu).\n", GetLastError());
    }
    else
        printf("  couldn't write to the process (error %lu).\n", GetLastError());

    if (Remote)
        VirtualFreeEx(Process, Remote, 0, MEM_RELEASE);

    CloseHandle(Process);
    return bOk;
}

int wmain()
{
    wchar_t ExePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, ExePath, MAX_PATH);
    std::wstring DllPath = ExePath;
    DllPath.resize(DllPath.find_last_of(L"\\/") + 1);
    DllPath += L"Remix Console.dll";

    if (GetFileAttributesW(DllPath.c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        printf("Remix Console.dll isn't next to this exe.\n");
        system("pause");
        return 1;
    }

    HANDLE Snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W Entry{ sizeof(Entry) };
    std::vector<DWORD> Games;

    for (BOOL bMore = Process32FirstW(Snapshot, &Entry); bMore; bMore = Process32NextW(Snapshot, &Entry))
        if (_wcsicmp(Entry.szExeFile, L"FortniteClient-Win64-Shipping.exe") == 0)
            Games.push_back(Entry.th32ProcessID);

    CloseHandle(Snapshot);

    int Loaded = 0;

    for (auto ProcessId : Games)
    {
        if (HasModule(ProcessId, L"Remix-32.11.dll"))
        {
            printf("Fortnite %lu is the server; skipping.\n", ProcessId);
            continue;
        }

        if (HasModule(ProcessId, L"Remix Console.dll"))
        {
            printf("Fortnite %lu already has Remix Console.\n", ProcessId);
            continue;
        }

        printf("Loading Remix Console into Fortnite %lu...\n", ProcessId);

        if (LoadInto(ProcessId, DllPath))
        {
            printf("  done. Press F10 in game to see your aura, F6 to switch auras.\n");
            Loaded++;
        }
    }

    if (Games.empty())
        printf("Fortnite isn't running. Start the game first, then run this.\n");
    else if (!Loaded)
        printf("Nothing was loaded.\n");

    system("pause");
    return Loaded ? 0 : 1;
}
