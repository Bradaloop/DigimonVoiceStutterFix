# DigimonVoiceStutterFix
A DSCSModLoader plugin that targets stutters associated with voiced dialogue in Digimon Story Cyber Sleuth: Complete Edition on PC.

Works by shortening render-thread `Sleep` calls of 1-50 ms made from configured call sites to 0 ms. All other calls pass through unchanged.

Tested with Steam build 23932740 (English). Other builds may need different `Sites` offsets.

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