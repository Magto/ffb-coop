#!/usr/bin/env bash
# vm_release_build.sh -- build the public FFB Co-op.exe for a release in the win11-build VM, from magto-mini (#76).
#
#     tools/vm_release_build.sh [--commit <sha or ref>] [--est <minutes>] [--who <session>]
#
# Run it on magto-mini, from this clone or a worktree of it. The commit (default HEAD) must be on origin: the VM's
# clone fetches it from there. In one vmbook booking (BUILD_HOST in docs/agents/LEAD-CONFIG.md) the VM builds it twice
# from nothing in one fixed folder, C:\src\ffb-coop-release, and runs the tests (tools/vm_release_build.ps1). Two
# different files, or a failed test, is a failure. The exe then comes back to build/unsigned/FFB Co-op.exe here,
# checked against the VM's sha256, where `python tools/authenticode.py sign` finds it (#71). An exe left in
# build/Release, where tools/publish.py finds the signed one, is of an older build and is deleted.
#
# To prove later that a published exe is its source: run this on the release's commit and give the sha256 it prints to
# `python tools/authenticode.py check FILE --unsigned-sha256 HEX`. That holds while the VM's compiler is the
# same. It publishes nothing and does not scan the exe for viruses.
set -u

here=$(cd "$(dirname "$0")" && pwd)
repo=$(dirname "$here")
vmtools=${FFB_VM_TOOLS:-/Volumes/dev/projects/mini-vms/tools}
vmbook=$vmtools/vmbook
vmssh=$vmtools/win11-ssh
exe_vm='C:\src\ffb-coop-release\build\Release\FFB Co-op.exe'
exe_here="$repo/build/unsigned/FFB Co-op.exe"
exe_signed="$repo/build/Release/FFB Co-op.exe"

die() { echo "vm_release_build: $*" >&2; exit 2; }

commit=HEAD est=10 who=vm_release_build booked=""
while [ $# -gt 0 ]; do
    case "$1" in
        --commit) commit=${2:?--commit needs a value}; shift 2 ;;
        --est) est=${2:?--est needs a value}; shift 2 ;;
        --who) who=${2:?--who needs a value}; shift 2 ;;
        --booked) booked=${2:?}; shift 2 ;;   # internal: already inside the vmbook booking, building this sha
        -h|--help) sed -n '2,15p' "$0"; exit 0 ;;
        *) die "unknown argument $1 (see --help)" ;;
    esac
done

# The PowerShell text $1, as -EncodedCommand wants it (UTF-16LE, base64); tools/vm_dev_build.sh sends its the same way.
encoded() { printf '%s' "$1" | iconv -f UTF-8 -t UTF-16LE | base64 | tr -d '\n'; }
vm_ps() { "$vmssh" "powershell -NoProfile -NonInteractive -EncodedCommand $1; exit \$LASTEXITCODE" < /dev/null; }

if [ -z "$booked" ]; then
    git -C "$repo" fetch -q origin || die "git fetch origin failed"
    sha=$(git -C "$repo" rev-parse --verify --quiet "$commit^{commit}") || die "$commit is not a commit here"
    [ -n "$(git -C "$repo" branch -r --contains "$sha" 2>/dev/null | grep 'origin/')" ] \
        || die "$sha is not on origin; push it first (the VM fetches it from there)"
    [ -x "$vmbook" ] && [ -x "$vmssh" ] || die "no vmbook or win11-ssh in $vmtools (set FFB_VM_TOOLS)"
    exec "$vmbook" run --who "FFB Co-op/$who" --what "launcher release build" --est "$est" -- "$here/$(basename "$0")" --booked "$sha"
fi

# Inside the booking.
sha=$booked
case "$sha" in *[!0-9a-f]*|"") die "--booked wants a full commit sha" ;; esac
log=$(mktemp "${TMPDIR:-/tmp}/vm_release_build.XXXXXX")
trap 'rm -f "$log" "$exe_here.part"' EXIT
rm -f "$exe_here" "$exe_signed"   # an exe left from an earlier build is never taken for this one's

echo "vm_release_build: building $sha twice in win11-build"
script=$(cat "$here/vm_release_build.ps1")
vm_ps "$(encoded "${script//@SHA@/$sha}")" | tee "$log"
rc=${PIPESTATUS[0]}
[ "$rc" = 0 ] || { echo "vm_release_build: FAILED in the VM (exit $rc); no exe copied" >&2; exit "$rc"; }
want=$(tr -d '\r' < "$log" | sed -n 's/^SHA256 \([0-9a-f]\{64\}\)$/\1/p' | tail -1)
[ -n "$want" ] || { echo "vm_release_build: the VM named no sha256; no exe copied" >&2; exit 1; }

mkdir -p "$(dirname "$exe_here")"
vm_ps "$(encoded "\$ProgressPreference='SilentlyContinue'; [Convert]::ToBase64String([IO.File]::ReadAllBytes('$exe_vm'))")" \
    | tr -d '\r\n' | base64 -D > "$exe_here.part"
got=$(shasum -a 256 "$exe_here.part" | cut -d' ' -f1)
[ "$got" = "$want" ] || { echo "vm_release_build: the copied exe's sha256 $got is not the VM's $want" >&2; exit 1; }
mv -f "$exe_here.part" "$exe_here" || exit 1
echo "vm_release_build: two builds of $sha gave the same file; copied to $exe_here"
echo "vm_release_build: unsigned sha256 $got"
echo "vm_release_build: next, sign it: python tools/authenticode.py sign (site/README.md, Signing the exe)"
