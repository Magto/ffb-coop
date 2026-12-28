# vm_dev_sweep.ps1 -- after a dev exe build in the win11-build VM (#52): deletes the build tree, then searches for the
# dev password in the VM's clone and the profile's .config (any age) and in the files written during the job under
# C:\src, the user profile and C:\Windows\Temp (step 3 below). Files Windows keeps locked (Windows and Teams caches,
# NTUSER.DAT) are named but not read, and the rest of the disk is not searched.
# Never run by hand: tools/vm_dev_build.sh sends it from magto-mini, with
# @SINCE@ (UTC, the job's start less a margin for clock drift) and @BUILT@ (1 when the build made the exe) filled in,
# and the dev password as the one line on standard input. It prints counts and paths, never the password.
#
# The search looks for the password three ways: its UTF-8 bytes (the exe and the objects), its UTF-16 bytes, and the
# \xNN text cmake/dev_password.cmake writes into the generated header.
#   1. Control: with @BUILT@ 1 the build tree must show at least one hit. None means the search cannot see the
#      password, so the clean result in step 3 would prove nothing: exit 6.
#   2. Stops the compiler's helper processes started since @SINCE@ (they inherit the build's environment), then
#      removes the worktree C:\src\ffb-coop-devbuild.
#   3. Reads every file under C:\src, the user profile and C:\Windows\Temp written since @SINCE@, and every file of
#      any age in the VM's clone C:\src\ffb-coop and in the profile's .config: any hit is exit 1, but for one file.
#      The Mewgenics ship keeps the password in the profile's .config\coopmods\ffb-dev-password on purpose (#88): that
#      exact path is named as KNOWN and not failed. A copy anywhere else is still HOLDS and exit 1.
#      A file it cannot read (locked), a folder it cannot list and a file over 512 MB are counted and the first two
#      named, not failed. @MACNOW@ is magto-mini's clock: a VM more than 5 minutes off it is exit 8, after the build tree is gone.
$ErrorActionPreference = 'Continue'
$ProgressPreference = 'SilentlyContinue'   # no CLIXML progress records on stderr ("Preparing modules for first use")
$since = [DateTime]::Parse('@SINCE@').ToUniversalTime()
$expectHits = '@BUILT@' -eq '1'
$clone = 'C:\src\ffb-coop'
$wt = 'C:\src\ffb-coop-devbuild'
$roots = @('C:\src', $env:USERPROFILE, 'C:\Windows\Temp')
$wholeRoots = @($clone, "$env:USERPROFILE\.config")
$known = "$env:USERPROFILE\.config\coopmods\ffb-dev-password"   # the Mewgenics ship's own file (#88): never touched here
$maxBytes = 512MB

# The Mac's "since" means nothing if the VM's clock is far off: then files the build wrote could fall outside it.
$drift = [Math]::Abs(([DateTime]::UtcNow - [DateTime]::Parse('@MACNOW@').ToUniversalTime()).TotalSeconds)
Write-Output ("CLOCK the VM is {0:N0} s off magto-mini" -f $drift)
$clockBad = $drift -gt 300   # recorded, not an early exit: the build tree must still go (exit 8 at the end)
if ($clockBad) { Write-Output 'FAIL the VM clock is more than 5 minutes off magto-mini; the "since" window cannot be trusted' }

# Deletes the throwaway build tree. Every path out of this script runs it first, so the password never stays on disk
# in that tree, whatever else went wrong.
function Remove-Tree {
    if (Test-Path -LiteralPath $wt) {
        git -C $clone worktree remove --force $wt 2>&1 | Write-Output
        if (Test-Path -LiteralPath $wt) { Remove-Item -LiteralPath $wt -Recurse -Force -ErrorAction SilentlyContinue }
    }
    git -C $clone worktree prune 2>&1 | Write-Output
    if (Test-Path -LiteralPath $wt) { Write-Output "FAIL could not remove $wt"; exit 7 }
    Write-Output "REMOVED $wt"
}

# Trimmed as cmake/dev_password.cmake trims it (string(STRIP)) before the build writes it anywhere.
$pw = [Console]::In.ReadLine()
if ($null -ne $pw) { $pw = $pw.Trim() }
if ([string]::IsNullOrEmpty($pw)) { Write-Output 'FAIL no dev password on standard input: nothing searched'; Remove-Tree; exit 3 }
$latin = [Text.Encoding]::GetEncoding(28591)   # one char per byte, so a byte search is a string search
$utf8 = [Text.Encoding]::UTF8.GetBytes($pw)
$needles = @(
    $latin.GetString($utf8),
    $latin.GetString([Text.Encoding]::Unicode.GetBytes($pw)),
    (-join ($utf8 | ForEach-Object { '\x{0:x2}' -f $_ }))
)
Remove-Variable pw, utf8

