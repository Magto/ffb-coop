# vm_dev_build.ps1 -- builds FFB Co-op - dev.exe in the win11-build VM (#52). Never run by hand: tools/vm_dev_build.sh
# sends it from magto-mini, with @SHA@ filled in, and the dev password as the one line on standard input.
#
# The password lives only in this process and its children: read from stdin, put in FFB_DEV_PASSWORD for the build
# step alone (cmake/dev_password.cmake reads it from there), never written to a file by this script, never printed.
# The build itself writes it into the build tree (the generated header, the objects, the exe); that tree is a
# throwaway worktree, C:\src\ffb-coop-devbuild, which tools/vm_dev_sweep.ps1 deletes afterwards before it searches
# the places its header names (not the whole VM disk).
$ErrorActionPreference = 'Continue'
$ProgressPreference = 'SilentlyContinue'   # no CLIXML progress records on stderr ("Preparing modules for first use")
$sha = '@SHA@'
$clone = 'C:\src\ffb-coop'
$wt = 'C:\src\ffb-coop-devbuild'
$cmake = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'

$pw = [Console]::In.ReadLine()
if ([string]::IsNullOrEmpty($pw)) { Write-Output 'FAIL no dev password on standard input'; exit 3 }
Write-Output ('VM clock (UTC) ' + [DateTime]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ssZ'))

git -C $clone fetch -q origin 2>&1 | Write-Output
if ($LASTEXITCODE -ne 0) { Write-Output "FAIL git fetch in $clone (exit $LASTEXITCODE)"; exit 4 }
if (Test-Path -LiteralPath $wt) {
    git -C $clone worktree remove --force $wt 2>&1 | Write-Output
    if (Test-Path -LiteralPath $wt) { Remove-Item -LiteralPath $wt -Recurse -Force }
}
git -C $clone worktree prune 2>&1 | Write-Output
git -C $clone worktree add -q --detach $wt $sha 2>&1 | Write-Output
if ($LASTEXITCODE -ne 0) { Write-Output "FAIL git worktree add $wt $sha (exit $LASTEXITCODE)"; exit 4 }

# Configure without the password: only the build step reads it.
& $cmake -S $wt -B "$wt\build" -A x64 -DFFB_BUILD_DEV=ON 2>&1 | Write-Output
$configured = $LASTEXITCODE
Write-Output "CONFIGURE exit=$configured"
if ($configured -ne 0) { exit $configured }

# /nodeReuse:false: no MSBuild node outlives the build holding the password in its environment.
$env:FFB_DEV_PASSWORD = $pw
Remove-Variable pw
& $cmake --build "$wt\build" --config Release --target ffb_coop_dev -- /nodeReuse:false /v:minimal /nologo 2>&1 | Write-Output
$built = $LASTEXITCODE
Remove-Item Env:FFB_DEV_PASSWORD
Write-Output "BUILD exit=$built"
if ($built -ne 0) { exit $built }

$exe = "$wt\build\Release\FFB Co-op - dev.exe"
if (-not (Test-Path -LiteralPath $exe)) { Write-Output "FAIL the build exited 0 but left no $exe"; exit 5 }
Write-Output ('SHA256 ' + (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash.ToLower())
exit 0
