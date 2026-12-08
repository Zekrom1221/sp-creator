# SP Creator

Place your own startpos (SP) in any classic level while you play. Starting from it replays a short auto part
(0.6 s by default) before you take control, so you enter the hard part at full speed and with the right camera.
The auto part plays back your own run, and you can't die in it. Platformer levels have no SPs.

Attempts from your SPs count in the attempt counter, like attempts from any startpos, but they don't save a new
best or a completion.

## Keys

- <cy>V</c>: place an SP where you are
- <cy>,</c> and <cy>.</c>: previous / next SP (or the level start)
- <cy>Delete</c>: delete the SP you start from
- The <cg>SP</c> button in the pause menu lists your SPs: play, rename, delete one or several, set each SP's own
  auto part length. Its clock button sets the auto part length for the SPs you place from then on, and its
  repeat button sets up a part to repeat.

The game's own keys <cy>Start Pos: Previous</c> and <cy>Start Pos: Next</c> go through your SPs too.

## Repeat a part

The repeat button in the SP list sets up a part of the level to play over and over: from the level start or an SP
to a later SP, the level end, or a percent you type. Reach its end, and you start from its start again right away.
Set how many passes (or <cy>Endless</c>), <cy>In a row</c> (a death sets the count back to 0) and
<cy>Pass count</c> notices. On the last pass the repeat turns off, and you play on. It turns off when you switch
SPs, delete the SP it starts or ends at, leave the level or turn on practice mode. The <cy>Repeat a part</c> key
(none by default) turns the last part you set up on or off.

## Settings

- The keys, and <cy>SP switcher keys</c>: the mod's own SP switcher (the <cy>,</c> and <cy>.</c> keys) on or off.
- <cy>Notice on switching SPs</c> (on by default): a notice each time you switch to an SP, a startpos of the level
  or the level start. Warnings show either way.
- <cy>SP recording</c>: to place an SP at any moment, the mod keeps a short record of your run. <cy>Always</c>,
  <cy>Only in practice</c>, or <cy>Off</c>: then no SPs can be placed, and starting from your SPs works as always.
- <cy>Same SPs in Low Detail Mode</c> (off by default): your SPs are the same with that mode and without it, and
  you can share them with players who play without it. The level's high detail objects are created too, not drawn
  and not collided with. The cost: in big levels most of the FPS the mode gains, and what the level's creator made
  for that mode alone doesn't show.
- <cy>Auto part length</c> (for the SPs you place from then on) and <cy>Auto part reserve</c>: see "Your SPs".
- <cy>Block control in the auto part</c>: on, your clicks in the auto part do nothing; off, a click there gives
  you control right away.
- <cy>Hide the level's startposes</c> and <cy>Notice about the level's startposes</c>: see "With other mods".
- <cy>Check for updates</c>: once a launch, at the main menu, the mod asks GitHub for its latest version, and a
  newer one gets a popup with a button to its page. The request tells only which mod and version is asking.
  Off: nothing is asked.
- <cy>SP storage</c> and the language.

## Your SPs

Each SP plays its own auto part length: in the SP list, its row has a slider and <cy>-</c> / <cy>+</c> by 0.1 s.
It can always be made shorter, and longer up to 1 s (or the auto part length plus 0.3 s, if that's more): with
<cy>Auto part reserve</c> on (the default), each new SP keeps that much of your run before it. SPs with a reserve
take about twice the disk space. SPs placed before v1.1.0 can be made shorter, and back up to their own length.

## Coming from v0.9.0

Your SPs of v0.9.0 (Geometry Dash 2.2081) are brought over the first time you enter each level, and `.spcreator`
files of v0.9.0 import too. The SPs as they were stay in the <cy>levels-2.2081</c> folder, just in case.

## Sharing SPs

In the SP list, <cy>Export</c> saves the SPs you pick to a `.spcreator` file. <cy>Import</c> opens such a file:
<cy>Add</c> adds its SPs to yours, and <cy>Replace all</c> puts them in place of yours (<cy>Save and replace</c>
keeps yours as a version, <cy>Delete and replace</c> deletes them). SPs only fit the level version and game
version they were made with. Import files only from people you trust.

<cy>Versions</c> in the SP list keeps SPs you put aside: replaced by an import, deleted with
<cy>Save and delete</c>, or left from before a level update. Open a version to bring its SPs back, rename it, or
delete the ones you don't need: nothing is deleted on its own. If a version already has the same SPs, they aren't
saved again: that version moves to the top.

When a level is updated, your SPs are moved over to the new version. An SP that needs objects the update took
away stays in <cy>Versions</c> only: the message shows its percent, so you can place it again.

**Your own level**: if you change even one of its objects (in the editor, or with the game's <cy>+</c> button on
the pause menu, which adds a startpos), its SPs aren't moved over. It starts with no SPs, and the old ones stay in
<cy>SP storage</c>, where you can delete them. Saving it without changes keeps its SPs.

<cy>SP storage</c> in the mod's settings lists the SPs and versions of all levels, the biggest first. Pick levels,
or SPs and versions of one level, and delete them to free up space.

## With other mods

- **The level's own startposes** are hidden from other mods and from the game's own startpos list, so they see
  only your SPs. The level still starts where it does. To see them everywhere, turn off
  <cy>Hide the level's startposes</c> in the settings, then enter the level again.
- **The game's own startpos list** on the pause menu shows your SPs by their names (Latin letters only).
- **Startpos switchers** (Mega Hack, Eclipse) list your SPs. Mega Hack's switcher and the game's own startpos list
  have an SP you place or import in its place right away. Eclipse's switcher puts an SP placed since you entered the
  level at the end of its list until you enter the level again. If a level had no SPs when you entered it, Eclipse's
  switcher may not be there until you enter the level again. Give Eclipse's switcher keys of its own: on the game's
  <cy>Start Pos</c> keys or on <cy>,</c> and <cy>.</c>, one press moves two SPs instead of one, since both switch.
- **Mods that change a level's objects** (Eclipse's Layout Mode): SPs placed with such a mod are kept separately
  from those placed without it. If the level's SPs were placed without that mod, a notice tells you to turn it off.
- **Mega Hack**: its switcher uses the game's own startpos list and keys. <cy>Smart StartPos</c> can stay on: SPs
  start the way you placed them.
- With <cy>Physics Bypass</c>, SPs play the same at any tick rate.
- **Blitzkrieg** makes stages of your SPs. After adding or deleting SPs, create a new profile with
  <cy>Bind profile</c> on: editing a profile keeps its old startposes.

## Known issues

- Where a level's gameplay is rotated or goes back (up the screen, or to the left), SPs are in the order of where
  they stand, not of their percent: there the SP list and the <cy>,</c> and <cy>.</c> keys can go back and forth.
- While the file window of <cy>Export</c> or <cy>Import</c> is open, don't click the game: in full screen the
  window goes behind it. If that happens, right-click the game on the taskbar and pick <cy>Close window</c>: the
  game stays open, and the file window comes back.
- In some levels, objects that triggers move after the player (a speed portal that follows them, say) can stand
  elsewhere at the start from an SP, just as at the game's own practice checkpoints. The auto part may then take a
  portal your run didn't.
- In your own levels (from the editor) with a mod that changes the level's objects (Eclipse's Layout Mode), no notice
  says that your SPs there were placed without that mod, or with it: the SP list is just empty. Turn the mod off (or
  on) and enter the level again.

## Bugs and ideas

Report bugs and share ideas on [GitHub](https://github.com/Zekrom1221/sp-creator/issues) or in the
[Telegram channel](https://t.me/spcreator_gd) (in Russian).
