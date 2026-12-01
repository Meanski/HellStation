# Controller support

Legacy D2 (1.14d) never had a controller. D2R does, and that's the UX bar: the owner wants a
complete controller system, not a pad that drives a mouse. It's hand-written code in
`Redivivus/port/input/`, platform-neutral, fed by thin adapters: ps2sdk `padman` for the DualShock 2
(`backend/ps2/pad.cpp`) and, for testing on Linux, SDL2 `SDL_GameController` (not written yet) or
scripted pad steps. USB mouse and keyboard stay fully supported alongside it.

**Status (2026-11-21, evening):** steps 1 and 2 are done; step 3 passes its exit check and
steps 4 and 5 have a first cut, built on the defaults of "In-game design (proposed)" while the
owner's four decisions there are open. Step 1: `input/controller.cpp` detects the context and
maps buttons to actions, `overrides/controller_game.cpp` reads the game state, and `pad` /
`context` script steps drive and log it. Step 2: every front-end screen is driven by focus,
marked and prompted by the overlay (`overrides/controller_overlay.cpp`) in the style the owner
approved in PCSX2 on 2026-11-21 (see "Visual style"). Steps 3-5: `input/controller_ingame.cpp`
(world, panels, the game's lists) with `overrides/controller_world.cpp` (targets, hover unit,
hotkeys, belt) and `controller_panels.cpp` (focus targets). On the PS2 with the owner's save,
`tools/port/paddrive.py` walks to the waypoint, takes it to the Black Marsh by D-pad, kills
monsters, picks up gold and talks to Warriv with pad steps only (PORTING_LOG, "playing in game
by pad"). Start+Select still hands the game to the virtual mouse (`input/virtual_mouse.cpp`)
for anything the scheme misses. **Next: the owner tries it on a pad and answers the four
decisions; then skill slots on the PS2, stash/cube/vendor, step 6.** The plan was agreed with
the owner on 2026-11-20.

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

In game (steps 3-5, 2026-11-21; `overrides/controller_world.cpp`, `controller_panels.cpp`):

| What | Where | Notes |
|-|-|-|
| Clicks | `ClickMap` (UNIT/Player.cpp), reached from the game's own mouse handlers | Reads the hover unit (`GetSelectedUnit`): a left press on it attacks / opens / talks / picks up; with none it walks to the cursor. Held buttons repeat from the game loop at the cursor's position (`ProcessQueuedPrimaryClick`). So the pad moves the cursor and presses buttons. |
| Hover unit | `SELECT_UpdateSelectedUnit` (GAME/Select.cpp), wrapped | While the pad aims, `SetSelectedUnit_I` gets the pad's pick. `HitTestScreen(unit, 0, 0, null)` is the game's "selectable at all" test (and `SetSelectedUnit_I` halts on a unit that fails it). |
| Candidates | `DRLGROOM_GetAdjacentRoomsList`, `pUnitList` / `pRoomNext` | As `SELECT_UpdateSelectedUnit` walks them. Monster kind from monstats (`npc` 0x0D bit 0, `Align` 0x4C); items on the ground are mode 3. |
| Projection | `GetScreenX/Y` minus `DRAW_GetWorldOffsetX/Y` | The inverse of `SELECT_ScreenToWorldCoords`. |
| Skill hotkeys | SpellSel `gSpellSelectionSkillIDs` / `...LeftSkillBindings` (owner) / `...RightSkillBindings` (1 = left hand) | Used by `SPELLSEL_ActivateSkillSlot` (the F-keys); bound by `SPELLSEL_HandleSkillSelection` over the popup's icon (packet 0x51; saved in the .d2s by the game). Labels: `SPELLSEL_DrawKeyBindingText` (commands 0x0E-0x15, 0x2E-0x35). |
| Belt | `GetInvRectFromBeltsTxt(gnBeltPanelState, nScreenMode, ...)`, `INVENTORY_GetItemInBeltSlot` | Keys 1-4 use a column; Shift+1-4 feed the mercenary (`CMD_UseBeltSlotN` reads Shift). |
| Grids | Inv's `D2GridScreenCoordinates` globals (bag, stash big/classic, cube, vendor) | Items: the inventory list, mode 0, page 0/3/4, static path = top-left cell, items.txt size. |
| Body slots | Inv `gaPlayerBodySlotScreenCoords[11]` | left, right, top, bottom per body location. |
| Popup / tree | `gSpellSelGridRegion` (48x48 icons, x and bottom), skill tree row/column offsets and tab rects (`INPUT_SkillTreeLeftClick`) | |
| Lists | Esc menu and NPC dialogues take the arrow keys and Enter (`INPUT_EscMenuNavigateNext` etc., `INPUT_DialogNavigateUp` etc.); the waypoint list is mouse only: rows 280x30 at (17, 60 + 36 i), act tabs along the top | |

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

## In-game: what the console Diablos did (research 2026-11-21)

Sources are design references only: text, no assets. Where a source didn't say and the claim
comes from memory of play, it's marked *(unverified)*; check it against footage before relying
on it.

**Diablo II: Resurrected, console (the main reference).** From Blizzard's own write-ups
([Blizzard news](https://news.blizzard.com/en-us/article/23722094/bringing-the-original-diablo-ii-experience-to-console),
[PlayStation Blog](https://blog.playstation.com/2021/08/13/diablo-ii-resurrected-crafting-the-controller-experience)):
- *Movement*: the stick steers directly; **pathfinding is off**, so the hero runs into walls.
  Deflection sets speed. Walk/run is a **toggle** (L3), because "just walking" by stick depth
  was too hard and walking matters for looting.
- *Targeting*: no cursor. The stick (the facing) sweeps **a large cone** and ranks monsters,
  items, interactable objects, players and your corpse, **with priorities per class**
  (Necromancers weight corpses). **Only the one primary target is shown**: they tried showing
  every candidate and called it overwhelming. Corpses are never highlighted; a corpse skill
  takes the nearest. There is no way to cycle targets or aim at the ground: the only way to
  change target is to move ([player thread](https://us.forums.blizzard.com/en/d2r/t/right-thumbstick-needs-to-be-enabled-to-highlight-loot-console/92729)),
  and placing area spells (Blizzard) where you want is a standing complaint
  ([player thread](https://us.forums.blizzard.com/en/d2r/t/fix-controls-suggestions-for-better-game-experience/166632)).
- *Skills*: buttons cast directly (no left/right-skill swapping), shown in a **tray at the
  bottom of the HUD** like Diablo III. Six slots on face buttons and triggers, **hold a trigger
  for six more (12)**; the first slot is also "interact / basic attack". Skills are bound by
  hovering a skill in the skill tree and pressing the button
  ([Gamepressure](https://www.gamepressure.com/diablo-ii-resurrected/controls/z5ebf8),
  [Fextralife](https://diablo2.wiki.fextralife.com/Controls)).
- *Belt*: **D-pad, one direction per belt column (4)**; a separate input uses a potion on the
  mercenary. Players complain that refilled columns take whatever potion was last put there.
- *Loot*: labels appear by distance and time (near items always, fresh drops briefly), so
  holding "show items" is optional. **Pick up by walking over**; stop among a pile to choose.
  Players still find picking the right item in a pile fiddly.
- *Panels*: one console UI for inventory, stash, quest log, skill tree and settings, with a
  **round cursor moved by the left stick**; R3 auto-sorts, a button drops the held item
  ([Gamepressure](https://www.gamepressure.com/diablo-ii-resurrected/controls/z5ebf8)). The inventory
  stays D2's grid, not a list. Reviewers call stash/cube/vendor work the worst part on a pad
  (selling small items, moving cube contents). Panel tabs switch on the shoulders and prompts
  show what each button does *(unverified)*.
- *Friction to avoid*: identifying is hover-tome, hold, then each item; Cain opens gossip
  first; leaving takes several presses.

**Diablo (PS1, 1998).** Direct stick/D-pad movement instead of click-to-move; **auto-target
locks onto the nearest enemy** and can't be turned off; a spell is toggled on one button and
cast on another, with the spell book on a shoulder combo; the belt and inventory sit behind
shoulder combos ([PSX Datacenter, SLUS-00619](https://psxdatacenter.com/games/U/D/SLUS-00619.html),
[SLPS-01416](https://psxdatacenter.com/games/J/D/SLPS-01416.html)). The lesson for a DualShock-era pad:
a modifier shoulder doubles the buttons, and nearest-enemy targeting is enough for melee.

**Diablo III, consoles.** Stick movement, skills straight on face buttons and triggers, a
potion on a shoulder, an evade roll on the right stick; standing still lets you focus one
monster and **an arrow marks the locked target**; inventory is a radial menu built for the pad;
**D-pad up cycles the last items picked up** so you can equip without opening the inventory
([Diablo III guide](https://eu.diablo3.com/en/game/guide/gameplay/fundamentals),
[Engadget](https://www.engadget.com/2013-05-16-take-a-peek-at-diablo-3s-new-menu-system-controls-for-ps3-ps4.html),
[Digital Trends](https://digitaltrends.com/?p=482175)). The radial
inventory was called slower than PC's but workable.

**DevilutionX (Diablo 1 port).** Health potion on L1, mana on R1; A attacks the nearest, X picks
up and opens; Start/Select as modifiers for spell hotkeys and panels; the right stick drives the
automap or a fallback mouse ([scheme](https://github-wiki-see.page/m/diasurgical/DevilutionX/wiki/Game-Controller-Scheme)).
**d2decomped** (1.14d, GPL docs only): soft target held until it dies, leaves range or the aim
clearly moves; with nothing in the cone the primary action never attacks the empty air behind
you; attacks never pick up loot.

What we take from it: D2R's cone targeting with one shown target, direct casting from buttons,
a modifier shoulder for a second set, belt on the D-pad, walk-over-style pickup made explicit.
What we fix where D2R drew complaints: a way to pick between items in a pile (D-pad cycles
labels while R3 shows items), the right stick as an aim override for ground spells, potions
that don't take the stick thumb, identify in one press.

## In-game design (proposed 2026-11-21, for the owner to approve)

Built on 1.14d's own mechanics so the game keeps doing the work: the game has a left and a
right skill and **16 skill hotkeys** (the F-keys, assigned by hovering a skill in the
quick-skill popup and pressing the key, and saved in the `.d2s` by the game itself). A pad slot
*is* a game hotkey, so slots need no sidecar file and survive into a mouse session.

### World

| Button | Does | Drawn |
|-|-|-|
| Left stick | Walk/run where it points (a move target ahead, refreshed while held) | — |
| ✕ | Left skill on the target; on an NPC, object, item, portal or waypoint: interact | glyph on the left skill icon |
| □ ○ △ R1 R2 | Slots 1–5: cast that slot's skill at the target (it becomes the right skill, as the F-key does) | glyph on each icon of the tray |
| hold L1 | Second set: □ ○ △ R1 R2 are slots 6–10; D-pad feeds the mercenary | the tray shows set 2 while held |
| D-pad | Belt columns 1–4 (left, up, right, down follow the belt's left-to-right order) | small arrow glyphs under the 4 belt slots |
| L2 | Swap weapons (W) | — |
| L3 | Walk/run toggle | — |
| R3 tap / hold | Automap / show item labels (while held, D-pad cycles them, ✕ picks one up) | — |
| Right stick | Aim override: moves the target point (ground spells, picking a far target); release returns to auto | the glow follows it |
| Start | Game menu (Esc) | — |
| Select | Open the panels (inventory + character) | — |

- **Targeting**: the best candidate in a cone around the stick (or the facing when the stick
  is idle), scored by angle first and distance second; sticky until it dies, leaves range or
  the stick clearly points elsewhere. Monsters first while fighting, then items, objects, NPCs,
  waypoints and portals; corpses only for corpse skills, never shown. The choice is fed to the
  game as its hover unit, so the **game draws its own** name and health bar, exactly as with a
  mouse. Nothing in the cone: ✕ does nothing (never swings at air behind you).
- **Ground glow** under the one target (the class-portrait glow): ember red under a monster,
  gold under anything you can use. Sized to the unit. With the right stick, a smaller glow marks
  the ground point. Only one glow on screen, ever (D2R's lesson).
- **Skill tray**: D2's bottom bar has no room at 640x480, so the tray is **the game's own skill
  icons in a short row above the right skill icon**, each with its gem glyph in the corner,
  shown while L1 is held, for 2 s after a slot is used, and for 2 s after a set change. With
  no slots bound, it shows nothing. **Binding**: open the game's quick-skill popup (right skill
  icon, or R2 held over nothing), focus an icon with the D-pad, press a slot button: the glyph
  appears on that icon in place of D2's `F1` label.
- **Belt**: the four arrow glyphs sit under the belt slots all the time (the "hotkeys always on
  screen" want), dimmed when the column is empty.

### Panels (inventory, character, skill tree, quests, mercenary)

- **Opening and switching**: Select opens inventory + character. **L1/R1 page through the
  panels as tabs**: Character, Mercenary, Quests on the left half; Inventory, Skill tree on the
  right. At each panel's top corners the next/previous panel is named with its glyph, `L1
  Character` / `R1 Skills`, in gold Font16 like the menus: that's the always-visible hotkey
  line. ○ sits beside the panel's own close button and closes; Start closes all.
- **Inventory, belt, stash, cube**: the D-pad hops **item to item** (the nearest item in that
  direction; empty cells only when nothing else is that way, so you can still place things);
  the left stick hops cells. The focused item lights up like a menu button and the game shows
  its own tooltip. **The prompts for that item go at the bottom of the game's tooltip**, only
  what applies: `✕ Pick up` / `✕ Place`, `□ To stash` / `□ To cube` / `□ Sell` (where the
  other side is open), `△ Use` (drink, read, open cube, identify with a tome in the bag: one
  press), `R3 Drop`. Holding an item: the focus shows where it would land, lit warm if it fits.
- **Vendor**: L1/R1 page the vendor's tabs while the focus is on its side; D-pad crosses from
  the inventory to the vendor grid at the edge; ✕ buys or sells via the game's own click, □
  sells straight from the inventory. Repair / Repair all and the gamble/heal buttons are focus
  targets like menu buttons.
- **Skill tree**: D-pad hops nodes along the tree; ✕ spends a point; a slot button binds the
  skill (as in the quick-skill popup); L1/R1 change tab within the tree only after the last
  panel tab (to be tried: or △ for tree tabs).
- **Character panel**: the focus hops the stat `+` buttons; ✕ spends.

### Lists (waypoints, NPC menus, quest log, Esc menu)

All the game's own lists and buttons: Up/Down moves the focus, ✕ chooses, ○ backs out, using
the menus' glow and inline `✕` prompt. Waypoints: L1/R1 change act tab (glyphs beside the
tabs). NPC menus: the focus starts on the most useful line (Trade, Identify for Cain,
Resurrect), not Talk. Quest log: L1/R1 change act.

### For the owner to decide

1. **Skill tray placement**: above the right skill icon while needed (proposed), or always shown.
2. **Panels as tabs on L1/R1** (proposed), or a Select wheel like D3's radial.
3. **Pickup**: ✕ on the targeted item (proposed; works with 1.14d's click-to-pick-up), or
   D2R's walk-over pickup (more code: the game picks up only on a click).
4. **Glow colours**: ember red for monsters, gold for the rest (proposed), or gold for all.

## Default layout (DualShock 2)

| Input | Front end | World | Panels |
|-|-|-|-|
| Left stick | Move focus | Walk | Move cursor/focus |
| Right stick | — | Aim override | Fine cursor |
| D-pad | Move focus | Belt 1–4 (L1: feed the mercenary) | Hop item / entry |
| ✕ | Activate | Interact / primary on target | Click / place |
| ○ | Back | Skill slot 2 | Close |
| □ | — | Skill slot 1 | Quick move |
| △ | — | Skill slot 3 | Use |
| R1 | — | Skill slot 4 | Next panel / tab |
| L1 (hold) | — | Second skill set / feed mercenary | Previous panel / tab |
| R2 | — | Skill slot 5 | — |
| L2 | — | Swap weapons | — |
| L3 / R3 | — | Run toggle / automap (tap), show items (hold) | — / Drop |
| Start / Select | Esc / — | Game menu / open panels | Close all / — |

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
   kills monsters in Black Marsh, picks up an item, talks to an NPC. Passed 2026-11-21 on the
   PS2 (`tools/port/paddrive.py`).
4. **Skill slots with glyphs, belt, L2 swap, panel wheel / hotkeys.** First cut 2026-11-21:
   slots are the game's skill hotkeys, bound from the skill popup (L1+L2); belt glyphs; L2 swap;
   Select and L1/R1 for the panels. Binding and casting checked on the PS2 2026-11-21.
5. **Panels**: inventory/stash/cube/vendor cell hopping and quick move, skill tree, waypoint list,
   NPC menus, character stats. First cut 2026-11-21: inventory, body slots, skill tree, skill
   popup, waypoint list, NPC menus, stash and cube quick moves, the cube's Transmute button and a
   vendor (tabs, buy, sell, repair) by pad on the PS2; the character panel's stat buttons
   (2026-12-01, a test character with points: the focus starts on them, `SELECT` sits beside
   the game's level-up button). A real transmute, gambling and the skill tree's ✕ Learn with
   points are not checked yet. Since 2026-12-01 the D-pad hops thing to thing and the left
   stick cell by cell, and an item's prompts are a line of the game's own tooltip.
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
