#pragma once

inline bool bReload = false;
inline std::wstring ReloadPlaylist = L"/BlastBerry/Playlists/Playlist_PunchBerryDuo.Playlist_PunchBerryDuo"; // Oasis
inline std::wstring VenturePlaylist = L"/BlastBerry/Playlists/Playlist_BlastBerryDuo.Playlist_BlastBerryDuo"; // Venture (also Reload)
inline std::wstring DefaultPlaylist = L"/BRPlaylists/Athena/Playlists/Playlist_DefaultDuo.Playlist_DefaultDuo";
inline std::wstring Playlist = bReload ? ReloadPlaylist : DefaultPlaylist; // set again by the startup prompt (LaunchWindows.cpp)
inline bool bInit = false;
inline bool bReady = false;
inline bool bEnableZones = true;
inline bool bForceRespawns = false;
inline bool bStormRespawns = false;
inline bool bLateGame = false;
inline int LateGameZone = 3;
inline bool bLateGameLongZone = true;
inline bool bLateGameMovingBus = true;
inline std::vector<std::pair<std::wstring, int>> LateGameLoadout;
inline bool bRecordReplays = true;
// How often destroyed objects (projectiles, pickups, builds, bots...) are freed from memory, in seconds.
// 0 = never (didy's old behaviour: RAM keeps climbing all match). Change in-game with 'cheat gc <seconds>'.
inline int GarbageCollectionSeconds = 60;
// Game-feature plugins switched on in every playlist, so their items work everywhere (not just the playlists
// that normally load them). HopscotchWeaponsGameplay = mini crash pad (AppleSunSmall). Add more with 'cheat feature'.
inline std::vector<std::wstring> ExtraGameFeaturePlugins = { L"HopscotchWeaponsGameplay", L"VictoryCrownsGameplay" };
// Season 7 snow ('cheat snow'). Players need the current Remix Console.dll to see it on the ground.
inline bool bSnow = true;
inline float SnowAmount = 1.f; // 0 to 1
inline bool bSnowfall = true;
inline bool bPlayerBots = true;
// Debugging: most bots a Battle Royale match spawns (-1 = normal amount). Reload is not affected.
inline int DebugMaxBotsBR = 100;
inline bool bCrownEveryone = true;
// Chance (percent) for each bot to carry a crown once it drops in from the bus ('cheat botcrowns <percent>')
inline float BotCrownChance = 5.f;
inline std::wstring BackendUrl;
inline std::wstring ClientId;
inline std::wstring ClientSecret;
