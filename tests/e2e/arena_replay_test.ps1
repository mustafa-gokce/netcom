#
# arena_replay_test.ps1
#
# End-to-end test of the arena replays with real processes on 127.0.0.1.
#
# The PowerShell twin of tests/e2e/arena_replay_test.sh for Windows, it builds nothing either and runs the same legs:
# the golden replay of tests/test_data/arena, a live match recorded by a room node with scripted bots, stopped through
# the control endpoint of the node and replayed without a checksum mismatch, and a copy of the live file cut at half its
# size whose torn record is skipped and counted (one byte less when the half falls on a record boundary).
# Every program binds tcp://127.0.0.1:* and the script reads the bound endpoint from its "Started <Class> on
# <endpoint>" line, so no port is fixed. Every case runs before the exit code is set, 0 means that every case passed.
# It needs PowerShell 7 (pwsh), the Windows PowerShell 5.1 of the system is too old.
#
# The golden files are made by the test of the bots, not by a running room: Room plays three scripted players for 600 ticks
# with fixed wall times, so the bytes are the same on every run. To make them again after a change of the replay format:
#   $env:NETCOM_TEST_REGENERATE_GOLDEN = "1"; .\netcom_test.exe "[testRegenerateGolden]"   (in the build directory, it writes tests/test_data/arena)
# then review the diff, run ".\netcom_test.exe [testGolden]" and this script, and commit both files with the reason.
#
# usage: tests/e2e/arena_replay_test.ps1 [build directory] [--seconds N] [--seed N]
#

#Requires -Version 7.0

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# settings with overridable defaults
$SOURCE_DIRECTORY = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$BUILD_DIRECTORY = if ($env:BUILD_DIRECTORY) { $env:BUILD_DIRECTORY } else { Join-Path $SOURCE_DIRECTORY 'build' }
$TIMEOUT_SECONDS = if ($env:TIMEOUT_SECONDS) { [int]$env:TIMEOUT_SECONDS } else { 60 }
$EXECUTABLE_SUFFIX = if ($IsWindows) { '.exe' } else { '' }
$SECONDS_OF_MATCH = '5'
$SEED = '1'

# print the usage text
function print_usage {
    Write-Output 'usage: tests/e2e/arena_replay_test.ps1 [build directory] [--seconds N] [--seed N]'
    Write-Output "  build directory  CMake build directory with the arena programs (default $BUILD_DIRECTORY)"
    Write-Output "  --seconds N      length of the live match in seconds (default $SECONDS_OF_MATCH)"
    Write-Output "  --seed N         seed of the room and the bots of the live match (default $SEED)"
    Write-Output "  TIMEOUT_SECONDS stops a program after that time (default $TIMEOUT_SECONDS)"
}

# parse the arguments
$buildGiven = $false
$index = 0
while ($index -lt $args.Count) {
    $argument = [string]$args[$index]
    if ($argument -eq '--help') {
        print_usage
        exit 0
    }
    if ($argument -eq '--seconds' -or $argument -eq '--seed') {
        if ($index + 1 -ge $args.Count) {
            [Console]::Error.WriteLine("$argument needs a value")
            print_usage
            exit 64
        }
        $value = [string]$args[$index + 1]
        if ($argument -eq '--seconds') { $SECONDS_OF_MATCH = $value } else { $SEED = $value }
        $index += 2
        continue
    }
    if ($argument.StartsWith('-') -or $buildGiven) {
        [Console]::Error.WriteLine("unexpected argument: $argument")
        print_usage
        exit 64
    }
    $BUILD_DIRECTORY = $argument
    $buildGiven = $true
    $index += 1
}
foreach ($value in @($SECONDS_OF_MATCH, $SEED)) {
    if ($value -notmatch '^[0-9]+$') {
        [Console]::Error.WriteLine("--seconds and --seed need a number, got: $value")
        exit 64
    }
}

