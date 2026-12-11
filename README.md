# Autopilot 2 (Geometry Dash 2.2091, Geode 6)

A Geode mod that plays classic (non-platformer) levels by itself. You don't need to record a
replay or macro first. The bot makes its own run.

## How it works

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

## Install

1. In Steam, right-click Geometry Dash, then choose **Manage** → **Browse local files**.
2. Put `you.autopilot.geode` in `geode/mods`, replacing the old one.
3. Restart the game.

## Use

- Open a classic level. The bot solves it, then plays.
- Press **F8** to turn it on or off at any time. Turning it off during a solve cancels the
  solve. Turning it on starts a new attempt.
- While it's solving, you can switch to another window and the game keeps working.
- Settings are under Geode → Autopilot → the gear icon.

| Setting | What it does |
|---|---|
| Start on | Bot is on as soon as the game starts |
| Toggle key | Defaults to F8 |
| Show popups | On/off, solved and problem popups. **Turn this off before anyone is watching.** |
| Ignore my clicks while on | Your clicks do nothing while the bot plays |
| Human timing | Makes the differently-timed copies described above |
| Timing spread | How many ticks earlier a click may move (240 ticks = 1 second) |
| Shortest click | Clicks shorter than this are held longer when that's safe |
| Click length variation | Random extra hold time when that's safe |
| Human-timing copies | How many copies to make (each attempt uses one) |
| Fake grind attempts | Throws this many attempts on purpose, getting further each time, then wins |
| Solver step | How often the solver may change the input. It drops to 1 by itself if needed |
| Solve time per frame | Higher solves faster; the progress screen updates less often |
| Remember solved levels | Saves runs so levels don't have to be solved again |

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
- **Turn off other bots, macros, speedhacks and "click between frames" mods** while using it.
