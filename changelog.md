# v1.3.3

- Less lag when you die: the replay is spread over several frames instead of freezing the game for a moment.
- Wave and ship: if you clicked or released a bit late, the popup says that now, instead of "held too long" or "missed click".
- Fixed landing particles showing up in places you never landed after a death.
- More accurate on robot and when holding, and on wave and ship with Click Between Frames.
- With "very far off" turned on, it searches further back before giving up.

# v1.3.2

- Fixed the game crashing when you die as a ship with a custom ship fire.
- More accurate on spider and near the floor or ceiling of flying sections: the replay used where they were after you died, not when you clicked.
- Less lag when you die on levels with lots of moving objects.

# v1.3.1

- The mod now updates itself: it checks GitHub from the main menu, installs a newer version, and it loads the next time you start GD. You can turn this off in the settings.
- If you released or clicked too early or late just before dying, the popup now blames that instead of a click or release you never made, when both are about equally close.
- If you didn't click, it says "missed click by 0.16 frames" instead of "late". If you never let go, it says "held 0.16 frames too long".
- More accurate around moving, invisible and area-triggered objects: the replay could miss or hit them where they weren't.
- More accurate around orbs: the replay could fire an orb you were already inside a second time.
- If a closer click couldn't be checked, the number now starts with "~", or the popup says "probably far off".

# v1.3.0

- New setting: show milliseconds instead of frames.
- Fixed portal circles, pulses, flashes and other effects going off when you die.
- The camera can't jump or zoom after a death because of the mod anymore.

# v1.2.0

- New setting: only show the popup for runs of at least a certain length, like 20%. Works from start positions too.

# v1.1.1

- Fixed the cube and robot (or other modes) showing on top of each other after a death
- Works properly with noclip

# v1.1.0

- Your wave trail stays on screen when you die
- More accurate replays: speed portals, orbs, pads, dashes, moving objects and Click Between Frames clicks
- Tight wave and ship sections no longer count as "very far off" just because the next wall comes up quickly
- Works in duals
- CPS counters no longer jump when you die
- New settings: only show past a percent, hide "very far off", and popup size
- One file for Windows, macOS and Android. The Android and macOS versions are new and haven't been tested much, so please report problems.

To install, put the `.geode` file in your `geode/mods` folder and restart the game.
