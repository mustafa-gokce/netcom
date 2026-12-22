#
# run_load_test.ps1
#
# Run the load driver of a study at a size, sample its resident memory and summarise the report.
#
# The PowerShell twin of tools/run_load_test.sh for Windows.
# The driver is the program netcom_<study>_load of the build directory; it takes --size smoke|full|soak and --seed N
# and prints the invariant and measured lines that tools/load_report.py reads.
# This script adds the machine lines and samples the working set of the driver from Get-Process every
# SAMPLE_PERIOD_MSEC, so a smoke run of less than a second is measured too.
# The soak size also checks that the working set stays within SOAK_BAND_PERCENT of its sample after
# SOAK_WARM_UP_SECONDS, because a driver builds its tables and fills its queues first.
# A study that runs several programs has the script tests/e2e/<study>_load_test.ps1 as its driver instead: it gets the
# build directory first, then --size, --seed and every further option of this command line, and it samples the
# memory of its own programs, so this script samples nothing for it.
# The report lands in the build directory, the exit code is 1 when an invariant failed; numbers never gate.
# A study whose apps directory does not exist yet is skipped with a line.
# It needs PowerShell 7 (pwsh), the Windows PowerShell 5.1 of the system is too old.
#
# usage: tools/run_load_test.ps1 <ledger|arena|jobq|fleet> --size smoke|full|soak [--seed N] [--build-dir DIR]
#            [driver options]
#

#Requires -Version 7.0

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# settings with overridable defaults
$SOURCE_DIRECTORY = Split-Path -Parent $PSScriptRoot
$BUILD_DIRECTORY = if ($env:BUILD_DIRECTORY) { $env:BUILD_DIRECTORY } else { Join-Path $SOURCE_DIRECTORY 'build' }
$SEED = if ($env:SEED) { $env:SEED } else { '1' }
$SOAK_BAND_PERCENT = if ($env:SOAK_BAND_PERCENT) { [int]$env:SOAK_BAND_PERCENT } else { 25 }
$SOAK_WARM_UP_SECONDS = if ($env:SOAK_WARM_UP_SECONDS) { [int]$env:SOAK_WARM_UP_SECONDS } else { 60 }
$SAMPLE_PERIOD_MSEC = if ($env:SAMPLE_PERIOD_MSEC) { [int]$env:SAMPLE_PERIOD_MSEC } else { 200 }
$EXECUTABLE_SUFFIX = if ($IsWindows) { '.exe' } else { '' }

# print the usage text
function print_usage {
    Write-Output 'usage: tools/run_load_test.ps1 <ledger|arena|jobq|fleet> --size smoke|full|soak [--seed N] [--build-dir DIR]'
    Write-Output '           [driver options]'
    Write-Output '  --size SIZE      size of the run: smoke for a quick check, full and soak for the nightly runs'
    Write-Output "  --seed N         seed of the driver (default $SEED)"
    Write-Output "  --build-dir DIR  build directory with the load driver (default $BUILD_DIRECTORY)"
    Write-Output '  driver options   further --name VALUE pairs for a script driver, such as --strategy all for jobq'
    Write-Output "  SOAK_BAND_PERCENT is the allowed growth of the working set in a soak run (default $SOAK_BAND_PERCENT)"
    Write-Output "  SOAK_WARM_UP_SECONDS is the time before the base sample of the band (default $SOAK_WARM_UP_SECONDS)"
    Write-Output "  SAMPLE_PERIOD_MSEC is the time between two working set samples (default $SAMPLE_PERIOD_MSEC)"
}

# parse the arguments, the options that this script does not know go to a script driver
$STUDY = ''
$SIZE = ''
$DRIVER_OPTIONS = @()
for ($index = 0; $index -lt $args.Count; $index += 1) {
    $argument = $args[$index]
    if ($argument -eq '--help') {
        print_usage
        exit 0
    }
    if ($argument -in @('--size', '--seed', '--build-dir') -and $index + 1 -lt $args.Count) {
        $index += 1
        switch ($argument) {
            '--size' { $SIZE = $args[$index] }
            '--seed' { $SEED = $args[$index] }
            '--build-dir' { $BUILD_DIRECTORY = $args[$index] }
        }
        continue
    }
    if ($argument.StartsWith('-') -and $argument -notin @('--size', '--seed', '--build-dir') -and $index + 1 -lt $args.Count) {
        $DRIVER_OPTIONS += @($argument, [string]$args[$index + 1])
        $index += 1
        continue
    }
    if ($argument.StartsWith('-') -or $STUDY -ne '') {
        [Console]::Error.WriteLine("unexpected argument: $argument")
        print_usage
        exit 64
    }
    $STUDY = $argument
}

# study and size must be known
if ($STUDY -notin @('ledger', 'arena', 'jobq', 'fleet')) {
    [Console]::Error.WriteLine("unknown study: '$STUDY', expected ledger, arena, jobq or fleet")
    print_usage
    exit 64
}
if ($SIZE -notin @('smoke', 'full', 'soak')) {
    [Console]::Error.WriteLine("unknown size: '$SIZE', expected smoke, full or soak")
    print_usage
    exit 64
}
if ($SEED -notmatch '^[0-9]+$') {
    [Console]::Error.WriteLine("--seed needs a number, got: $SEED")
    exit 64
}

