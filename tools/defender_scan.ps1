# defender_scan.ps1 -- runs in the win11-build VM, sent there by tools/defender_scan.py (#73). Reads one file as base64
# on standard input, updates Defender's definitions, scans the file and reports what it saw as one line,
# "FFBSCAN <json>". It judges nothing: scan_verdict in tools/defender_scan.py does.
#
# The file goes in a folder of its own under C:\src, which Defender's real-time protection skips (Martin, Ledung
# question #3490 on magto-mini, 2026-12-28), so a flagged file is still there to scan. The scan needs
# -DisableRemediation: without it Defender skips a file in an excluded folder too, and exits 0.
#
# The control: the harmless EICAR test text every virus scanner reports, scanned the same way beside the file. A scan
# that does not report it would have called any file clean. It is put together here so that no scanner takes this
# script for the test file.
$ErrorActionPreference = 'Stop'; $ProgressPreference = 'SilentlyContinue'
$mp = Join-Path $env:ProgramFiles 'Windows Defender\MpCmdRun.exe'
$dir = 'C:\src\ffb-coop-scan-' + [guid]::NewGuid().ToString('N')
$r = [ordered]@{ error = ''; sha_before = ''; sha_after = ''; update_exit = $null; update_text = '';
                 scan_exit = $null; scan_text = ''; control_exit = $null; control_text = ''; definitions = '' }
# A native command's stderr must not throw here: its exit code and text are the report.
function Invoke-Mp([string[]]$a) {
    $ErrorActionPreference = 'Continue'
    $text = (& $mp @a 2>&1 | ForEach-Object { "$_" }) -join "`n"
    @{ code = $LASTEXITCODE; text = $text }
}
try {
    $bytes = [Convert]::FromBase64String([Console]::In.ReadToEnd())
    New-Item -ItemType Directory $dir | Out-Null
    $file = Join-Path $dir 'FFB Co-op.exe'
    [IO.File]::WriteAllBytes($file, $bytes)
    $r.sha_before = (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLower()
    foreach ($wait in 0, 20) {   # one more try: a definitions download fails now and then
        Start-Sleep -Seconds $wait
        $u = Invoke-Mp @('-SignatureUpdate')
        if ($u.code -eq 0) { break }
    }
    $r.update_exit = $u.code; $r.update_text = $u.text
    $r.definitions = (Get-MpComputerStatus).AntivirusSignatureVersion
    $s = Invoke-Mp @('-Scan', '-ScanType', '3', '-File', $file, '-DisableRemediation')
    $r.scan_exit = $s.code; $r.scan_text = $s.text
    $control = Join-Path $dir 'control.com'
    [IO.File]::WriteAllText($control, ('X5O!P%@AP[4\PZX54(P^)7CC)7}$' + 'EICAR-STANDARD-' + 'ANTIVIRUS-TEST-' + 'FILE!$H+H*'))
    $c = Invoke-Mp @('-Scan', '-ScanType', '3', '-File', $control, '-DisableRemediation')
    $r.control_exit = $c.code; $r.control_text = $c.text
    if (Test-Path -LiteralPath $file) { $r.sha_after = (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLower() }
} catch {
    $r.error = "$_"
} finally {
    if (Test-Path -LiteralPath $dir) { Remove-Item -LiteralPath $dir -Recurse -Force -ErrorAction SilentlyContinue }
}
'FFBSCAN ' + ($r | ConvertTo-Json -Compress)
