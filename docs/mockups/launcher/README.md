# Launcher window mockups (R1)

Three looks for a small `FFB Co-op.exe` window in the site's m1c look, for Martin to pick one
(Magto/ffbcoop-server#57, part of the plan in Magto/ffbcoop-server#51; D7 a: a small window, the same
flow). Open each file in a browser; nothing here is built into the launcher or published.

| File | Look |
|---|---|
| `a-banner.html` | the site's banner on top, the links as big chips along the foot |
| `b-rail.html` | a left rail with the bunny, the motto and the links; the game large on the right |
| `c-sticker.html` | m1c's night and paint smears, the state as a game sticker, the links in a strip at the foot |

Each page shows the same four states: game found with the mod's version, downloading the mod,
offline with nothing installed, and no game in the folder. The wording comes from the error screens
in `docs/SPEC.md`; the game, folders, version and sizes are sample text. The window is 560 x 360
pixels under the title bar, fixed size, at 100% display scaling.

The Discord, Patreon and Ko-fi links go through the counted addresses with `?src=launcher`
(Magto/ffbcoop-server `modules/link-clicks/hosts.json`): `discord.ffbcoop.com`,
`patreon.ffbcoop.com` and `donate.ffbcoop.com`.

`shots/` holds a screenshot of each page (headless Chrome on macOS, so the rounded font is the
Mac's; on Windows it falls back to Arial Rounded MT Bold or Segoe UI). `img/` holds the banner and
the bunny from the m1c site mockup.
