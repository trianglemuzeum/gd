# Autopilot 2.6 (Geometry Dash 2.2091, Geode 6)

A Geode mod with assists that make hard parts easier, plus an Autopilot that can play classic
levels by itself.

## Assists

Press **F7** in a level (or use the gear button on the pause screen) to open the settings.

| Key | Assist |
|---|---|
| **Q** (hold) | **Straight fly.** Ship, wave, UFO and swing hold the height they were at when you pressed it. The UFO bobs a little, because every tap is a full hop. |
| (automatic) | **Wave assist.** Default style is **60fps snap**: in wave, your clicks reach the game on the edges of a 60fps frame (every 4th tick), the same way they do when you play at 60fps, so spam zig-zags come out even and straight. The game still runs and draws at your real fps. A tap shorter than a frame still counts. The feel can be set from 30 to 120 fps. The other style, **Even spam**, replaces your spam with an even, faster zig-zag (25 clicks a second by default). |
| (automatic) | **4x ship feel.** The ship moves up and down as if the level were at 4x: over the same distance it rises and falls like it would at 4x, so straight flying is easier and you get more time to correct. Heights, the level and the music are unchanged. Steep ship parts at slow speeds can't climb as steeply, so set it to Off (or 2x or 3x) if a part needs that. Does nothing in levels already at that speed, and never touches Autopilot. |
| (automatic) | **Ship spam assist (light).** When you spam in ship, uneven clicks are smoothed a little so it bobs less. It still reacts to every click straight away. |
| (automatic) | **Click leniency.** Let go up to about 25 ms before an orb or a landing and the click still counts. Set it in ticks, or 0 to turn it off. |
| **E** | **Slow motion** on/off. The music slows down with it. Speed is in the settings. |
| **F** | **Freeze** the level. Then **G** moves it one tick (1/240 s) at a time. |
| **F8** | **Autopilot** on/off. |

In the settings:

- **Hitbox size:** shrinks your hitbox against spikes, saws and other hazards (100% is
  normal). Blocks are unchanged.
- **Show hitboxes,** always or only after you die. With a smaller hitbox your real one is
  drawn in green.
- **Status line:** a small line in the top-left of a level showing what's on. Turn it off before
  recording.

The assists work in normal mode too, so completions made with them count like any other.
They only apply when you play yourself, never to Autopilot.

If you open a level and don't see the status line in the top-left corner, the mod isn't
loading. Check that Geode is version 6.1 or newer.

## Autopilot

### How it works

1. **Solve.** The first time the bot plays a level, the screen goes black and the sound goes
   off while it solves. It runs the level with the game's own engine, one tick at a time, and
   saves the game state the way practice checkpoints do. When an input dies it rewinds and tries
   another. Moving objects, triggers and portals behave exactly as in a real attempt.
2. **Check.** It replays the run from a real restart. If that dies anywhere, it searches that
   part again.
3. **Human timing.** It makes a few copies of the run with clicks moved a bit earlier and held a
   bit longer. A change is kept only if the game ends up in exactly the same spot afterwards,
   and each copy is checked from a restart.
4. **Play.** Every attempt replays one of the checked copies, so there's almost no lag and the
   result is the same every time.

Solved runs are saved, so the next time you open the level it plays straight away. If the
level gets updated, it's solved again automatically.

### Install

1. In Steam, right-click Geometry Dash, then choose **Manage** → **Browse local files**.
2. Put `you.autopilot.geode` in `geode/mods`, replacing the old one.
3. Restart the game.

### Use

- Press **F8** in a classic level. The bot solves it, then plays. Press **F8** again to turn it
  off at any time. Turning it off during a solve cancels the
  solve. Turning it on starts a new attempt.
- While it's solving, you can switch to another window and the game keeps working.
- Settings are under Geode → Autopilot → the gear icon.

| Setting | What it does |
|---|---|
| Autopilot on when the game starts | Off by default; turn on to have it play by itself straight away |
| Toggle key | Defaults to F8 |
| Show popups | On/off, solved and problem popups. **Turn this off before anyone is watching.** |
| Ignore my clicks while on | Your clicks do nothing while the bot plays |
| Pause other mods while it plays | On by default. Switches off other mods' physics hooks (Click Between Frames, noclip, speed hacks, practice fixes) while Autopilot runs, and back on after |
| Click sounds | The bot's clicks make real click sounds (the astra pack from Cadence). On by default |
| Click sounds for your clicks | Plays the same sounds when you click yourself. Off by default |
| Click volume | 0 to 100%, 80% by default |
| Human timing | Makes the differently-timed copies described above |
| Timing spread | How many ticks earlier a click may move (240 ticks = 1 second) |
| Shortest click | Clicks shorter than this are held longer when that's safe |
| Click length variation | Random extra hold time when that's safe |
| Human-timing copies | How many copies to make (each attempt uses one) |
| Fake grind attempts | Throws this many attempts on purpose, getting further each time, then wins |
| Solver step | How often the solver may change the input. It drops to 1 by itself if needed |
| Solve time per frame | Higher solves faster; the progress screen updates less often |
| Remember solved levels | Saves runs so levels don't have to be solved again |

### Click sounds

The click sounds are the astra pack from Cadence: 50 press sounds and 29 release sounds, in the
game folder under `geode/config/you.autopilot/clicks`. Each click picks a random one (never the
same one twice in a row) with a tiny pitch and volume change, the same way Cadence plays them.
To use a different pack, replace those files with your own WAV files named `down_*.wav` (or
`press*.wav`) and `up_*.wav` (or `release*.wav`), then reopen the level.

## Good to know

- **Solving takes a while on hard levels.** Easy levels take seconds. Extreme demons can take
  many minutes, maybe much longer. The progress screen shows how far it has got.
- **No safe mode.** Anything it beats saves to your account like a normal completion. Botted
  stats are what get accounts leaderboard-banned, so use an alt account if that matters.
- Solving restarts the level many times, so your attempt count on that level goes up.
- **Platformer levels and practice mode aren't supported.** The bot stays off in them.
- The Geode log (`geode/logs` in the game folder) shows the solve's progress and any problems.
  Send the newest log file when something goes wrong.

## Troubleshooting

- **"couldn't get past X%" or "got stuck":** send the log. It means the search ran out of ideas
  at that spot.
- **"run stopped working, solving again":** a saved run didn't replay the same way. Send the
  log if it keeps happening.
- **Other mods:** while Autopilot runs, it switches off other mods' hooks on the game's physics
  (Click Between Frames, noclip, speed hacks, practice fixes) and switches them back on after.
  Before solving, it checks that the game plays the same way twice, and tests each way of saving
  and loading the game until it finds one that gives back exactly the same game. If none does, it
  rewinds by restarting the level (slower, but always right). If it says the game doesn't play
  the same way twice, turn off the mods it names and try again.
