# Controller support

Legacy D2 (1.14d) never had a controller. D2R does, and that's the UX bar: the owner wants a
complete controller system, not a pad that drives a mouse. It's hand-written code in
`Redivivus/port/input/`, platform-neutral, fed by thin adapters: ps2sdk `padman` for the DualShock 2
(`backend/ps2/pad.cpp`) and, for testing on Linux, SDL2 `SDL_GameController` (not written yet) or
scripted pad steps. USB mouse and keyboard stay fully supported alongside it.

**Status (2026-11-21):** steps 1 and 2 are done, and the overlay exists. Step 1:
`input/controller.cpp` detects the context and maps buttons to actions,
`overrides/controller_game.cpp` reads the game state, and `pad` / `context` script steps drive
and log it. Step 2: every front-end screen is driven by focus, marked and prompted by the
overlay (`overrides/controller_overlay.cpp`) in the style the owner approved in PCSX2 on
2026-11-21 (see "Visual style"); `tools/port/scripts/pad-new-character.txt` and
`pad-load-save.txt` go from the main menu to the Rogue Encampment with pad steps only (Linux
build; the owner's save on the PS2 too, through the difficulty prompt). The in-game contexts
still fall back to the virtual mouse (`input/virtual_mouse.cpp`: sticks move a cursor, buttons
click and send hotkeys; L3+R3 toggles D-pad text entry). **Next: the research in "In-game:
research before building", then a per-context design for the owner, then step 3.** The plan was
agreed with the owner on 2026-11-20.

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

**Front end (main menu, character select/create, difficulty, options).** Built (step 2).
D2Win builds these screens from one list of controls; the focus is a control that is visible,
active and has its own press callback (`fpOnPress`), or an edit box. The D-pad or left stick
moves it to the nearest such control in that direction (scored by distance along the direction
plus twice the distance across it, within a cone); with nothing there it sends the arrow key.
✕ clicks the focus; on an edit box it also turns on D-pad text entry, and ✕ again turns it off.
○ and Start send Esc, which D2Win gives to the screen's back button. It starts on the topmost
control (SINGLE PLAYER; the first character; the Barbarian). The game's cursor is hidden while
the pad has the focus (D2Win shows it at every mouse move, so it only moves for clicks; it still
blinks for one frame on a click) and comes back when the right stick moves it.

The overlay marks the focus and says what ✕ does, inline (see "Visual style" below): a button
or slot lights up with a fire glow round its edge, a class portrait on character create gets a
glow on the ground at its feet, and `✕ Select` / `✕ Play` / `✕ Type` sits beside the focus
(right, else left, below, above: the first place clear of other controls). While typing a name,
`Letter / Next / Delete / ✕ Done` sit above the name box. ○ sits beside the screen's own
back button (EXIT, CANCEL: the button names the action, so the symbol stands alone); a screen
whose back button has no label or is off screen (the difficulty prompt) gets `○ Back` near the
bottom edge, at the lowest spot clear of the controls. No D-pad prompt: moving is obvious.

Character select reads which name box is which slot (`gaCharSelScreenSlotControls`) and how
many characters there are: the focus skips class-icon boxes, empty slots and the scroll strip;
focusing a slot selects it (one click, never on the selected one: two within 500 ms would play
it); ✕ on a slot sends Enter (OK's hotkey); Up/Down past the visible rows send the arrow key, so
the game scrolls. Class portraits on character create take clicks only once the screen's intro
has played. The in-game Esc menu is D2Client's, not D2Win's: still the virtual mouse.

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

## Visual style (agreed with the owner 2026-11-21)

Everything the controller draws must look like part of Diablo II, not a layer pasted on top.
The owner rejected flat boxes, panels and grey UI as "photoshopped on", and a legend bar of
every button as a help guide; what was accepted is in `overrides/controller_overlay.cpp`:

- **Light, don't box.** The focus is shown by changing the game's own pixels: the control is
  lit warmer and brighter (as by torchlight) and a fire-coloured glow fades out around it. A
  figure standing in the scene gets a glow on the ground at its feet instead (an ellipse,
  strongest in the middle, dithered fade). The in-game target mark is to be that ground glow.
- **Prompts inline, beside the thing they act on**, only for what the player needs now: ✕'s
  action next to the focus; ○ beside the screen's back button (owner, 2026-11-21: "the exit
  should be next to the exit button"). No D-pad prompt.
- **The game's materials**: Font16 (readable once the 800x600 front end is scaled to a TV;
  the small Exocet button font blurred on the PS2), gold text (`PALETTE_GOLD`) with a dark
  drop shadow, button symbols as dark gems in a gold rim (like the gems on D2's buttons), a
  soft shadow behind text that fades at the ends instead of a panel.
- **Colours from the live palette**: lighten/glow/shade tables map each palette entry to the
  entry nearest a tinted version of it, rebuilt only when the palette changes, so the look
  follows each screen's and act's palette. The renderer's own blend modes were tried: draw
  mode 4 ("burn") turned buttons black in the front end.
- **Show the owner early**: a PCSX2 run (or frame captures) at each visible step.

Mechanics: a wrap on `D2GFX_EndScene` (004f6190) draws into `gpRenderBackBufferBits` after the
game's cursor and before the present, so it is identical on SDL and the GS. The controller fills
an `hs_overlay` (`input/game.h`) each frame; the game side draws it.

## In-game: research before building (next session)

The world and panels need the same treatment and a lot more design. Before writing code, study
how these games did it, from footage and their manuals/UI (design references only, no assets):

1. **Diablo II: Resurrected on console (PS4/PS5/Xbox/Switch): the main reference.** The same
   game rebuilt for a pad. Find out: how targeting works (auto-target cone, stickiness, the
   target highlight/outline, cycling targets), what marks where you aim on the ground, how
   skills map to buttons (the radial/assignment UI, the skill-bar glyphs, L1/R1 layers), belt
   and potion buttons, how the inventory/stash/cube/vendor are navigated (cursor snapping by
   item, the "action" prompts per item, compare, quick-move), how panel switching works
   (hotkeys shown on screen at all times, e.g. tab glyphs on the panel edges), the waypoint list,
   NPC dialogue, picking up items (the item label list), the automap, and what's in the
   always-visible HUD prompts.
2. **Diablo (PS1, 1998)**: the original console port of an isometric click-to-move game: how
   it handled walking, attacking, the belt, spell selection and inventory on a DualShock with
   PS1-era limits (close to ours).
3. **Diablo III on Switch / consoles**: direct stick movement, skills on face buttons with the
   glyphs on the action bar, the radial inventory/menu wheel, auto-targeting and the target
   ring under enemies, item pickup by walking near.

Then write down, per context (world, inventory, stash/cube/vendor, skill tree, waypoint, NPC,
quest log, automap, Esc menu): the layout, what's drawn on screen, and which button glyphs are
shown where. The owner's stated wants so far: a glowing mark on the ground where you're
targeting; panels like the inventory with their hotkeys always shown on screen; the same
native-looking style as the menus. Present that to the owner before building step 3.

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
   to Rogue Encampment with only pad steps (new character and loading a save). Done 2026-11-21.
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

- ~~Does D2Gdi expose the font and palette we need for the overlay without a second renderer?~~
  Yes: D2Win's `DRAW_text`/`SetAndReturnLastFont` and the renderer's `prgbq_00989c40` palette and
  back buffer, drawn into at `D2GFX_EndScene` (2026-11-21).
- The in-game overlay draws after the whole scene, so a ground glow covers units' feet. If that
  looks wrong in game, draw it in the floor pass instead (before units).
- PS2 USB pads (SDL2-PS2 or a USB HID IRX) beyond DualShock 2: later, if at all.
