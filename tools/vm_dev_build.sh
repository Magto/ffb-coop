#!/usr/bin/env bash
# vm_dev_build.sh -- build FFB Co-op - dev.exe in the win11-build VM, from magto-mini (#52; Martin, Ledung question
# #1516 on magto-mini, 2026-11-30 21:44: "a — The Mac mini for both").
#
#     tools/vm_dev_build.sh [--commit <sha or ref>] [--est <minutes>] [--who <session>]
#
# Run it on magto-mini, from this clone or a worktree of it. The commit (default HEAD) must be on origin: the VM's
# clone fetches it from there. In one vmbook booking (BUILD_HOST in docs/agents/LEAD-CONFIG.md) it:
#   1. sends tools/vm_dev_build.ps1 to the VM over win11-ssh, with the dev password as its standard input: the VM
#      builds the dev exe in a throwaway worktree, C:\src\ffb-coop-devbuild, with -DFFB_BUILD_DEV=ON;
#   2. copies the exe back to build/unsigned/FFB Co-op - dev.exe here, checked against the VM's sha256, where
#      `python tools/authenticode.py sign --dev` finds it (#71); an older one there or in build/Release is deleted first;
#   3. always, built or not, sends tools/vm_dev_sweep.ps1 the same way: it deletes the worktree, then searches for the
#      password in the VM's clone C:\src\ffb-coop and the profile's .config (every file, any age) and in the files
#      written during the job under C:\src, the user profile and C:\Windows\Temp (exit 1 if one holds it, but for the
#      Mewgenics ship's own .config\coopmods\ffb-dev-password, which it names as KNOWN, #88). Files Windows
#      keeps locked, such as Windows and Teams caches, are named but not read; the rest of the VM's disk is not searched.
#
# The password is read from FFB_DEV_PASSWORD_FILE, else ~/.config/coopmods/ffb-dev-password: one line, mode 600. It
# only ever travels as ssh's standard input -- never on a command line, in a file in the VM, in this script's output
# or in vmbook's log. Exit 0 only when the build, the copy and the sweep all passed.
set -u

here=$(cd "$(dirname "$0")" && pwd)
repo=$(dirname "$here")
vmtools=${FFB_VM_TOOLS:-/Volumes/dev/projects/mini-vms/tools}
vmbook=$vmtools/vmbook
vmssh=$vmtools/win11-ssh
pwfile=${FFB_DEV_PASSWORD_FILE:-$HOME/.config/coopmods/ffb-dev-password}
exe_vm='C:\src\ffb-coop-devbuild\build\Release\FFB Co-op - dev.exe'
exe_here="$repo/build/unsigned/FFB Co-op - dev.exe"
exe_signed="$repo/build/Release/FFB Co-op - dev.exe"

die() { echo "vm_dev_build: $*" >&2; exit 2; }

commit=HEAD est=20 who=vm_dev_build booked=""
while [ $# -gt 0 ]; do
    case "$1" in
        --commit) commit=${2:?--commit needs a value}; shift 2 ;;
        --est) est=${2:?--est needs a value}; shift 2 ;;
        --who) who=${2:?--who needs a value}; shift 2 ;;
        --booked) booked=${2:?}; shift 2 ;;   # internal: already inside the vmbook booking, building this sha
        -h|--help) sed -n '2,21p' "$0"; exit 0 ;;
        *) die "unknown argument $1 (see --help)" ;;
    esac
done

# The password file: present, one non-empty line, readable by its owner only. Its content is never echoed.
[ -f "$pwfile" ] || die "no dev password at $pwfile (set FFB_DEV_PASSWORD_FILE or put it at ~/.config/coopmods/ffb-dev-password)"
[ -r "$pwfile" ] || die "cannot read the dev password file $pwfile"
mode=$(stat -f %Lp "$pwfile" 2>/dev/null || stat -c %a "$pwfile")
case "$mode" in *00) ;; *) die "$pwfile is readable by others than its owner (mode $mode) -- chmod 600 it" ;; esac
[ "$(grep -c . "$pwfile")" = 1 ] || die "$pwfile must hold the password on exactly one line"

