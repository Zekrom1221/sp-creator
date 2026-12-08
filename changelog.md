# Changelog

## v1.1.0

### New

- **Repeat a part.** The repeat button in the SP list sets up a part of the level to play over and over: from
  the level start or an SP to a later SP, the level end, or a percent you type. Reach its end, and you start from
  its start again right away. Set how many passes (or *Endless*), *In a row* (a death sets the count back to 0),
  and *Pass count* notices. On the last pass the repeat turns off, and you play on. The *Repeat a part* key (none
  by default) turns the last part you set up on or off.
- **Each SP has its own auto part length.** In the SP list, each SP's row has a slider and − / + by 0.1 s; the
  SP's next start plays the new length. It can always be made shorter, and longer up to 1 s (or the auto part
  length plus 0.3 s, if that's more): with *Auto part reserve* on (the default), each new SP keeps that much of
  your run before it. SPs with a reserve take about twice the disk space. SPs placed before v1.1.0 can be made
  shorter, and back up to their own length.
- **The auto part is exactly as long as set**, and the notices on placing or switching SPs show its length:
  *SP 3/21 (8.2%) 0.6 s*.
- **Same SPs in Low Detail Mode** (off by default): with it on, in that mode the level's high detail objects are
  created too, but not drawn and not collided with, so your SPs are the same with Low Detail Mode and without it,
  and you can share them with players who play without it. The cost: in big levels most of the FPS the mode
  gains, and what the level's creator made for that mode alone doesn't show. A level that already has SPs kept
  separately for Low Detail Mode keeps them so; if it has shared SPs too, a notice says they're hidden until you
  delete those.
- **Notice on switching SPs** setting (on by default): turn it off, and switching SPs shows no notice. Warnings
  show either way.
- **Mods that change a level's objects** (Eclipse's Layout Mode) no longer turn SPs off: SPs placed with such a
  mod are kept separately from those placed without it. If the level's SPs were placed without it, a notice tells
  you to turn it off.
- **SP recording**: *Always*, *Only in practice*, or *Off* (no SPs can be placed then; starting from your SPs
  works as always).
- **A popup when a new version is out.** Once a launch, at the main menu, the mod asks GitHub for its latest
  version: **Open** goes to its page, **Later** reminds you at the next launch, **Don't remind me** skips that
  version. *Check for updates* in the settings turns it off.
- The game's own startpos list and Mega Hack's switcher have an SP you place or import in its place right away,
  not at the end of the list until you enter the level again.

### Fixed

- Low Detail Mode in your own levels (a copy of another level, say): SPs placed with it now import for others, and
  with *Same SPs in Low Detail Mode* they're the same as without it. SPs placed that way before are kept separately
  for that mode; once, a notice may ask you to re-enter the level.
- SPs placed on a screen of another shape (16:9 and 16:10, say) start with the camera where the game puts it on
  your screen: with a static camera, it no longer slides there during the auto part.
- Deleting an SP whose file another program holds: the SP stays, and the notice says why. Before, it said
  *Deleted*, and the SP was back the next time you entered the level.
- An SP placed during a lag spike or at a low FPS is no longer taken for a damaged one: the next time you entered
  the level, it didn't load (*SPs that couldn't be loaded: 1*), and it was set aside.
- After a restart, the startpos icons of SPs in view no longer flash on the screen for a moment.
- Our switcher at a startpos of the level now plays the music from there, as the game and other switchers do.
  Before, the song went on from the attempt before.
- An SP placed just after the portal of a flying mode (ship, wave and the like) no longer starts with the ground and
  the ceiling stuck half way in: black bars over the screen for the whole attempt.

## v1.0.0

For Geometry Dash 2.2091 and Geode 6. For Geometry Dash 2.2081, stay on v0.9.0.

- **Your SPs of v0.9.0 come along**: they're brought over the first time you enter each level, and `.spcreator`
  files of v0.9.0 import too. The SPs as they were stay in the `levels-2.2081` folder.
- No PersistenceAPI needed anymore: SPs are saved with the game's own checkpoints.

### New

- The game's own startpos list on the pause menu (new in Geometry Dash 2.2091) shows your SPs by their names, and
  the game's *Start Pos: Previous / Next* keys go through them.
- The auto part length right from the SP list (the clock button). The setting's arrows go by 0.1 s.
- A notice on entering a level with startposes of its own: whether the mod hides them, and how to change that.
  *Notice about the level's startposes* in the settings turns it off.
- With *Hide the level's startposes* off, the mod's `,` and `.` go through the level's startposes too.
- `,` and `.` on the pause menu: each press restarts behind the menu, so you resume where you switched to.

### Fixed

- Switching or deleting SPs while the level's end animation plays no longer restarts the level. It could end in a
  completion in the new attempt, and in your own level leave the percent stuck at 100%.
- With *Block control in the auto part* off, only a jump ends the auto part: A and D (Mega Hack's switcher on
  them) no longer do.
- Mega Hack's *Smart StartPos* no longer changes an SP's form and camera, and its switcher gets past a deleted SP.
- Blitzkrieg (for when it comes out for 2.2091): the stages of your SPs no longer show 0% after you enter the
  level again.
- Globed: SPs no longer turn off when other players are in the level as it loads.
- Physics Bypass (Mega Hack, Eclipse): SPs play the same at any tick rate.
- Eclipse's Show Trajectory: in the auto part its path stops where you'd die, as anywhere else.
- Notifications stay on screen for 1.5 seconds at any game speed.
- The game's progress bar shows where you are at a restart from an SP, and other mods (Mega Hack's best run) get
  the SP's percent.
- SPs placed without a pause are kept when another mod takes you out of the level.
- A damaged SP file no longer crashes the game: it's set aside as `.bad`, and you're told once.
- Names from imported files follow the same rules as typed names: letters the font has, at most 48.
- Import: an export of your own level from v0.9.0 imports; clearer messages for SPs of another version of the level
  and for a file that can't be read.
- You can't place an SP in a level where SPs are off.
- The SP list and Versions keep their scroll position. The + and - of the auto part length are in the middle of
  their buttons. Clearer texts.

## v0.9.0

First beta.
