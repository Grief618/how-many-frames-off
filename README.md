# How Many Frames Off? (Geode mod for Geometry Dash 2.2091)

By taiagoglazer.

> [!IMPORTANT]
> **Watch out for impersonators.** These are my only accounts. Anyone else saying they're me or that they made this mod is fake.
>
> | | Username | Display name |
> | --- | --- | --- |
> | TikTok | mindcapglazer67 | taiagonaldo |
> | Discord | gavi0026 | Taiga |
> | YouTube | cheapDfilms | |
> | Twitch | taiagoglazer | |
>
> Only download the mod from [this GitHub page](https://github.com/Grief618/how-many-frames-off/releases/latest).

**Making a video about the mod?** Go for it! It's free, and all I want is credit: say it's by taiagoglazer and put a link to this page in the description.

When you die, this mod finds the closest frame where a click would have saved you and tells you how many frames early or late you were. It only shows close calls, within the frame window you pick (default 4).

## How it works

1. On every physics tick (240 per second) it saves a snapshot of your player. It's the same data practice-mode checkpoints use. It also records the player physics calls GD made that tick, and every click with its exact position inside the tick. That's how mid-tick clicks from Click Between Frames are handled.
2. When you die, it rewinds your player a little and replays those calls with your real clicks. A tick gets split wherever a click landed inside it. The mod first checks that the replay dies on the same tick you really did. If it doesn't, the replay can't be trusted and nothing is shown.
3. It tries three kinds of fixes: moving your whole last tap (cube, ball, orbs), moving only your last release (wave, ship, UFO holds), and moving only your last press. Each one moves one tick at a time until a replay survives, then narrows down to the exact fraction of a tick. The closest fix wins. That's where decimals like `7.21 frames late` or `release 1.40 frames early` come from.
4. If you didn't click near the death, it tries adding a tap or a hold. If you were still holding when you died, it tries adding a release. If one of your real inputs from the last 250 ms is about as close (within half a tick) as an added click or release, the real one wins. The popup says which one it found: `missed click by 0.16 frames` means you didn't click, and `held 0.16 frames too long` means you didn't let go. A `~` before the number means a closer input couldn't be checked, so it may not be exact.

A result only shows if the replay with your real inputs dies on exactly the same tick you did.

The replay runs after you're already dead, so it can't change your attempt.

## Settings (Geode → How Many Frames Off? → settings)

| Setting | Default | What it does |
| --- | --- | --- |
| Enabled | on | Turns the popup on or off |
| Frame window | 4 | Only searches this many frames each way, and only shows misses this small (try 3, 4 or 5) |
| Frames per second | 240 | 240 counts GD physics ticks. Set it to your FPS to count rendered frames |
| Show frame meter | on | Row of boxes. The middle box is your click, the colored box is the click that would have worked |
| Popup time | 1.5 s | How long the popup stays up |
| Only show past % | 0 | No popup when you die before this percent |
| Show milliseconds | off | Says "17.4 ms late" instead of frames |
| Only show for runs of at least % | 0 | Counts from where you started: at 20, 40 to 54 shows nothing, 40 to 87 does |
| Show very far off | on | Turn off to hide the red "very far off" popup |
| Popup size | 1.0 | 0.5 to 2.0 |
| Update automatically | on | Checks this GitHub page for a newer version when you open the main menu (at most every 30 minutes) and installs it. It loads the next time you start GD |
| Show why it can't measure | on | Shows a grey popup with the reason when a death can't be measured |

## Limits

- The player and nearby objects are rewound, but level triggers aren't run again. If the replay can't match your real death, it says "can't measure" instead of guessing.
- Nothing is recorded after you die, so moving objects are assumed to keep going the same way.
- A replay counts as a survive if it lives about 0.2 s past where you died.
- It turns itself off in platformer levels.
- In duals both players are replayed. Normally one click moves both players, so a fix moves or adds the click for both. In 2-player mode only the dead player's clicks are changed.

## Build

You need the Geode SDK (`GEODE_SDK` set), CMake and Visual Studio. Keep the build folder on a short path, because MSVC fails on very long paths:

```powershell
cmake -S . -B C:\fcb -A x64
```

```powershell
cmake --build C:\fcb --config RelWithDebInfo
```

The `.geode` file goes into your Geode mods folder. Or push this folder to GitHub, and the workflow in `.github/workflows/build.yml` builds it for Windows, macOS and Android.

## License

MIT, see [LICENSE](LICENSE). The click splitting is adapted from Click Between Frames, see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