$script:unread = @()
$script:skipped = 0
function Find-Holders($files) {
    foreach ($f in $files) {
        if ($f.Length -gt $maxBytes) { $script:skipped++; continue }
        try { $text = $latin.GetString([IO.File]::ReadAllBytes($f.FullName)) }
        catch { $script:unread += $f.FullName; continue }
        foreach ($n in $needles) {
            if ($text.IndexOf($n, [StringComparison]::Ordinal) -ge 0) { $f.FullName; break }
        }
    }
}

$status = 0
if (Test-Path -LiteralPath $wt) {
    $tree = @(Get-ChildItem -LiteralPath $wt -Recurse -File -Force -ErrorAction SilentlyContinue)
    $control = @(Find-Holders $tree)
    Write-Output ("CONTROL build tree: {0} file(s), {1} hold the password" -f $tree.Count, $control.Count)
    if ($expectHits -and $control.Count -eq 0) {
        Write-Output 'FAIL the search found the password nowhere in the build tree that was built with it'
        $status = 6
    }
} elseif ($expectHits) {
    Write-Output "FAIL $wt is gone before the control search"
    $status = 6
} else {
    Write-Output "CONTROL skipped: no build tree at $wt"
}

$helpers = @(Get-Process -Name mspdbsrv, vctip, MSBuild -ErrorAction SilentlyContinue |
             Where-Object { $_.StartTime.ToUniversalTime() -ge $since })
$helpers | Stop-Process -Force -ErrorAction SilentlyContinue
Write-Output ("STOPPED {0} build helper process(es) started since {1:yyyy-MM-ddTHH:mm:ssZ}" -f $helpers.Count, $since)

Remove-Tree

# A folder it cannot list (access denied) lands in $listErr and is named as UNLISTED, never dropped silently.
$listErr = @()
$recent = @(foreach ($r in $roots) {
    Get-ChildItem -LiteralPath $r -Recurse -File -Force -ErrorAction SilentlyContinue -ErrorVariable +listErr |
        Where-Object { $_.LastWriteTimeUtc -ge $since -or $_.CreationTimeUtc -ge $since }
})
# Whatever their age, every file in this repo's VM clone and in the profile's .config: a copy left by an earlier
# build, or a password file, would not be "written since" this job.
$whole = @(foreach ($r in $wholeRoots) {
    if (Test-Path -LiteralPath $r) {
        Get-ChildItem -LiteralPath $r -Recurse -File -Force -ErrorAction SilentlyContinue -ErrorVariable +listErr
    }
})
$unlisted = @($listErr | ForEach-Object { "$($_.TargetObject)" } | Sort-Object -Unique)
$recentNames = @{}; foreach ($f in $recent) { $recentNames[$f.FullName] = 1 }
$recent += @($whole | Where-Object { -not $recentNames.ContainsKey($_.FullName) })
$found = @(Find-Holders $recent)
# The whole path, in any case, as Windows compares names. Not -eq: it skips invisible characters, so a look-alike passes.
$isKnown = { [string]::Equals($_, $known, [StringComparison]::OrdinalIgnoreCase) }
$knownHolders = @($found | Where-Object $isKnown)
$holders = @($found | Where-Object { -not (& $isKnown) })
Write-Output ("WHOLE {0} file(s) of any age under {1} are in the search too" -f $whole.Count, ($wholeRoots -join ', '))
Write-Output ("SWEEP {0} file(s) written since {1:yyyy-MM-ddTHH:mm:ssZ} under {2}: {3} hold the password, {8} known, {4} unread, {5} over {6} MB skipped, {7} folder(s) unlisted" -f
              $recent.Count, $since, ($roots -join ', '), $holders.Count, $script:unread.Count, $script:skipped, ($maxBytes / 1MB), $unlisted.Count, $knownHolders.Count)
foreach ($k in $knownHolders) { Write-Output "KNOWN $k holds the password: the Mewgenics ship's own file, not a leftover (#88)" }
foreach ($h in $holders) { Write-Output "HOLDS $h" }
foreach ($u in $script:unread) { Write-Output "UNREAD $u" }
foreach ($u in $unlisted) { Write-Output "UNLISTED $u" }
if ($holders.Count -gt 0) { exit 1 }
if ($clockBad) { exit 8 }
exit $status
