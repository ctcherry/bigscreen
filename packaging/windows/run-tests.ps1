<#
Runs bigscreen's test suite from the unpacked test zip on a Windows PC, with
nothing installed (Windows PowerShell 5.1; ticket 10). The test exes, the
product binaries, the DLLs and the fixtures sit beside this script;
tests.json (written by packaging/windows/build-zip.sh from Meson's test
list) says what to run, with which environment and timeout.

    powershell -ExecutionPolicy Bypass -File C:\bs-tests\run-tests.ps1
    powershell -ExecutionPolicy Bypass -File C:\bs-tests\run-tests.ps1 -Filter 'test_cli_*'
    powershell -ExecutionPolicy Bypass -File C:\bs-tests\run-tests.ps1 -TimeoutScale 3

Prints one PASS/FAIL/SKIP/TIMEOUT line per test and a summary. Each test's
output goes to logs\<name>.log; a failing test's last lines are printed too.
Exits 0 when every test passed (or skipped), 1 otherwise. Tests run one at a
time.
#>
param(
    # Only tests whose name matches this wildcard.
    [string]$Filter = '*',
    # Multiplies every test's timeout (for a slow PC; not to hide a bug).
    [double]$TimeoutScale = 1
)

Set-StrictMode -Version 2
$ErrorActionPreference = 'Stop'

$root = $PSScriptRoot
# {"tests": [...]}: PowerShell 5.1 hands a top-level JSON array on as one item.
$manifest = Get-Content -Raw -Encoding UTF8 (Join-Path $root 'tests.json') | ConvertFrom-Json
$tests = @($manifest.tests)
$logs = Join-Path $root 'logs'
New-Item -ItemType Directory -Force -Path $logs | Out-Null

$passed = 0
$skipped = 0
$failed = New-Object System.Collections.ArrayList
$suiteClock = [System.Diagnostics.Stopwatch]::StartNew()

foreach ($t in $tests) {
    if ($t.name -notlike $Filter) { continue }

    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = Join-Path $root $t.exe
    $psi.WorkingDirectory = $root
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.StandardOutputEncoding = [System.Text.Encoding]::UTF8
    $psi.StandardErrorEncoding = [System.Text.Encoding]::UTF8
    # Paths in tests.json are relative to this folder: {root} stands for it.
    foreach ($var in $t.env.PSObject.Properties) {
        $psi.EnvironmentVariables[$var.Name] = $var.Value.Replace('{root}', $root)
    }

    $clock = [System.Diagnostics.Stopwatch]::StartNew()
    $proc = [System.Diagnostics.Process]::Start($psi)
    # Read both pipes while the test runs, so a full pipe can't stall it.
    $outTask = $proc.StandardOutput.ReadToEndAsync()
    $errTask = $proc.StandardError.ReadToEndAsync()
    $timeoutMs = [int]([double]$t.timeout * 1000 * $TimeoutScale)
    $timedOut = -not $proc.WaitForExit($timeoutMs)
    if ($timedOut) {
        # The test and anything it started (a bigscreen.exe, say). Through
        # cmd: native stderr in PowerShell 5.1 would trip 'Stop'.
        & cmd.exe /c "taskkill /T /F /PID $($proc.Id) >nul 2>&1"
        $proc.WaitForExit(5000) | Out-Null
    } else {
        $proc.WaitForExit()
    }
    # A child left running could hold the pipes open: don't wait forever.
    $out = ''
    $err = ''
    if ($outTask.Wait(5000)) { $out = $outTask.Result }
    if ($errTask.Wait(5000)) { $err = $errTask.Result }
    $clock.Stop()
    $seconds = '{0:N2}s' -f $clock.Elapsed.TotalSeconds

    $log = Join-Path $logs ($t.name + '.log')
    $text = "test:    $($t.name)`r`nsuite:   $($t.suite)`r`n"
    if ($timedOut) {
        $text += "result:  timed out after $($timeoutMs / 1000)s`r`n"
    } else {
        $text += "result:  exit code $($proc.ExitCode)`r`n"
    }
    $text += "time:    $seconds`r`n--- stdout ---`r`n$out`r`n--- stderr ---`r`n$err`r`n"
    [System.IO.File]::WriteAllText($log, $text, (New-Object System.Text.UTF8Encoding $false))

    # Meson's exit codes: 0 pass, 77 skip, anything else a failure.
    if ($timedOut) {
        $status = 'TIMEOUT'
    } elseif ($proc.ExitCode -eq 0) {
        $status = 'PASS'
    } elseif ($proc.ExitCode -eq 77) {
        $status = 'SKIP'
    } else {
        $status = 'FAIL'
    }
    $line = '{0,-7} {1,-34} {2,8}' -f $status, $t.name, $seconds
    if ($status -eq 'FAIL') {
        $line += '  exit code {0} (0x{1:X8})' -f $proc.ExitCode, $proc.ExitCode
    }
    $proc.Dispose()

    switch ($status) {
        'PASS' { $passed++; Write-Output $line }
        'SKIP' { $skipped++; Write-Output $line }
        default {
            [void]$failed.Add($t.name)
            Write-Output $line
            $tail = @(($out + "`n" + $err) -split "`r?`n" | Where-Object { $_ -ne '' } | Select-Object -Last 15)
            foreach ($l in $tail) { Write-Output "        | $l" }
            Write-Output "        full output: $log"
        }
    }
}

$suiteClock.Stop()
$total = $passed + $skipped + $failed.Count
Write-Output ''
Write-Output ('{0} tests: {1} passed, {2} failed, {3} skipped in {4:N1}s' -f `
    $total, $passed, $failed.Count, $skipped, $suiteClock.Elapsed.TotalSeconds)
if ($total -eq 0) {
    Write-Output "No test matches '$Filter'."
    exit 1
}
if ($failed.Count -gt 0) {
    Write-Output ('Failed: ' + ($failed -join ', '))
    exit 1
}
exit 0
