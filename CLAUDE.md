# FFB Co-op

One Windows launcher, `FFB Co-op.exe`, that sits in a game's folder, works out which co-op-modded
game it is next to, and downloads and starts that game's mod. What it does, and Martin's decisions
about it, are in `docs/SPEC.md`.

## Before anything else

This repo runs on the agent-workflow process (`Magto/agent-workflow`). Read
`docs/agents/START.md` first, then the issue you were given; every project fact the process needs
(board, labels, commands, models) is in `docs/agents/LEAD-CONFIG.md`. A value that is not there is
a stop, not a guess.

Run `tools/doc_rules.sh` and `tools/scan_rules.sh` before you push; both must exit 0.
`tools/install_hooks.sh` installs a pre-push hook that runs them.

## Build and test

Windows only (MSVC via CMake, same toolchain as mewgenics-coop); WSL cannot build it. Builds and tests run in the
`win11-build` VM on magto-mini through `vmbook` (`BUILD_HOST` in `docs/agents/LEAD-CONFIG.md`, #48).

- Configure: `cmake -B build -A x64`
- Build: `cmake --build build --config Release` → `build\Release\FFB Co-op.exe`
- The dev exe is opt-in: configure with `cmake -B build -A x64 -DFFB_BUILD_DEV=ON` to build `FFB Co-op - dev.exe`
  too. It needs the shared dev password at build time, never committed: `FFB_DEV_PASSWORD`, or
  `FFB_DEV_PASSWORD_FILE` naming a file, or `~/.config/coopmods/ffb-dev-password`. With ON and no password the build
  fails. The plain build never needs it. The dev exe is built in the `win11-build` VM by `tools/vm_dev_build.sh`, run
  on magto-mini (#52): it hands the VM the password from magto-mini's `~/.config/coopmods/ffb-dev-password` on ssh's
  standard input for that one build, copies the exe back to `build/unsigned/`, then deletes the VM's build tree and
  searches for the password in the VM's clone `C:\src\ffb-coop` and the profile's `.config` (every file, any age) and
  in every file written during the job under `C:\src`, the user profile and `C:\Windows\Temp`. Files Windows keeps
  locked, such as Windows and Teams caches, are named but not read; the rest of the VM's disk is not searched
  (site/README.md, "Building the dev exe"). This build leaves no copy in the VM. The one the
  Mewgenics ship keeps there, the profile's `.config\coopmods\ffb-dev-password`, is named as known and passes (#88).
- Both exes are signed on magto-mini after the build (`tools/authenticode.py sign`, #71), from `build/unsigned/` into
  `build/Release/`; a publish refuses an unsigned one (site/README.md, "Signing the exe").
- The publish (`tools/publish.py`, `SHIP_CMD`) runs on magto-mini and signs with `~/.config/coopmods/signing.key`
  there (#52); `site/README.md`, "Publishing", says how.
- Unit tests: `ctest --test-dir build -C Release --output-on-failure`
- List registered tests: `ctest --test-dir build -C Release -N`

The version lives in `src/ffb_version.h` only; `res/ffb_coop.rc` and the printed version line both read it.
New tests: one `tests/test_<name>.cpp` using `tests/ffb_test.h`, registered in `tests/CMakeLists.txt` with `add_test`.
