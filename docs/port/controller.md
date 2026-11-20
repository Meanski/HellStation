# Controller support

Legacy D2 (1.14d) never had a controller. D2R does, and that's the UX bar: the owner wants a
complete controller system, not a pad that drives a mouse. It's hand-written code in
`Redivivus/port/input/`, platform-neutral, fed by thin adapters: ps2sdk `padman` for the DualShock 2
(`backend/ps2/pad.cpp`) and, for testing on Linux, SDL2 `SDL_GameController` (not written yet) or
scripted pad steps. USB mouse and keyboard stay fully supported alongside it.

**Status (2026-11-20):** step 1 (groundwork) is done: `input/controller.cpp` detects the
context and maps buttons to actions, `overrides/controller_game.cpp` reads the game state, and
`pad` / `context` script steps drive and log it (`tools/port/scripts/controller-probe.txt`).
No context handles its actions yet: the virtual mouse (`input/virtual_mouse.cpp`: sticks move a
cursor, buttons click and send hotkeys; L3+R3 toggles D-pad text entry) still drives every
screen. Next is step 2. The plan was agreed with the owner on 2026-11-20.

## Prior art (research 2026-11-17)

| Project | What it does | Licence | Use |
|-|-|-|-|
| D2R (Blizzard) | Native controller UI: direct stick movement, skill slots on face buttons with a modifier set, radial menus, panel navigation | proprietary | UX reference only; no assets |
| [d2decomped](https://github.com/psi29a/d2decomped) | 1.14d reimplementation with full SDL3 gamepad support: stick walking by direction, soft targeting, d-pad panel hopping, store trading, skill picker, weapon swap, rebindable actions, 7+7 skill slots with an LT layer and a radial assign wheel (PRs #50, #53, #63, #229, #347; `docs/design/controller-plan.md`) | GPL-3.0 | Design reference: read docs and behaviour, **never copy code** |
| [D2Vita](https://github.com/Franckrst/D2Vita) | Original 1.14d via box86 on Vita. Left stick walks, right stick is a free cursor, L is aim-assist (walk-to and attack the best target), R right-click, d-pad belt 1–4, Select radial menu, remappable `controls.txt` | GPL-3.0 | Scheme reference only |
| [DevilutionX](https://github.com/diasurgical/devilutionX) | Diablo 1 port with a mature controller scheme and dead-zone handling | Sustainable Use License | Scheme reference only |

No standalone controller mod for legacy 1.14d turned up. The working implementations are all inside
ports or reimplementations, which matches our approach: we own the message pump, so the pad lives in
the engine rather than outside it.

## Architecture

```
adapter (padman / SDL / script)  ->  PadState {buttons, sticks}
  -> Bindings (input.ini, rebindable)  ->  Actions (Walk, Confirm, Back, Skill1..8, Belt1..8, ...)
  -> Context (read from game state each frame)
       FrontEnd menu | CharSelect | CharCreate | World | Panel(kind) | NpcDialog | TextEntry
  -> that context's handler  ->  game calls or WM_* messages, on the game thread
  -> Overlay (highlight frames, ground glow, button glyphs) drawn into the 8-bit frame before present
```

- **Context detection** reads game state, resolved by **address** through the Ghidra DBs (Mac pairs
  first), never guessed: is a game running, which front-end screen is up, which panels are open,
  is an NPC menu or text box active.
- **Adapters hold no game logic**; game code never sees SDL or ps2sdk types.
- **Deterministic**: everything is delivered at message-pump time on the game thread, so scripts and
  live input (`tools/port/live.sh`) can carry pad steps (`<frame> pad cross+l1 [lx ly rx ry]`, held until the next).
- **The virtual mouse stays** as a fallback (toggle combo) for anything not covered.
- **Overlay**: drawn by hand-written code into the 8-bit frame with the game's palette (nearest
  colours) so it's identical on SDL and GS. The ground glow is an isometric ellipse under the target;
  first version draws over the frame, later possibly in the game's floor pass so units cover it.
- **Settings**: bindings and dead zones in `input.ini` next to the game's ini. Skill-button
  assignments per character in a sidecar file next to the save. **`.d2s` is never touched.**
- Dead zones radial, inner and outer per stick. DualShock 2 analogue mode forced on through padman.

## Game state the controller reads (step 1)

Addresses are 1.14d Windows, from the generated `.map` files (the Ghidra plugin wasn't
available for this pass; the Mac pairs are still to check). Globals are bound by symbol.

| What | Where | Notes |
|-|-|-|
| Front-end controls | D2Win `pFormImage` (modal) else `pFormsList`, linked by `pNext` (+0x3C) | Walked as `INPUT_FormMouseHandler` 004fa860 does. Rect: x in [PosX, PosX+SizeX), y in [PosY-SizeY, PosY): PosY is the bottom. `dwState` bit 0 visible (`D2WINMAIN_SetControlVisible` 004f96f0), bit 2 active (004f9740). |
| Button hotkey, label | `D2WinButton` +0x50 `nHotkeyVK`, +0x64 `wszLabel` | A key message with that VK clicks it (`D2WINBUTTON_HandleHotkey` 005011f0). OK = Enter, EXIT = Esc. |
| Back on any screen | `INPUT_FormEscapeKey` 004fa760 | Esc clicks `gpEscapeButton`. |
| Character select grid | `CHARSEL_HandleKeyNavExpansion` 00439e90 | Arrow keys move through it (two columns). |
| Open panels | D2Client `GFX_bShowUIFlag` (`D2UIFlagStrc`, one BOOL each) | Read by `DRAW_UI` 00456ee0. Indices in `input/game.h`. |
| Player | `GetPlayerUnit_UI` 00463dd0 | Null outside a game: that is "in game". |
| Hover unit | `GetSelectedUnit` 00467a10, `SetSelectedUnit_I` 00466de0, `SELECT_UpdateSelectedUnit` 00467ac0 | For soft targeting (step 3). |
| Unit position, room | `GetCoords` 00620870, `UNITS_GetRoom` 00620bb0 | Used by the `where` step. |

Contexts: none (loading), frontend (D2Win controls, no player), world, panel (inventory, character,
skill tree, quick skill, shop, stash, cube, waypoints, quests, party, mercenary, help), npcdialog,
gamemenu (Esc menu), textentry (chat line). Still to find: screen<->world projection (the `where`
step assumes the player at (320, 232) in a 640x480 frame), the move / skill / interact commands,
belt use, the selected skills.

## What each context does

**Front end (main menu, character select/create, difficulty, options, in-game Esc menu).** D2Win
builds these screens from a list of controls (buttons, edit boxes, lists, scroll bars). Read that list
and hop between controls by direction (D-pad / left stick: pick the nearest control in that
direction); ✕ activates, ○ is Back/Esc, a highlight frame marks the focus. Character select is a grid
of the list's entries. Text boxes use the existing D-pad text entry. One mechanism for every screen,
no per-screen coordinates.

**World.**
- Left stick walks by direction: a move target at a fixed radius from the player, refreshed while
  deflected. L3 toggles run.
- Soft targeting: best unit (hostile, object, item, NPC, portal, waypoint) in a cone around the stick
  or facing direction, with stickiness so it doesn't flicker; shown by the ground glow and fed
  through the game's own hover unit so names/health bars appear as with a mouse.
- ✕ attacks / opens / picks up / talks to the target (left skill); with no target, nothing.
- Skill slots: □ ○ △ R1, and a second set while L1 is held (8 total). Button glyphs drawn over the
  skill icons/bar. R2 fires the right-hand skill at the target.
- D-pad: belt 1–4, belt 5–8 while L1 held. R3 (hold) shows items on the ground.
- Start: game menu (Esc). Select: a wheel for inventory, character, skills, quests, automap,
  mercenary (or direct hotkeys while Select is held, if the wheel is too slow).

**Panels.**
- Inventory, stash, cube, vendor, belt: cursor snaps cell to cell (by item, not just grid cell);
  ✕ pick up / place, □ quick move between inventory and stash/vendor (shift/ctrl-click semantics),
  △ item details / compare, L1/R1 tabs, ○ close.
- Skill tree: hop between skill nodes; ✕ spends a point; a "assign" button puts the skill on a slot.
- Waypoint list, NPC dialogue menus, quest log: up/down through entries, ✕ choose, ○ back.
- Character panel: hop stat "+" buttons.

## Default layout (DualShock 2)

| Input | Front end | World | Panels |
|-|-|-|-|
| Left stick | Move focus | Walk | Move cursor/focus |
| Right stick | — | Aim override / free cursor | Fine cursor |
| D-pad | Move focus | Belt 1–4 (L1: 5–8) | Hop cell / entry |
| ✕ | Activate | Interact / primary on target | Click / place |
| ○ | Back | Skill slot | Close |
| □ | — | Skill slot | Quick move |
| △ | — | Skill slot | Details |
| R1 | — | Skill slot | Next tab |
| L1 (hold) | — | Second skill set / belt 5–8 | Previous tab |
| R2 | — | Right skill on target | — |
| L2 | — | Swap weapons | — |
| L3 / R3 | — | Run toggle / show items | — |
| Start / Select | Esc / — | Game menu / panel wheel | Close all / — |

Starting values; the owner tunes them on a real pad. Every entry is rebindable.

## Plan (agreed 2026-11-20)

1. **Groundwork.** Find by address and document in this file: the player unit, unit position and
   screen↔world projection, the hover unit, the move / left-skill / right-skill / interact commands
   (or the client's click handlers they come from), belt use, the open-panel state, the selected
   skills, the D2Win control list of the current front-end screen. Add the context detector, the
   action/binding layer, and `pad` script steps. Exit: a script can log the context and the controls
   on each front-end screen and the nearest units in town.
2. **Front-end menus.** Control hopping with a highlight on every front-end screen. Exit: from boot
   to Rogue Encampment with only pad steps (new character and loading a save).
3. **Walking, targeting, ground glow, ✕ interact.** Exit: script walks to the waypoint, uses it,
   kills monsters in Black Marsh, picks up an item, talks to an NPC.
4. **Skill slots with glyphs, belt, L2 swap, panel wheel / hotkeys.**
5. **Panels**: inventory/stash/cube/vendor cell hopping and quick move, skill tree, waypoint list,
   NPC menus, character stats.
6. **Polish**: `input.ini` rebinding, dead zones, per-character skill sidecar, SDL GameController
   adapter, README/doc update. Feel (sensitivity, target stickiness, glow brightness) needs the
   owner with a pad: ship defaults, then tune.

Each step must stay UBSan-alignment clean (`tools/port/sanitize-sweep.sh`) and keep the virtual
mouse working as a fallback.

## Open questions

- Does D2Gdi expose the font and palette we need for the overlay without a second renderer?
- PS2 USB pads (SDL2-PS2 or a USB HID IRX) beyond DualShock 2: later, if at all.
