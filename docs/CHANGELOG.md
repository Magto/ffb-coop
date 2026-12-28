# Changelog

Player-facing changes to FFB Co-op.exe, newest first. One bullet per change, ending with the issue it
closes.

## Unreleased

- When a virus scanner blocks a launcher update, FFB Co-op.exe says so, and says that the old version is still running, instead of "the new exe would not start (error 225)". (#75)
- Report a bug also takes your user and computer names out of logs written in Windows' ANSI code page (cp1252 on a Swedish or English PC). (#59)
- FFB Co-op.exe starts They Are Billions co-op: put it next to `TheyAreBillions.exe` and it downloads the mod into `FFB Co-op\` and starts it, and updates it on every start. It needs v4, and v3 updates itself to v4 first. (#67)
- FFB Co-op.exe is v4 (4.0.0), and v3 updates itself to it on its next start. New since v3: Report a bug sends your logs from the `FFB Co-op` folder, a download that stalls is finished from the mirror dl.ffbcoop.com, a signed file meant for another address or an old games.json is refused, and They Are Billions co-op is trusted, ready for when the game is added to the list. (#66)
- FFB Co-op.exe switches to the download mirror dl.ffbcoop.com on its own when a download from ffbcoop.com stalls (nothing for 15 seconds, at the start or halfway through a file), and finishes the update from there; the files are checked against the same signature and sha256 as before. It no longer tries coopmods.com, and the console names the host each file came from. (#64)
- FFB Co-op.exe has Report a bug: double-click `Report a bug.cmd` in the `FFB Co-op` folder (or start `FFB Co-op.exe --report`), tick the logs to send, write what happened, and it sends them with your user and computer names taken out and shows a code to paste into your bug report on Discord, already on the clipboard. Nothing is sent until you press Enter, and Q quits. (#51)
- FFB Co-op - dev.exe 3.0.2 signs in to the dev channel with its current password, so it no longer stops at "ffbcoop.com refused the dev password (HTTP 401)". A 3.0.1 that is refused cannot update itself to it: download 3.0.2 by hand once. (no issue)
- FFB Co-op - dev.exe starts They Are Billions co-op: put it next to `TheyAreBillions.exe` and it downloads the mod into `FFB Co-op dev\` and starts it, and updates it on every start. The mod's manifest is signed with the They Are Billions co-op key, which may sign that game's manifest and nothing else; FFB Co-op.exe trusts the key too, and lists the game once it has been tested on the dev channel. (Refs #23)
- FFB Co-op.exe refuses a signed games.json or game manifest meant for another address -- another game's manifest, or the dev channel's games.json -- a file signed by a key that may not sign it (a game's own key signs only its own game's manifest), and a games.json that names an older launcher than the one running (an old file served again). Each is one warning line, nothing is updated or downloaded, and the installed version starts. (#23)
- FFB Co-op.exe is v3 (3.0.0): the public launcher gets the new transparent FFB icon and downloads from ffbcoop.com first; v2 updates itself to it. (#39)
- FFB Co-op - dev.exe 2.0.3 has the new transparent FFB icon, by Jals: the rainbow-horned bunny over "FFB" with no blue square behind it, sharp at every size. FFB Co-op.exe stays 2.0.0 and gets it with its next release.
- FFB Co-op.exe and FFB Co-op - dev.exe have the new FFB icon: the rainbow-horned bunny over "FFB", in Explorer, on the taskbar and in shortcuts. (#39)
- FFB Co-op - dev.exe 2.0.1 updates itself again: the dev channel names its downloads where 2.0.1 sends the dev password, so it no longer stops at "the server answered HTTP 401" and "Could not reach coopmods.com". (#35)
- FFB Co-op.exe downloads from ffbcoop.com, and from coopmods.com only when ffbcoop.com cannot be reached, so players whose internet provider blocks coopmods.com no longer need a VPN. Its messages now say ffbcoop.com. (#35)
- FFB Co-op.exe v2 keeps the mod on a genuine Steam copy: it starts the game with its Steam app id set, so the game no longer restarts itself through Steam without co-op. Mewgenics no longer needs a `steam_appid.txt` next to it. (#28)
- FFB Co-op.exe is v1: the first numbered release, and the first that checks signatures. Its window title says "FFB Co-op v1", and the 0.1.0 preview updates itself to it. Later releases are v2, v3, … (#24)
- FFB Co-op.exe only trusts files signed by the FFB co-op key: a games.json or a game's manifest from coopmods.com without a valid signature is refused with a one-line warning, nothing is updated or downloaded, and the installed version starts. (#21)
- FFB Co-op.exe starts the game with co-op: put it next to the game's exe and run it. It downloads the mod into `FFB Co-op\` and starts it, passing on any arguments you gave it. Offline, it starts the version already installed with a one-line warning. Settings start fresh: nothing is copied from an existing Mewgenics co-op install. (#6)
- FFB Co-op.exe updates itself: when coopmods.com has a newer version it downloads it, checks it, replaces itself and restarts with the same arguments. A failed update is skipped with a one-line warning. (#5)
