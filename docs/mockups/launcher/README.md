# Launcher window mockups (R1)

Three looks for a small `FFB Co-op.exe` window in the site's m1c look, for Martin to pick one
(Magto/ffbcoop-server#57, part of the plan in Magto/ffbcoop-server#51; D7 a: a small window). Open
each file in a browser; nothing here is built into the launcher or published.

**One launcher, many games** (Martin, 2026-11-30 20:12, on Magto/ffb-coop#47): one `FFB Co-op.exe`,
kept anywhere, serves every game it finds, so it no longer sits in a game's folder. Each game's mod
files stay next to that game, in a `FFB Co-op` folder in the game's folder, for now.

| File | Look |
|---|---|
| `a-banner.html` | the site's banner on top, the games as a list, the links as big chips along the foot |
| `b-rail.html` | a left rail with the bunny, the motto and the links; the list of games on the right |
| `c-sticker.html` | m1c's night and paint smears, each game a sticker, the links in a strip at the foot |

Each page shows the same four states: games found with their mod versions, a mod update
downloading, offline, and no game found. The games are found in the PC's Steam libraries, and
"Locate" adds one kept elsewhere. The games, folders, versions and sizes are sample text; They Are
Billions shows how a game looks whose co-op mod is not out yet. The window is 640 x 440 pixels under
the title bar, fixed size, at 100% display scaling.

The Discord, Patreon and Ko-fi links go through the counted addresses with `?src=launcher`
(Magto/ffbcoop-server `modules/link-clicks/hosts.json`): `discord.ffbcoop.com`,
`patreon.ffbcoop.com` and `donate.ffbcoop.com`.

`shots/` holds a screenshot of each page (headless Chrome on macOS, so the rounded font is the
Mac's; on Windows it falls back to Arial Rounded MT Bold or Segoe UI). `img/` holds the banner, the
bunny and the Mewgenics art from the m1c site mockup.