# The PowerShell file at $1 with @KEY@ placeholders filled in, as -EncodedCommand wants it (UTF-16LE, base64).
encoded() {
    local text=$1; shift
    while [ $# -gt 0 ]; do text=${text//"@$1@"/$2}; shift 2; done
    printf '%s' "$text" | iconv -f UTF-8 -t UTF-16LE | base64 | tr -d '\n'
}
# The VM's ssh shell is PowerShell itself, which reports any failing command as exit 1; `exit $LASTEXITCODE` hands
# the script's own code (3, 6, 7, 8, a build's) through to here.
vm_ps() { "$vmssh" "powershell -NoProfile -NonInteractive -EncodedCommand $1; exit \$LASTEXITCODE"; }

if [ -z "$booked" ]; then
    git -C "$repo" fetch -q origin || die "git fetch origin failed"
    sha=$(git -C "$repo" rev-parse --verify --quiet "$commit^{commit}") || die "$commit is not a commit here"
    [ -n "$(git -C "$repo" branch -r --contains "$sha" 2>/dev/null | grep 'origin/')" ] \
        || die "$sha is not on origin; push it first (the VM fetches it from there)"
    [ -x "$vmbook" ] && [ -x "$vmssh" ] || die "no vmbook or win11-ssh in $vmtools (set FFB_VM_TOOLS)"
    exec "$vmbook" run --who "FFB Co-op/$who" --what "dev exe build" --est "$est" -- "$here/$(basename "$0")" --booked "$sha"
fi

# Inside the booking.
sha=$booked
case "$sha" in *[!0-9a-f]*|"") die "--booked wants a full commit sha" ;; esac
since=$(date -u -r $(( $(date +%s) - 600 )) +%Y-%m-%dT%H:%M:%SZ 2>/dev/null \
        || date -u -d "@$(( $(date +%s) - 600 ))" +%Y-%m-%dT%H:%M:%SZ)
log=$(mktemp "${TMPDIR:-/tmp}/vm_dev_build.XXXXXX")
trap 'rm -f "$log" "$exe_here.part"' EXIT
rm -f "$exe_here" "$exe_signed"   # an exe left from an earlier build is never taken for this one's

echo "vm_dev_build: building $sha in win11-build"
vm_ps "$(encoded "$(cat "$here/vm_dev_build.ps1")" SHA "$sha")" < "$pwfile" | tee "$log"
build_rc=${PIPESTATUS[0]}
copy_rc=1
want=$(sed -n 's/^SHA256 \([0-9a-f]\{64\}\).*/\1/p' "$log" | tail -1)
if [ "$build_rc" = 0 ] && [ -n "$want" ]; then
    mkdir -p "$(dirname "$exe_here")"
    vm_ps "$(encoded "\$ProgressPreference='SilentlyContinue'; [Convert]::ToBase64String([IO.File]::ReadAllBytes('$exe_vm'))")" < /dev/null \
        | tr -d '\r\n' | base64 -D > "$exe_here.part" 2>/dev/null
    got=$(shasum -a 256 "$exe_here.part" | cut -d' ' -f1)
    if [ "$got" = "$want" ]; then
        mv -f "$exe_here.part" "$exe_here" && copy_rc=0
        echo "vm_dev_build: copied the dev exe to $exe_here (unsigned sha256 $got); next: python tools/authenticode.py sign --dev"
    else
        echo "vm_dev_build: the copied exe's sha256 $got is not the VM's $want" >&2
    fi
fi

# BUILT follows the build, not the copy: a build that made its exe must show the password in its tree (the control
# search), whether or not the copy back worked.
built=0; [ "$build_rc" = 0 ] && [ -n "$want" ] && built=1
macnow=$(date -u +%Y-%m-%dT%H:%M:%SZ)
echo "vm_dev_build: sweeping the VM (the build tree goes, then the files written since $since, the VM clone and the profile's .config are searched)"
vm_ps "$(encoded "$(cat "$here/vm_dev_sweep.ps1")" SINCE "$since" BUILT "$built" MACNOW "$macnow")" < "$pwfile"
sweep_rc=$?

echo "vm_dev_build: build exit $build_rc · copy exit $copy_rc · sweep exit $sweep_rc"
[ "$build_rc" = 0 ] && [ "$copy_rc" = 0 ] && [ "$sweep_rc" = 0 ] && exit 0
[ "$build_rc" != 0 ] && exit "$build_rc"
[ "$sweep_rc" != 0 ] && exit "$sweep_rc"
exit 1
