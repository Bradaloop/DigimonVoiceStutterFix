# Digimon Voice Stutter Fix
Ever noticed stuttering when advancing dialogue in the PC version of **Digimon Story Cyber Sleuth: Complete Edition**?

[These](https://steamcommunity.com/app/1042550/discussions/0/3193615072211340645/?l=latam) [people](https://www.reddit.com/r/CyberSleuth/comments/189injy/stutter_when_audio_plays/) [have](https://www.resetera.com/threads/digimon-story-cyber-sleuth-technical-woes-on-pc-i-cannot-get-this-game-to-play-nice.671752/), and so have I.

This is a DSCSModLoader plugin that addresses this. It's primarily aimed at stuttering during voiced dialogue, but may also reduce some other instances.

The plugin works by shortening certain render-thread Sleep calls (1–50 ms) from configured call sites to 0 ms, reducing short waits that can stack up during voiced dialogue.

Tested with Steam build **23932740 (English)**. Other game builds may require different call-site offsets.

# Installation
Install [DSCSModLoader](https://github.com/SydMontague/DSCSModLoader), following [its installation instructions](https://github.com/SydMontague/DSCSModLoader#installation).

## Prebuilt release

Download the [latest release](https://github.com/Bradaloop/DigimonVoiceStutterFix/releases) and extract the archive into the game's installation directory.

## Build from source
Follow the [build instructions](#building) and copy `build\Release\DigimonVoiceStutterFix.dll` into the `resources\plugins` directory in the game installation.

# Configuration
Configuration is optional. The plugin is enabled by default.

To change the defaults, create `resources\DigimonVoiceStutterFix.ini`:

Example file:
```ini
[DigimonVoiceStutterFix]
Enabled=1
Sites=40678,408DC,80495
```

- `Enabled` – set to `0` to disable the plugin
- `Sites` – up to 16 hexadecimal offsets of `Sleep` return addresses (the instruction after the `CALL`) in the game executable, replacing the default list

# Troubleshooting
If stuttering persists, check that the `Sites` offsets match your game build using [DebugView](https://learn.microsoft.com/en-us/sysinternals/downloads/debugview).

# Building
Requires Visual Studio 2022 with **Desktop development with C++**, CMake 3.21 or newer, and Git on your `PATH`. The first configure needs an internet connection to download the required DSCSModLoader headers.

In Developer PowerShell for VS 2022, from the project folder:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

The DLL is written to `build\Release`. To install your locally built version, copy `DigimonVoiceStutterFix.dll` into the `resources\plugins` directory in the game installation.
