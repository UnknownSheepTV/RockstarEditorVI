# Rockstar Editor VI

A standalone Rockstar Editor for GTA VI: record what happens, then film it again with your own cameras and render it to
a video. For the Xbox Series build 1.0.2.1 run by vodka. It changes no game files.

## New in 1.1.1
- **Police lights work:** the flashing lights of police, ambulances and fire engines show in clips and exports. Clips don't
  record whether they were on, so they are on for those that drive in the clip. *Police Lights* on the Studio tab changes it.
- **Headlights, tail lights and cabin lights** are no longer dark in some game sessions.

## New in 1.1.0
An add-on with two new tabs for the clip editor. **It needs the extended editor by DominoGTA** ("Remastered by" at the bottom
of its menu), which is not included, and does not work with the `RockstarEditor.dll` from 1.0.0.

- **Studio:** up to five lights from the game's own Photo Studio, filters, exposure and lens. The world, street lights and
  vehicle lights can be dimmed separately, down to pitch black.
- **Objects:** place up to 100 of the game's objects in a clip, from a searchable list of 4,773. Move, turn, resize and fade
  them, attach them to people, vehicles or the camera, and save them as sets.
- **Weapons:** shown as the real weapon with its attachments, and held in the hand instead of floating beside it.

[Download 1.1.1](https://github.com/UnknownSheepTV/RockstarEditorVI/releases/tag/v1.1.1) · [How it works](studio/README.md)

## Install
| Download | What it is | Works with |
|---|---|---|
| [1.0.0](https://github.com/UnknownSheepTV/RockstarEditorVI/releases/tag/v1.0.0): `RockstarEditor.dll` | the editor itself, **start here** | the game run by vodka |
| [1.1.1](https://github.com/UnknownSheepTV/RockstarEditorVI/releases/tag/v1.1.1): `RockstarEditorStudio.dll` | the Studio and Objects add-on | only the extended editor, not 1.0.0 |

Put `RockstarEditor.dll` in vodka's `mods` folder and start the game. Export needs FFmpeg:
it is found on the PATH, in `C:\Program Files\FFmpeg`, or as `ffmpeg.exe` next to the DLL. To remove the mod, delete the DLL.

Clips, projects, videos, settings and the log are in `mods\RockstarEditor\`.

## Keys
| In the game | |
|---|---|
| F1 | start recording; again to stop and save |
| F2 | open or close the editor |
| F3 | stop without saving |

| In the clip editor | |
|---|---|
| Space | play, pause |
| `,` `.` or mouse wheel | step through time (Shift: bigger steps) |
| M, Del | add a marker, delete the chosen one |
| PgUp PgDn | previous, next marker. Markers can be dragged on the timeline |
| Move Camera in the menu, F, or hold right mouse | free camera: W A S D, Q E, wheel = zoom, Z C X = roll, Shift fast, Alt slow |
| H | hide the menus |
| Ctrl+S, Esc | save the project, go back |

These three keys can be changed in the editor under Settings. vodka itself uses F5 to F8 and F10.

## Making a video
1. F1, play, F1.
2. F2 > Create New Project > Add Clip > Edit Clip.
3. Go to a moment, choose Move Camera, fly where you want it, press Enter, then M to add a marker. Repeat.
4. For each marker choose the blend to the next: None (a cut), Linear, Smooth or Ease In / Out. Also: playback speed, field of
   view, roll, look at, attach to, camera shake, focus distance.
5. Done > Export. Choose format (MP4, MKV, MOV, WebM, AVI, PNG pictures), codec, resolution, frame rate, bitrate or quality,
   and motion blur (samples per frame and shutter angle).

The game is stepped frame by frame during an export, so the video is even however slowly the game runs. More motion blur
samples take proportionally longer. Turn vodka's frame generation off for exports.

## With Menyoo
[Menyoo DX12](https://github.com/joeplenty/menyoo-dx12) can be loaded next to this mod, as `mods\MenyooDX12.dll` with its
`menyooStuff` folder beside it (tested with 4.3.1). Its usual keys F6, F7 and F9 are vodka's too; choose others in
`menyooStuff\menyooConfig.ini` (`open_key`, `waypoint_key`, `detached_cam_hotkey`), for example F4, F12 and Insert.
Vehicles spawned with it and the time set with it before a recording are part of the clip. While the editor is open Menyoo
gets no keys, and its menu, free camera and Object Spooner are turned off.

## Studio and Objects tabs
`RockstarEditorStudio.dll` is an add-on with the game's own Photo Studio (lights, filters, lens) and a tab for placing the
game's objects in a clip. It only works with one exact build of an extended version of this editor, not with the
`RockstarEditor.dll` built from this repository. Source and instructions: [studio](studio/README.md).

## Limits
- The world is recorded, not the game's state: people, their body movement, vehicles, time of day and weather. Not recorded:
  things in hands, loose objects, explosions, particles, damage.
- Body movement is kept for the 24 nearest people, the 100 nearest vehicles are recorded (Vehicles Recorded), and a clip
  ends after 3 minutes (all in Settings).
- A vehicle that was parked when first or last recorded stands there for the rest of the clip too; a moving one goes on
  straight ahead for up to 2.5 seconds, which is a guess. Older clips get this, and even timing, when they are loaded.
- A clip opened after a restart gets newly made people and vehicles: right model, place and movement, but clothes can
  differ. Vehicles keep their paint, parts, number plate and lights. Clips from before that was recorded have none of
  these: get in your car, open the editor and choose Use My Car's Look in the clip's menu.
- When graphics memory is full the game may keep vehicles in low detail. An export waits a few seconds for each one near
  the camera, then goes on; lower texture settings help.
- Keyboard and mouse only in the editor.
- Another game version: the mod checks the game at start and stays off if it does not match.

## Build
CMake and Visual Studio 2022: `cmake -B build -A x64`, `cmake --build build --config Release`. Tests: targets `selftest` and `exportsim`.

## Credits
GPL-3.0, see LICENSE. Built on what these projects worked out: [REPlus](https://github.com/crxhvrd/REPlus) and
[Extended Video Export](https://github.com/ali-alidoust/gta5-extended-video-export) (export design),
[menyoo-dx12](https://github.com/joeplenty/menyoo-dx12) (loading under vodka), Z-ROX in GTA6Lens (engine functions),
[ViceHook](third_party/vicehook) (MIT, (c) 2026 Ethan Aldrich; vehicle parts, natives), ScriptHook VI and Kerosene (creating entities through the scripts' natives), VISE (native names), vodka.
Uses [Dear ImGui](https://github.com/ocornut/imgui) and [MinHook](https://github.com/TsudaKageyu/minhook), and [FFmpeg](https://ffmpeg.org) (installed separately) to write the videos.

Contributors: [darkhanz](https://github.com/darkhanz).

Not affiliated with Rockstar Games or Take-Two. No game files are included.
