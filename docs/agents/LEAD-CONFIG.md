# LEAD-CONFIG — the project facts the shared process needs

The process this project runs on lives in `Magto/agent-workflow`: the `am-lead` and `am-worker`
skills, the reviewer, test-reviewer, miner and steward briefs, and the optional modules. Those
files name no project. Every `<KEY>` they use is a value in this file.

**A value that is not here is a stop, not a guess.** A session that needs a key it cannot find
says which key it needs and stops. Nobody infers a board id, a label name or a command from the
tree. A row that reads `unknown — needs Martin` is a stop too, until Martin fills it.

Adopted 2026-09-25 (#1), modelled on `Magto/mewgenics-coop`'s config.

## Repo

| Key | Value |
|---|---|
| `REPO` | `Magto/ffb-coop` |
| `DEFAULT_BRANCH` | `main` |
| `MAC_CLONE` | `magto-mini: /Volumes/dev/projects/ffb-coop` — the folder Ledung starts this project's sessions in on the work host (`WORK_HOST`), in the site file's `PROJECTS_DIR` there; worktrees under its `.claude/worktrees/` (#48). Was `none` (Martin, 2026-09-25, PR #13) |
| `WIN_CLONE` | `none` — only the windows-runner reads it, and `MODULE_WINDOWS_RUNNER` is off (#48). Builds use the VM's own clone, named in `BUILD_HOST`. Was `C:\Users\marti\claude-project\ffb-coop` on the old Tubal-Cain, retired 2026-11-17 |
| `SESSION_GROUP` | `ffb-coop` — no agent-manager group of that name yet: ffb-coop's sessions run in the `mewgenics-coop` group under the same lead, which runs both projects (Martin 2026-10-07 11:19: "You are the lead for ffb-coop as well, all things conserning the mod will you be the one handeling I belive.") |

## Board

| Key | Value |
|---|---|
| `BOARD_NUMBER` | `10` (FFB Co-op) |
| `BOARD_OWNER` | `Magto` |
| `BOARD_PROJECT_ID` | `PVT_kwHOAPRvas4BkpXy` |
| `STATUS_FIELD_ID` | `PVTSSF_lAHOAPRvas4BkpXyzhjZPTc` |
| `STALE_HOURS` | `24` — a card with no live session and nothing newer is stale |
| `COLUMNS` | in order: Triage `ed65a4a7` · Ready `8924c3ea` · In progress `15317a18` · Testing on Windows `dcd03263` · Done `add91a45` |

## Intake

| Key | Value |
|---|---|
| `ISSUE_FORMS_DIR` | `.github/ISSUE_TEMPLATE/` (`bug.yml`, `feature.yml`, `finding.yml`; blank issues disabled; `tools/issue_forms_check.py` checks them) |
| `ISSUE_FORM_HEADINGS` | Summary · Repro and evidence / What and why / What was observed, and where · Done looks like · Log check · Out of scope (not on a finding) · FFB Co-op version · Files or symbols involved · Read these · Needs game test · Proposed resolution (findings) |
| `TYPE_LABELS` | `type/bug`, `type/feature`, `type/finding` — exactly one per issue |
| `AREA_LABELS` | `area/launcher`, `area/update`, `area/server`, `area/tooling`, `area/docs` — exactly one per issue |
| `STATUS_LABELS` | `status/triage`, `status/ready`, `status/by-design`, `status/needs-game-test` |

## Tracking issues

GitHub pins at most three issues per repository, so `Metrics log` is on the board but not pinned.

| Key | Value |
|---|---|
| `STEWARD_LOG_TITLE` | `Steward log` (issue #8, pinned) |
| `MINER_LOG_TITLE` | `Miner log` (issue #9, pinned) |
| `MAIN_BUILDS_TITLE` | `Main builds` (issue #10, pinned) |
| `METRICS_LOG_TITLE` | `Metrics log` (issue #12, not pinned — see above) |
| `MINER_INTERVAL_DAYS` | `10` |
| `METRICS_INTERVAL_DAYS` | `7` |

## Sprint

This project runs continuous flow: `SPRINTS` is `off`, so there is no sprint goal, no sprint issue
and no not-this list, and the Ready bar keeps its plain shape. The other three keys are unused
until it is turned on.

| Key | Value |
|---|---|
| `SPRINTS` | `off` (continuous flow) |
| `SPRINT_LENGTH_DAYS` | n/a |
| `SPRINT_ISSUE_TITLE` | n/a |
| `SPRINT_LABEL` | n/a |

## Docs

| Key | Value |
|---|---|
| `RULES_FILE` | `docs/agents/RULES.md` |
| `START_FILE` | `docs/agents/START.md` |
| `BY_DESIGN_FILE` | `docs/agents/BY-DESIGN.md` |
| `TESTING_FILE` | `docs/agents/TESTING.md` |
| `CHANGELOG_FILE` | `docs/CHANGELOG.md` |
| `BEHAVIOUR_LOG_FILE` | `docs/BEHAVIOUR-LOG.md` |
| `SPEC_FILE` | `docs/SPEC.md` — what FFB Co-op.exe does; not a process key, listed so nobody looks for it elsewhere |
| `CLASS_RULE` | `none yet` — `RULES.md` is empty; only `VERDICT_OWNER` adds a rule (Martin, 2026-09-25, PR #13) |

## Gates and commands

| Key | Value |
|---|---|
| `DOC_RULES_CMD` | `tools/doc_rules.sh` |
| `SCAN_RULES_CMD` | `tools/scan_rules.sh` |
| `METRICS_CMD` | `tools/metrics.sh` — run it as `PROJECT_OWNER=Magto PROJECT_NUMBER=10 STALE_HOURS=24 METRICS_SINCE=<UTC time of the newest comment on METRICS_LOG_TITLE> tools/metrics.sh Magto/ffb-coop 7`; without `METRICS_SINCE` it counts the last 7 days. An unchanged copy of `templates/tools/metrics.sh` in `PROCESS_REPO` (#78) |
| `LOGCHECK_TAGS_CMD` | `tools/logcheck_tags.sh` — every TAG an open issue's Log check field names exists in `SOURCE_PATHS`; `#N: TAG not found`, exit 1 on any, exit 2 without `gh`. Not a ship gate. The closed-issue `EXERCISED #N` check is rule 1 of `SCAN_RULES_CMD` |
| `DOC_RULES_CHECK` | `doc-rules` — the one check name (`.github/workflows/doc-rules.yml`); it runs both scripts and `tools/issue_forms_check.py` |
| `SHIP_CMD` | `tools/publish.py` (added by #7; Martin, 2026-09-25, PR #13) — it must run `DOC_RULES_CMD` and `SCAN_RULES_CMD` and refuse on a non-zero exit. It runs on magto-mini with `/Volumes/dev/venvs/ffb-coop-publish/bin/python` and signs with magto-mini's `~/.config/coopmods/signing.key`, which Martin places himself (#52; Martin, Ledung question #1516 on magto-mini, 2026-11-30 21:44: "a — The Mac mini for both"; site/README.md, Publishing). The public exe it publishes comes from `tools/vm_release_build.sh` (#76), the dev exe it publishes with `--dev` from `tools/vm_dev_build.sh`; `tools/authenticode.py sign` signs each in between, on magto-mini (#71) |
| `BUILD_CMD` | `cmake --build build --config Release` (from #2's Done looks like), after `cmake -B build -A x64` in a fresh tree — run in the `win11-build` VM's clone through `vmbook` (`BUILD_HOST`), never on magto-mini; use the BuildTools copy, `C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe` (#48's run, 2026-11-30) |
| `TEST_CMD` | `ctest --test-dir build -C Release [-R <test>]`, `ctest.exe` from the same BuildTools folder, in the same VM clone and the same `vmbook` booking as the build |
| `TEST_LIST_CMD` | `ctest --test-dir build -C Release -N` — the "Total Tests:" count |
| `LOOPBACK_CMD` | `none` — FFB Co-op.exe has no two-peer behaviour; the spec's tests are unit and by hand (`docs/SPEC.md`, Testing) |
| `LOOPBACK_MANUAL_STEPS` | n/a |
| `TEST_TIERS` | `code`, `manual` — lowest that can prove the fix |
| `SOURCE_PATHS` | `src/`, `tools/` |
| `TEST_PATHS` | `tests/` |

## Sessions

| Key | Value |
|---|---|
| `SESSION_CEILING` | `10` |
| `SESSION_SHARE` | `1` |
| `QDESK_URL` | `https://claude.ai/artifact/8U7kK973TfhRQ3eQSdaQVL` — the shared Question Desk page (agent-workflow v84): questions to Martin are written there as `ffb-coop-Q<n>` docs with `repo` `Magto/ffb-coop`, answers read from it. The same lead runs mewgenics-coop and ffb-coop (Martin 2026-10-07 11:19) |
| `WORKER_MODEL` | Opus |
| `REVIEWER_MODEL_SRC` | Fable |
| `REVIEWER_MODEL_DOCS` | Sonnet |
| `TEST_REVIEWER_MODEL` | Opus |
| `STEWARD_MODEL` | Sonnet |
| `MINER_MODEL` | Sonnet |
| `METRICS_MODEL` | Sonnet |
| `LOG_TRIAGE_MODEL` | n/a (module off) |
| `ESCALATION_MODEL` | Fable |
| `FULL_MCP_TOKEN` | `~/.config/agent-manager/full-mcp-once` |
| `AM_TMUX_SOCKET` | per lead machine: **WSL on Tubal-Cain** `/tmp/tmux-1000/agentmgr` (`ls /tmp/tmux-$(id -u)/`) · **Mac** not measured yet — a lead on the Mac stops on this key until it is filled. The lead types into a pane only on `OWNER`'s word; panes are `am_<session id>` |

`SESSION_CEILING` is the machine's ceiling, the same `10` as mewgenics-coop's LEAD-CONFIG (Martin 2026-09-30 08:42: "Feel free to set the maximum sessions to 10 now until I say something different"), not a separate five for this project. `SESSION_SHARE` is this project's guaranteed slots on the machine (agent-workflow v43); mewgenics-coop holds `3`. Both cells are read by `burst-ok`, so they hold the bare value only.

## Modules

| Key | Value |
|---|---|
| `MODULE_WINDOWS_RUNNER` | **off** since #48 (Martin, Ledung question #1506 d4 "a — The win11-build VM on the Mac mini (recommended)", magto-mini, 2026-11-30 20:52, Decision on Magto/ffbcoop-server#80). Builds and tests run in the `win11-build` VM through `vmbook` (`BUILD_HOST`), and nothing here needs a runner session: `LOOPBACK_CMD` is `none`, and a `manual` step is Martin's by hand (`WORK_HOST_BOUND`). Was on, with the windows-runner on the old Tubal-Cain, retired 2026-11-17 |
| `BUILD_HOST` | `win11-build` — the site file's `WINDOWS_BUILD` role, a Windows 11 VM on magto-mini (`/Volumes/dev/projects/agent-workflow/site/SITE.md`, Resource: win11-build), reached only through its `USE`: `/Volumes/dev/projects/mini-vms/tools/vmbook run --who "FFB Co-op/<session>" --what "<job>" --est <min> -- /Volumes/dev/projects/mini-vms/tools/win11-ssh '<cmd>'`, from magto-mini, one heavy job at a time (the rules: the booking contract in the mini-vms project, which SITE.md's `CONTRACT` row names). The VM's clone is `C:\src\ffb-coop` (a clone of this repo; the VM's shell over `win11-ssh` is PowerShell); a job fetches and checks out the commit it builds there first. Never copy a secret into or out of the VM (#48) |
| `RUNNER_MODE` | n/a — `MODULE_WINDOWS_RUNNER` is off |
| `WIN_CLONE_WSL` | n/a — `MODULE_WINDOWS_RUNNER` is off |
| `RUNNER_LOCAL_TOOLS` | n/a — `MODULE_WINDOWS_RUNNER` is off |
| `RUNNER_SESSION` | n/a — `MODULE_WINDOWS_RUNNER` is off |
| `RUNNER_START_CMD` | n/a — `MODULE_WINDOWS_RUNNER` is off |
| `RUNNER_BRIDGE_CMD` | n/a — `MODULE_WINDOWS_RUNNER` is off |
| `RUNNER_LOCK` | n/a — `MODULE_WINDOWS_RUNNER` is off; `vmbook`'s queue keeps one heavy job at a time in the VM |
| `RUNNER_STALE_MIN` | n/a — `MODULE_WINDOWS_RUNNER` is off |
| `RUNNER_MODEL` | n/a — `MODULE_WINDOWS_RUNNER` is off |
| `MODULE_LOG_TRIAGE` | **off** |
| `MODULE_SYMBOL_INDEX` | **off** |
| `MODULE_WORK_HOST` | **on** since #48 (agent-workflow's `modules/work-host`; Martin, Ledung question #1506 d4 "a" and d5 "a — Cards 0–3 in the launcher repo (Magto/ffb-coop), #80 as the umbrella here, and start now (recommended)", magto-mini, 2026-11-30 20:52, Decision on Magto/ffbcoop-server#80) |
| `WORK_HOST` | `site` — the computer the Roles `WORK_HOST` row of `/Volumes/dev/projects/agent-workflow/site/SITE.md` names, `magto-mini` today: Ready work, builds, tests and merges run there |
| `WORK_HOST_BOUND` | Windows builds and tests, the revert check among them → `WINDOWS_BUILD` (the `win11-build` VM on magto-mini, through `vmbook`, as `BUILD_HOST` says) · the dev exe build → `WINDOWS_BUILD` too, only through `tools/vm_dev_build.sh` run on magto-mini, which hands the VM the dev password from magto-mini's `~/.config/coopmods/ffb-dev-password` for that one build and sweeps it out after (#52) · the signed publish (`SHIP_CMD`, public and `--dev`) → magto-mini itself, never the VM (#52; Martin, Ledung question #1516 on magto-mini, 2026-11-30 21:44: "a — The Mac mini for both") · the `manual` tier's steps by hand on Windows → `PLAYS` (Martin, on tubal-cain) |

## Humans and approvals

Process v27. Who may say yes to what, and how that yes reaches the session that acts.

| Key | Value |
|---|---|
| `HUMANS` | `single` — Martin runs the project from the lead pane |
| `OWNER` | `Martin` (key `owner`) |
| `CHAT_CHANNEL` | Matrix via `ask-martin` (`ask-martin ask` / `notify`, and the PreToolUse gate) |

**`single`.** The lead is `OWNER`'s voice to the agents. `OWNER`'s word in the lead pane — typed, or
an option picked from a multiple-choice prompt — is authoritative for every row below, design and
outward actions alike. The lead records it verbatim with its time on the issue or PR in the same
step, and a worker acts on the relay with no quote check and no second ask. Every row is `OWNER` ·
`relay`.

| Row (key) | Action | Decider | Channel |
|---|---|---|---|
| `DESIGN_DECIDER` | a design or scope decision a worker is blocked on; a Done-looks-like bullet dropped or changed | `OWNER` | `relay` |
| `READY_MOVER` | Triage → Ready | `OWNER` | `relay` |
| `MERGER` | merge a PR | `OWNER` | `relay` |
| `PUSHER` | push anywhere but the session's own `am/<name>` branch: the default branch, a tag, a force push, someone else's branch | `OWNER` | `relay` |
| `SHIPPER` | ship or publish: a release, `<SHIP_CMD>`, a package, a public artifact or page | `OWNER` | `relay` |
| `DELETER` | delete: a branch not the session's own, an issue, a release, data, a published artifact | `OWNER` | `relay` |
| `VERDICT_OWNER` | rule and practice verdicts | `OWNER` | `relay` |
| `REVIEW_POSTER` | posting an approving or change-requesting review | `OWNER` | `relay` |

## Process

| Key | Value |
|---|---|
| `PROCESS_REPO` | `Magto/agent-workflow` |
| `PROCESS_VERSION_FILE` | `docs/VERSION` in `Magto/agent-workflow` (v27) |
