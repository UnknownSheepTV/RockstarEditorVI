# Rockstar Editor VI: Studio and Objects tabs

Adds an **Objects** tab for placing the game's objects, and a **Studio** tab with the game's own Photo Studio: up to five lights per clip, filters and
picture settings, and the lens. A separate DLL: the editor's file is not changed.

**Install:** put `RockstarEditorStudio.dll` in `mods`, next to `RockstarEditor.dll`, and start the game.
**Remove:** delete that file. Projects open as before; the lights and objects are kept in `RockstarEditor\Projects\<project>.studio`.

It only turns on with game version 1.0.2.1 and the exact editor build it was made for. Otherwise it stays off and says
why in `RockstarEditor\RockstarEditorStudio.log`.

**Lights:** drag the dot to move a light, the arrows to move it along one axis, the ring to aim it. *Move Light* flies it
like the camera. *Follows* hangs it on a person, a vehicle or the camera; *Point At* keeps it aimed at one. Guides, lamp
and grid never show in an export.

**Dark scenes:** *World Light* takes away the sky, sun, buildings, signs and glow, *Street Lights* the lamp posts, *Vehicle Lights*
headlights and the rest. With all three at 0 only your own lights are left. Lit windows go out below 0.25.

**Police Lights:** the flashing lights of police, ambulances and fire engines. Clips don't record whether they were on, so *Auto*
turns them on for those that drive in the clip. *On* is all of them, parked ones too, and *Off* none. Without the siren's sound.

**Objects:** the *Objects* tab puts the game's own objects into a clip, up to 100. On *Place*, pick a category or search; the
one you are on is shown at the middle of the picture, Enter puts it there. *Same as in View* takes the kind of object you
are looking at. On *Edit*, drag the dot, arrows and rings, or use *Move Object* and the rows: place, turn, size, opacity,
what it follows (a person, their hand or head, a vehicle, the camera) and when it appears. *Sets* keeps groups of objects in
`RockstarEditor\Object Sets` for other clips and projects. They stand still and nothing bumps into them: the recording has
already happened. "No room in the game" means a clip is too busy for more objects.

**Weapons:** a weapon you held in the recording but do not own now is shown as the real thing with its parts, not as a grey
stand-in. Your own inventory is not touched. Weapons people hold are fixed to the hand, with the grip worked out from the
recording, instead of following a path beside it.

**Credits:** thanks to [darkhanz](https://github.com/darkhanz) for contributing. Everything else is in THIRD_PARTY.md. GPL-3.0.

**Build:** in this folder, `cmake -B build -A x64 && cmake --build build --config Release`, then run `selftest`.
