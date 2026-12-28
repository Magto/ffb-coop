# vm_release_build.ps1 -- builds the public FFB Co-op.exe twice in the win11-build VM and compares the two files (#76).
# Never run by hand: tools/vm_release_build.sh sends it from magto-mini, with @SHA@ filled in.
#
# Both builds start from nothing in the one fixed folder C:\src\ffb-coop-release: the folder's path ends up in names
# the compiler makes, so another folder gives another file. The second build is the whole one, tests included, and its
# exe is the one handed on. The folder stays afterwards; the next run deletes it first.
$ErrorActionPreference = 'Continue'
$ProgressPreference = 'SilentlyContinue'
$sha = '@SHA@'
$clone = 'C:\src\ffb-coop'
$wt = 'C:\src\ffb-coop-release'
$exe = "$wt\build\Release\FFB Co-op.exe"
$bin = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin'

# Plain text on standard output. Write-Host would also send every line as XML on ssh's error stream.
function Say($text) { [Console]::Out.WriteLine($text) }

function Build-Clean($n, $target) {
    if (Test-Path -LiteralPath $wt) {
        git -C $clone worktree remove --force $wt 2>&1 | Out-Host
        if (Test-Path -LiteralPath $wt) { Remove-Item -LiteralPath $wt -Recurse -Force }
        if (Test-Path -LiteralPath $wt) { Say "FAIL could not remove $wt"; exit 7 }
    }
    git -C $clone worktree prune 2>&1 | Out-Host
    git -C $clone worktree add -q --detach $wt $sha 2>&1 | Out-Host
    if ($LASTEXITCODE -ne 0) { Say "FAIL git worktree add $wt $sha (exit $LASTEXITCODE)"; exit 4 }

    & "$bin\cmake.exe" -S $wt -B "$wt\build" -A x64 2>&1 | Out-File "$wt\build-configure.log" -Encoding ascii
    $rc = $LASTEXITCODE
    Say "CONFIGURE $n exit=$rc"
    if ($rc -ne 0) { Get-Content "$wt\build-configure.log" -Tail 30 | Out-Host; exit $rc }

    & "$bin\cmake.exe" --build "$wt\build" --config Release --parallel 4 @target -- /nodeReuse:false /nologo /v:minimal 2>&1 |
        Out-File "$wt\build-build.log" -Encoding ascii
    $rc = $LASTEXITCODE
    $warnings = @(Select-String "$wt\build-build.log" -Pattern 'warning [A-Z]+\d+').Count
    Say "BUILD $n exit=$rc warnings=$warnings"
    if ($rc -ne 0) { Get-Content "$wt\build-build.log" -Tail 40 | Out-Host; exit $rc }
    if (-not (Test-Path -LiteralPath $exe)) { Say "FAIL the build exited 0 but left no $exe"; exit 5 }
    $hash = (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash.ToLower()
    Say "BUILT $n at $([DateTime]::UtcNow.ToString('HH:mm:ss'))Z sha256 $hash"
    return $hash
}

git -C $clone fetch -q origin 2>&1 | Out-Host
if ($LASTEXITCODE -ne 0) { Say "FAIL git fetch in $clone (exit $LASTEXITCODE)"; exit 4 }

$first = Build-Clean 1 @('--target', 'ffb_coop')
$second = Build-Clean 2 @()
if ($first -ne $second) { Say 'FAIL two builds of one commit gave two different files'; exit 10 }

& "$bin\ctest.exe" --test-dir "$wt\build" -C Release --output-on-failure 2>&1 | Out-File "$wt\build-ctest.log" -Encoding ascii
$rc = $LASTEXITCODE
Say "CTEST exit=$rc"
if ($rc -ne 0) { Get-Content "$wt\build-ctest.log" -Tail 60 | Out-Host; exit $rc }
Get-Content "$wt\build-ctest.log" | Select-String 'tests passed' | ForEach-Object { Say $_.Line }

$v = (Get-Item -LiteralPath $exe).VersionInfo
Say "VERSION FileVersion $($v.FileVersion) ProductVersion $($v.ProductVersion)"
Say "SHA256 $second"
exit 0