$BUILD_DIRECTORY = (Resolve-Path $BUILD_DIRECTORY).Path
$ROOM = Join-Path $BUILD_DIRECTORY "netcom_arena_room$EXECUTABLE_SUFFIX"
$BOTS = Join-Path $BUILD_DIRECTORY "netcom_arena_bots$EXECUTABLE_SUFFIX"
$REPLAY = Join-Path $BUILD_DIRECTORY "netcom_arena_replay$EXECUTABLE_SUFFIX"
$CLI = Join-Path $BUILD_DIRECTORY "netcom_cli$EXECUTABLE_SUFFIX"
$GOLDEN_REPLAY = Join-Path $SOURCE_DIRECTORY 'tests/test_data/arena/golden_match.replay'
$GOLDEN_CHECKSUM_FILE = Join-Path $SOURCE_DIRECTORY 'tests/test_data/arena/golden_match.checksum'
foreach ($path in @($ROOM, $BOTS, $REPLAY, $CLI, $GOLDEN_REPLAY, $GOLDEN_CHECKSUM_FILE)) {
    if (-not (Test-Path $path)) {
        [Console]::Error.WriteLine("$path is missing")
        exit 1
    }
}
$WORK_DIRECTORY = Join-Path ([System.IO.Path]::GetTempPath()) ("arena_replay_" + [System.Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $WORK_DIRECTORY | Out-Null
$startedProcesses = New-Object System.Collections.Generic.List[System.Diagnostics.Process]
$passedCount = 0
$failedCount = 0

# report a case
function report([string]$name, [bool]$passed) {
    if ($passed) {
        Write-Output "passed   $name"
        $script:passedCount += 1
    } else {
        [Console]::Error.WriteLine("failed   $name")
        $script:failedCount += 1
    }
}

# start a program with its output in files, get the process
function start_program([string]$path, [string[]]$arguments, [string]$name) {
    $process = Start-Process -FilePath $path -ArgumentList $arguments -NoNewWindow -PassThru `
        -RedirectStandardOutput (Join-Path $WORK_DIRECTORY "$name.txt") -RedirectStandardError (Join-Path $WORK_DIRECTORY "$name.err")
    $startedProcesses.Add($process)
    return $process
}

# run the replay tool until its end or the timeout, get its exit code and keep its output
function run_replay([string[]]$arguments) {
    $process = start_program $REPLAY $arguments 'replay'
    if (-not $process.WaitForExit($TIMEOUT_SECONDS * 1000)) {
        $process.Kill()
        return -1
    }
    $process.WaitForExit()
    return $process.ExitCode
}

# get the text of the output file of a program
function get_output([string]$name) {
    $path = Join-Path $WORK_DIRECTORY "$name.txt"
    if (Test-Path $path) { return (Get-Content -Raw $path) } else { return '' }
}

# stop a program through its control endpoint and wait for its end, a program that does not end in time is killed
function stop_program([System.Diagnostics.Process] $process, [string] $controlEndpoint, [string] $name) {
    $null = & $CLI 'control' $controlEndpoint 'stop' 2>&1
    if (-not $process.WaitForExit($TIMEOUT_SECONDS * 1000)) {
        [Console]::Error.WriteLine("$name did not stop within $TIMEOUT_SECONDS s and is killed")
        Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
    }
}

# wait until the output file holds a line that matches the pattern, then get the matching line
function wait_for_line([string]$name, [string]$pattern) {
    for ($turn = 0; $turn -lt 100; $turn += 1) {
        $match = (get_output $name) -split "`r?`n" | Where-Object { $_ -match $pattern } | Select-Object -First 1
        if ($match) { return $match }
        Start-Sleep -Milliseconds 100
    }
    return $null
}

try {
    # leg 1: the golden replay reaches the checksum of the golden file
    $goldenChecksum = (Get-Content -Raw $GOLDEN_CHECKSUM_FILE).Trim()
    $exitCode = run_replay @($GOLDEN_REPLAY, '--golden', $goldenChecksum)
    report 'golden replay is equal to golden' (($exitCode -eq 0) -and ((get_output 'replay') -match '(?m)^replay: equal to golden\r?$'))
    $exitCode = run_replay @($GOLDEN_REPLAY, '--golden', '00000000')
    report 'golden replay differs from a wrong checksum' (($exitCode -eq 1) -and ((get_output 'replay') -match '(?m)^replay: differs from golden 00000000'))
    $exitCode = run_replay @($GOLDEN_REPLAY, '--print-checksum')
    report 'golden replay prints its checksum' (($exitCode -eq 0) -and ((get_output 'replay').Trim() -eq $goldenChecksum))

    # leg 2: a live match, recorded by a room node and played by scripted bots
    $recordDirectory = Join-Path $WORK_DIRECTORY 'records'
    New-Item -ItemType Directory -Path $recordDirectory | Out-Null
    $scriptPath = Join-Path $WORK_DIRECTORY 'walk.txt'
    [System.IO.File]::WriteAllText($scriptPath, "# a walk with a few shots`n12 d`n8 s`n12 a`n6 f`n10 w`n4 -`n")
    $roomSeconds = [int]$SECONDS_OF_MATCH + 20
    $roomProcess = start_program $ROOM @('--endpoint', 'tcp://127.0.0.1:*', '--snapshot-endpoint', 'tcp://127.0.0.1:*',
        '--spectator-endpoint', 'tcp://127.0.0.1:*', '--control', 'tcp://127.0.0.1:*', '--lobby', '""', '--seed', $SEED,
        '--room-size', '4', '--rooms', '2', '--record', $recordDirectory, '--seconds', "$roomSeconds") 'room'
    $liveFile = $null
    $startedLine = wait_for_line 'room' '^Started RoomServer on tcp://127\.0\.0\.1:[0-9]+$'
    $controlLine = wait_for_line 'room' '^Started ControlServer on tcp://127\.0\.0\.1:[0-9]+$'
    if ($startedLine -and $controlLine) {
        $endpoint = $startedLine -replace '^Started [A-Za-z]+ on ', ''
        $roomControl = $controlLine -replace '^Started [A-Za-z]+ on ', ''
        $botsProcess = start_program $BOTS @('--room', $endpoint, '--count', '3', '--first-index', '100', '--seed', $SEED,
            '--behaviour', 'scripted', '--script', $scriptPath, '--seconds', $SECONDS_OF_MATCH, '--control', '""') 'bots'
        $botsExited = $botsProcess.WaitForExit($TIMEOUT_SECONDS * 1000)
        if (-not $botsExited) { $botsProcess.Kill() }

        # stop the node through its control endpoint, it closes the matches and their replay files
        stop_program $roomProcess $roomControl 'the room node'
        report 'scripted bots play the live match' ($botsExited -and ($botsProcess.ExitCode -eq 0) -and
            ((get_output 'bots') -match '(?m)^bots: 3 playing 3 gave-up 0 kicked 0 refused 0 inputs [1-9][0-9]*\r?$'))
        $liveFile = Get-ChildItem -Path $recordDirectory -Filter 'room-*.replay' | Sort-Object Name | Select-Object -First 1
    } else {
        $roomProcess.Kill()
        report 'scripted bots play the live match' $false
    }

    # the recorded match replays without a mismatch
    if ($liveFile) {
        $exitCode = run_replay @($liveFile.FullName)
        $text = get_output 'replay'
        report 'live replay has no mismatch' (($exitCode -eq 0) -and ($text -match 'mismatches 0') -and ($text -match 'checksums [1-9][0-9]* '))
    } else {
        report 'live replay has no mismatch' $false
    }

    # leg 3: a copy of the live file cut at half its size replays up to the torn record and counts its bytes
    $cutPassed = $false
    if ($liveFile) {
        $bytes = [System.IO.File]::ReadAllBytes($liveFile.FullName)
        $cutPath = Join-Path $WORK_DIRECTORY 'cut.replay'
        $halfSize = [int][Math]::Floor($bytes.Length / 2)
        foreach ($cutSize in @($halfSize, ($halfSize - 1))) {
            [System.IO.File]::WriteAllBytes($cutPath, $bytes[0..($cutSize - 1)])
            $exitCode = run_replay @($cutPath)
            $text = get_output 'replay'
            if (($exitCode -eq 0) -and ($text -match '(?m)mismatches 0 skipped [1-9][0-9]* bytes\r?$')) {
                $cutPassed = $true
                break
            }
        }
    }
    report 'cut replay skips its torn record' $cutPassed
} finally {
    foreach ($process in $startedProcesses) {
        if (-not $process.HasExited) { $process.Kill() }
    }
    Remove-Item -Recurse -Force $WORK_DIRECTORY -ErrorAction SilentlyContinue
}

# notify the user
if ($failedCount -gt 0) {
    [Console]::Error.WriteLine("arena replay cases failed: $failedCount, passed: $passedCount")
    exit 1
}
Write-Output "arena replay cases passed: $passedCount"