# skip a study that does not exist yet
if (-not (Test-Path (Join-Path $SOURCE_DIRECTORY "apps/$STUDY"))) {
    Write-Output "skipped  $STUDY $SIZE (apps/$STUDY does not exist yet)"
    exit 0
}

# driver must be built, or be a script of the study that takes the further options
$DRIVER_SCRIPT = Join-Path $SOURCE_DIRECTORY "tests/e2e/${STUDY}_load_test.ps1"
$DRIVER = Join-Path $BUILD_DIRECTORY "netcom_${STUDY}_load$EXECUTABLE_SUFFIX"
$driverArguments = @('--size', $SIZE, '--seed', $SEED)
if (Test-Path $DRIVER_SCRIPT) {
    $DRIVER = (Get-Process -Id $PID).Path
    $driverArguments = @('-NoProfile', '-File', $DRIVER_SCRIPT, $BUILD_DIRECTORY) + $driverArguments + $DRIVER_OPTIONS
} elseif ($DRIVER_OPTIONS.Count -gt 0) {
    [Console]::Error.WriteLine("unknown option: $($DRIVER_OPTIONS[0]), the driver of $STUDY is a program")
    print_usage
    exit 64
}
if (-not (Test-Path $DRIVER)) {
    [Console]::Error.WriteLine("$DRIVER is not found")
    exit 66
}
$REPORT_FILE = Join-Path $BUILD_DIRECTORY "load_${STUDY}_${SIZE}_${SEED}.txt"

# write the machine lines
$cache = Get-Content (Join-Path $BUILD_DIRECTORY 'CMakeCache.txt')
$compiler = ($cache | Where-Object { $_ -match '^CMAKE_CXX_COMPILER:' }) -replace '^[^=]*=', ''
$buildType = ($cache | Where-Object { $_ -match '^CMAKE_BUILD_TYPE:' }) -replace '^[^=]*=', ''
Set-Content -Path $REPORT_FILE -Value @(
    "machine,host,$([System.Net.Dns]::GetHostName())",
    "machine,cores,$([Environment]::ProcessorCount)",
    "machine,compiler,$compiler",
    "machine,build type,$buildType"
)

# run the driver and sample its working set every sample period
$outputFile = "$REPORT_FILE.out"
$process = Start-Process -FilePath $DRIVER -ArgumentList $driverArguments -NoNewWindow -PassThru `
                         -RedirectStandardOutput $outputFile -RedirectStandardError "$outputFile.err"
$null = $process.Handle
$firstMemory = 0
$warmMemory = 0
$lastMemory = 0
$peakMemory = 0
$stopwatch = [System.Diagnostics.Stopwatch]::StartNew()
while (-not $process.HasExited) {
    if (Test-Path $DRIVER_SCRIPT) {
        Start-Sleep -Seconds 1
        continue
    }
    $process.Refresh()
    if ($process.WorkingSet64 -gt 0) {
        if ($firstMemory -eq 0) {
            $firstMemory = [int64]($process.WorkingSet64 / 1024)
        }
        if ($stopwatch.Elapsed.TotalSeconds -ge $SOAK_WARM_UP_SECONDS -and $warmMemory -eq 0) {
            $warmMemory = [int64]($process.WorkingSet64 / 1024)
        }
        $lastMemory = [int64]($process.WorkingSet64 / 1024)
        $peakMemory = [int64]($process.PeakWorkingSet64 / 1024)
    }
    Start-Sleep -Milliseconds $SAMPLE_PERIOD_MSEC
}
$process.WaitForExit()
Get-Content $outputFile, "$outputFile.err" -ErrorAction SilentlyContinue | Add-Content -Path $REPORT_FILE
Remove-Item $outputFile, "$outputFile.err" -ErrorAction SilentlyContinue

# write the memory lines and the soak invariant
if ($firstMemory -gt 0) {
    Add-Content -Path $REPORT_FILE -Value "measured,$STUDY,size=$SIZE,rss_first,$firstMemory,KiB"
    if ($warmMemory -gt 0) {
        Add-Content -Path $REPORT_FILE -Value "measured,$STUDY,size=$SIZE,rss_warm,$warmMemory,KiB"
    }
    Add-Content -Path $REPORT_FILE -Value @(
        "measured,$STUDY,size=$SIZE,rss_last,$lastMemory,KiB",
        "measured,$STUDY,size=$SIZE,rss_peak,$peakMemory,KiB"
    )
}
if ($SIZE -eq 'soak' -and -not (Test-Path $DRIVER_SCRIPT)) {
    $allowedMemory = [int64]($warmMemory * (100 + $SOAK_BAND_PERCENT) / 100)
    $state = if ($lastMemory -gt 0 -and $lastMemory -le $allowedMemory) { 'ok' } else { 'FAILED' }
    Add-Content -Path $REPORT_FILE -Value "invariant,$STUDY,memory flat,$state,$lastMemory KiB of at most $allowedMemory KiB"
}
if ($process.ExitCode -ne 0) {
    Add-Content -Path $REPORT_FILE -Value "invariant,$STUDY,driver exit,FAILED,exit code $($process.ExitCode)"
}

# summarise the report, a failed invariant fails the run
Get-Content $REPORT_FILE | ForEach-Object { Write-Output $_ }
$python = if (Get-Command python3 -ErrorAction SilentlyContinue) { 'python3' } else { 'python' }
& $python (Join-Path $SOURCE_DIRECTORY 'tools/load_report.py') $REPORT_FILE --study $STUDY
exit $LASTEXITCODE
