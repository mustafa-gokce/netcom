#
# fleet_fanout_test.ps1
#
# End-to-end load and chaos test of the fleet case study with real processes on 127.0.0.1.
#
# The PowerShell twin of tests/e2e/fleet_fanout_test.sh for Windows, it builds nothing either.
# It runs the same programs in the same topology, ramps and kills the same way and prints the same
# "invariant,fleet,NAME,ok|FAILED,DETAIL" and ramp lines as the shell script. Windows has no SIGKILL, the killed
# proxy ends with Stop-Process -Force, which ends it as abruptly. The resident memory is the working set of the
# process, sampled once per second by the script.
# It needs PowerShell 7 (pwsh), the Windows PowerShell 5.1 of the system is too old.
#
# usage: tests/e2e/fleet_fanout_test.ps1 [build directory] [--relay PROFILE] [--ramp START:END] [--kill-proxy-at S]
#        [--seed N] [--devices N]
#

#Requires -Version 7.0

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# settings with overridable defaults
$SOURCE_DIRECTORY = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$BUILD_DIRECTORY = if ($env:BUILD_DIRECTORY) { $env:BUILD_DIRECTORY } else { Join-Path $SOURCE_DIRECTORY 'build' }
$TIMEOUT_SECONDS = if ($env:TIMEOUT_SECONDS) { [int]$env:TIMEOUT_SECONDS } else { 300 }
$RSS_BAND_MIB = if ($env:RSS_BAND_MIB) { [string]$env:RSS_BAND_MIB } else { '512' }
$RELAY_PROFILE = ''
$RAMP = '1000:10000'
$KILL_PROXY_AT_SECONDS = '10'
$SEED = '1'
$DEVICE_COUNT = '200'

# print the usage text
function print_usage {
    Write-Output 'usage: tests/e2e/fleet_fanout_test.ps1 [build directory] [--relay PROFILE] [--ramp START:END]'
    Write-Output '       [--kill-proxy-at S] [--seed N] [--devices N]'
    Write-Output "  build directory     CMake build directory with the netcom_fleet programs (default $BUILD_DIRECTORY)"
    Write-Output '  --relay PROFILE     hostile relay profile on the regional-to-central link (default none)'
    Write-Output "  --ramp START:END    publish rate ramp in messages per second (default $RAMP)"
    Write-Output "  --kill-proxy-at S   seconds after the start at which a regional proxy is killed, 0 for none (default $KILL_PROXY_AT_SECONDS)"
    Write-Output "  --seed N            seed of the devices, the alerter and the relay (default $SEED)"
    Write-Output "  --devices N         simulated devices (default $DEVICE_COUNT)"
    Write-Output "  TIMEOUT_SECONDS     stops the whole run after that time (default $TIMEOUT_SECONDS)"
    Write-Output "  RSS_BAND_MIB        largest resident memory of a program in MiB (default $RSS_BAND_MIB)"
}

# read the arguments
$index = 0
while ($index -lt $args.Count) {
    $argument = [string]$args[$index]
    switch ($argument) {
        '--help' { print_usage; exit 0 }
        '--relay' { $RELAY_PROFILE = [string]$args[$index + 1]; $index += 2; continue }
        '--ramp' { $RAMP = [string]$args[$index + 1]; $index += 2; continue }
        '--kill-proxy-at' { $KILL_PROXY_AT_SECONDS = [string]$args[$index + 1]; $index += 2; continue }
        '--seed' { $SEED = [string]$args[$index + 1]; $index += 2; continue }
        '--devices' { $DEVICE_COUNT = [string]$args[$index + 1]; $index += 2; continue }
        default {
            if ($argument.StartsWith('-')) {
                [Console]::Error.WriteLine("unexpected argument: $argument")
                print_usage
                exit 64
            }
            $BUILD_DIRECTORY = $argument
            $index += 1
        }
    }
}

# the ramp is two rates and the other numbers are whole numbers, a fleet has a device on every site
$SENSOR_COUNT = 4
$SITE_COUNT = 4
if ($RAMP -notmatch '^[0-9]+:[0-9]+$' -or $KILL_PROXY_AT_SECONDS -notmatch '^[0-9]+$' -or $SEED -notmatch '^[0-9]+$' `
        -or $DEVICE_COUNT -notmatch '^[0-9]+$' -or $RSS_BAND_MIB -notmatch '^[0-9]+$' -or [int]$DEVICE_COUNT -lt $SITE_COUNT) {
    [Console]::Error.WriteLine("the ramp is START:END, the other values are whole numbers and there are at least $SITE_COUNT devices")
    print_usage
    exit 64
}
$RAMP_START = [int]($RAMP.Split(':')[0])
$RAMP_END = [int]($RAMP.Split(':')[1])
$KILL_PROXY_AT = [int]$KILL_PROXY_AT_SECONDS
$DEVICES_TOTAL = [int]$DEVICE_COUNT
$RSS_BAND = [int64]$RSS_BAND_MIB

$BUILD_DIRECTORY = (Resolve-Path $BUILD_DIRECTORY).Path
$EXECUTABLE_SUFFIX = if ($IsWindows) { '.exe' } else { '' }
$DEVICES = Join-Path $BUILD_DIRECTORY "netcom_fleet_devices$EXECUTABLE_SUFFIX"
$PROXY = Join-Path $BUILD_DIRECTORY "netcom_fleet_proxy$EXECUTABLE_SUFFIX"
$CACHE = Join-Path $BUILD_DIRECTORY "netcom_fleet_cache$EXECUTABLE_SUFFIX"
$RECORDER = Join-Path $BUILD_DIRECTORY "netcom_fleet_recorder$EXECUTABLE_SUFFIX"
$DASHBOARD = Join-Path $BUILD_DIRECTORY "netcom_fleet_dashboard$EXECUTABLE_SUFFIX"
$ALERTER = Join-Path $BUILD_DIRECTORY "netcom_fleet_alerter$EXECUTABLE_SUFFIX"
$CLI = Join-Path $BUILD_DIRECTORY "netcom_cli$EXECUTABLE_SUFFIX"
$RELAY = Join-Path $SOURCE_DIRECTORY 'tools/hostile_relay.py'
foreach ($program in @($DEVICES, $PROXY, $CACHE, $RECORDER, $DASHBOARD, $ALERTER, $CLI)) {
    if (-not (Test-Path $program)) {
        [Console]::Error.WriteLine("$program is not built")
        exit 1
    }
}
$PYTHON = if (Get-Command python3 -ErrorAction SilentlyContinue) { 'python3' } elseif (Get-Command python -ErrorAction SilentlyContinue) { 'python' } else { $null }
if ($RELAY_PROFILE -and -not $PYTHON) {
    [Console]::Error.WriteLine('python3 is needed for the relay')
    exit 1
}
$WORK_DIRECTORY = Join-Path ([System.IO.Path]::GetTempPath()) "fleet-fanout-test-$PID"
New-Item -ItemType Directory -Path $WORK_DIRECTORY | Out-Null
$RAMP_STEP_COUNT = 4
$COMMAND_JOBS = 8
$RESTART_DELAY_SECONDS = 3
$DRAIN_SECONDS = 30

# a refused batch waits at most the longest retry delay (4 s), and a device sends its next one a batch period (1 s) later
$BACKLOG_SECONDS = 5
$WILDCARD = 'tcp://127.0.0.1:*'
$STARTED_PATTERN = 'tcp://127\.0\.0\.1:[0-9]+$'
$EMPTY = '""'

# a killed node holds at most the queues of its durable PULL and PUSH and one batch in hand
$NODE_DURABLE_QUEUE = 2001

# the run is at least four ramp steps, and twice the time to the kill so that the proxy is back for a while
$RUN_SECONDS = [math]::Max(20, $KILL_PROXY_AT * 2 + $RESTART_DELAY_SECONDS)
$failedCount = 0
$startedProcesses = @()
$programs = @{}
$peakMemory = @{}
$stopwatch = [System.Diagnostics.Stopwatch]::StartNew()

# report an invariant as the line that the shell script prints too
function invariant([string] $name, [bool] $passed, [string] $detail) {
    if ($passed) {
        Write-Output "invariant,fleet,$name,ok,$detail"
    } else {
        Write-Output "invariant,fleet,$name,FAILED,$detail"
        $script:failedCount += 1
    }
}

# the whole run must end in time, every loop of the script checks the bound
function check_timeout {
    if ($stopwatch.Elapsed.TotalSeconds -ge $TIMEOUT_SECONDS) {
        throw "fleet_fanout_test: timeout after $TIMEOUT_SECONDS s"
    }
}

# start a program in the background with its output in files of the work directory
function start_program([string] $program, [string[]] $arguments, [string] $name) {
    $startArguments = @{
        FilePath = $program
        PassThru = $true
        NoNewWindow = $true
        RedirectStandardOutput = Join-Path $WORK_DIRECTORY "$name.out"
        RedirectStandardError = Join-Path $WORK_DIRECTORY "$name.err"
    }
    if ($arguments.Count -gt 0) {
        $startArguments.ArgumentList = $arguments
    }
    $process = Start-Process @startArguments
    $null = $process.Handle
    $script:startedProcesses += $process
    return $process
}

# wait until the output of a program holds the given number of Started lines of a class and expose the endpoint of
# the last of them, null when the program ends or the lines do not come within 20 s
function started_endpoint([string] $name, [string] $class, [int] $number, $process) {
    $file = Join-Path $WORK_DIRECTORY "$name.out"
    for ($attempt = 0; $attempt -lt 200; $attempt += 1) {
        $lines = @(Get-Content $file -ErrorAction SilentlyContinue | Where-Object { $_ -match "^Started $class on $STARTED_PATTERN" })
        if ($lines.Count -ge $number) {
            return ($lines[$number - 1] -replace '^Started [A-Za-z]+ on ', '')
        }
        if ($process.HasExited) {
            break
        }
        Start-Sleep -Milliseconds 100
    }
    [Console]::Error.WriteLine("$name did not print Started $class line ${number}:")
    Get-Content (Join-Path $WORK_DIRECTORY "$name.err") -ErrorAction SilentlyContinue | ForEach-Object { [Console]::Error.WriteLine($_) }
    throw "$name did not start"
}

# get one statistic of a program through its control endpoint, 0 when the program does not answer
function statistic([string] $endpoint, [string] $key) {
    $text = (& $CLI control $endpoint statistics --timeout 1000 2>$null | Out-String)
    $matched = [regex]::Match($text, "(?m)^$([regex]::Escape($key))\s+(\d+)\s*$")
    if ($matched.Success) { return [int64]$matched.Groups[1].Value }
    return [int64]0
}

# get the value of a "name: value" line of an output file, 0 without one
function field([string] $file, [string] $name) {
    $values = @(Get-Content $file -ErrorAction SilentlyContinue | Where-Object { $_ -match "^$([regex]::Escape($name)): (\d+)$" } | ForEach-Object { $Matches[1] })
    if ($values.Count -gt 0) { return [int64]$values[$values.Count - 1] }
    return [int64]0
}

# stop a program through its control endpoint and wait for it, by force only when it answers none of the requests:
# a busy program can miss one or take its time to end, and a program stopped by force prints no final counters
function stop_program([string] $endpoint, $process) {
    for ($attempt = 0; $attempt -lt 6; $attempt += 1) {
        & $CLI control $endpoint stop --timeout 1000 *> $null
        if ($process.WaitForExit(10000)) { return }
    }
    Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
}

# the resident memory of every program in MiB, sampled by the script
function sample_memory {
    foreach ($name in @($programs.Keys)) {
        $process = $programs[$name]
        if ($process.HasExited) { continue }
        $process.Refresh()
        $memory = [int64][math]::Floor($process.WorkingSet64 / 1MB)
        if (-not $peakMemory.ContainsKey($name) -or $memory -gt $peakMemory[$name]) {
            $peakMemory[$name] = $memory
        }
    }
}

# start a proxy of a regional node, on wildcard ports or on the endpoints of the node that it replaces
function start_regional([string] $name, [int] $node, [string] $ingest, [string] $durableInput, [string] $durableOutput) {
    $arguments = @('--mode', 'metrics', '--node', "$node", '--ingest', $ingest, '--public', $WILDCARD, '--alerter', $EMPTY,
                   '--durable-input', $durableInput, '--durable-output', $durableOutput, '--upstream', $script:upstream,
                   '--interval', '3600', '--control', $WILDCARD)
    $process = start_program $PROXY $arguments $name
    return @{
        Process = $process
        Control = (started_endpoint $name 'ControlServer' 1 $process)
        Ingest = (started_endpoint $name 'IngestProxy' 1 $process)
        Input = (started_endpoint $name 'DurableIngest' 1 $process)
        Output = (started_endpoint $name 'DurableIngest' 2 $process)
    }
}

# get the rate of every sensor at a ramp step, at least one sample per second
function ramp_rate([int] $step) {
    $messages = $RAMP_START + [int][math]::Floor(($RAMP_END - $RAMP_START) * $step / ($RAMP_STEP_COUNT - 1))
    $rate = [int][math]::Floor($messages / ($DEVICES_TOTAL * $SENSOR_COUNT))
    return [math]::Max(1, $rate)
}

# set the rate of every device with the control command of the devices, eight commands at a time
# the sites share the devices evenly, a name beyond the devices of a site is refused at once
function set_rate([int] $rate) {
    check_timeout
    $siteDevices = [int][math]::Ceiling($DEVICES_TOTAL / $SITE_COUNT)
    $deviceNames = foreach ($site in 1..$SITE_COUNT) { foreach ($number in 1..$siteDevices) { 'site{0}.dev{1:d4}' -f $site, $number } }
    $devicesProgram = $DEVICES
    $commandEndpoint = $script:devicesCommand
    $deviceNames | ForEach-Object -ThrottleLimit $COMMAND_JOBS -Parallel {
        & $using:devicesProgram --command $using:commandEndpoint control $_ rate "$using:rate" *> $null
    }
}

# print a ramp line: the offered rate and what the central proxy took and the alerter feed dropped since the last one
$lastRampSecond = 0
$lastCentralIngest = [int64]0
$lastAlerterDropped = [int64]0
function print_ramp_line([int] $step, [int64] $offered) {
    $second = [int][math]::Floor($stopwatch.Elapsed.TotalSeconds)
    $elapsed = [math]::Max(1, $second - $script:lastRampSecond)
    $ingest = statistic $script:centralControl 'ingest_messages'
    $dropped = statistic $script:centralControl 'alerter_dropped'
    Write-Output "ramp,fleet,$step,offered=$offered,delivered=$([int64][math]::Floor(($ingest - $script:lastCentralIngest) / $elapsed)),alerter_dropped=$($dropped - $script:lastAlerterDropped)"
    $script:lastRampSecond = $second
    $script:lastCentralIngest = $ingest
    $script:lastAlerterDropped = $dropped
}

try {
    # the central proxy with the lossless alerter feed and no durable path
    $central = start_program $PROXY @('--mode', 'metrics', '--ingest', $WILDCARD, '--public', $WILDCARD, '--alerter', $WILDCARD,
                                      '--durable-input', $EMPTY, '--interval', '3600', '--control', $WILDCARD) 'central'
    $script:centralControl = started_endpoint 'central' 'ControlServer' 1 $central
    $centralIngest = started_endpoint 'central' 'IngestProxy' 1 $central
    $centralPublic = started_endpoint 'central' 'IngestProxy' 2 $central
    $centralAlerter = started_endpoint 'central' 'IngestProxy' 3 $central
    $programs['central'] = $central

    # the regional proxies forward to the central one, through the hostile relay when it is asked for
    $script:upstream = $centralIngest
    $relayProcess = $null
    if ($RELAY_PROFILE) {
        $relayProcess = start_program $PYTHON @('-u', $RELAY, '--target', ($centralIngest -replace '^tcp://', ''), '--listen', '127.0.0.1:0',
                                         '--profile', $RELAY_PROFILE, '--seed', $SEED, '--log', (Join-Path $WORK_DIRECTORY 'relay.log')) 'relay'
        $script:upstream = started_endpoint 'relay' 'HostileRelay' 1 $relayProcess
    }
    $regional = @{}
    foreach ($node in 1, 2) {
        $regional[$node] = start_regional "regional$node" $node $WILDCARD $WILDCARD $WILDCARD
        $programs["regional$node"] = $regional[$node].Process
    }
    $regionalIngest2 = $regional[2].Ingest
    $regionalInput2 = $regional[2].Input
    $regionalOutput2 = $regional[2].Output

    # the last value cache of the central public feed and the registry
    $cacheProcess = start_program $CACHE @('--mode', 'lvc', '--upstream', $centralPublic, '--downstream', $WILDCARD, '--control', $WILDCARD) 'cache'
    $cacheControl = started_endpoint 'cache' 'ControlServer' 1 $cacheProcess
    $cacheDownstream = started_endpoint 'cache' 'LastValueCache' 1 $cacheProcess
    $programs['cache'] = $cacheProcess
    $registry = start_program $CACHE @('--mode', 'registry', '--snapshot', $WILDCARD, '--updates', $WILDCARD, '--presence', $WILDCARD,
                                       '--control', $WILDCARD) 'registry'
    $registryControl = started_endpoint 'registry' 'ControlServer' 1 $registry
    $registrySnapshot = started_endpoint 'registry' 'DeviceRegistry' 1 $registry
    $registryUpdates = started_endpoint 'registry' 'DeviceRegistry' 2 $registry
    $registryPresence = started_endpoint 'registry' 'DeviceRegistry' 3 $registry
    $programs['registry'] = $registry

    # a recorder per regional node, the script creates the directory of each, the recorder never creates one
    $recorderProcesses = @{}
    $recorderControl = @{}
    foreach ($node in 1, 2) {
        New-Item -ItemType Directory -Path (Join-Path $WORK_DIRECTORY "recording$node") | Out-Null
        $recorderProcesses[$node] = start_program $RECORDER @('record', '--directory', (Join-Path $WORK_DIRECTORY "recording$node"), '--rotate', '1M',
                                                     '--source', $regional[$node].Output, '--name', "recorder$node", '--control', $WILDCARD) "recorder$node"
        $recorderControl[$node] = started_endpoint "recorder$node" 'ControlServer' 1 $recorderProcesses[$node]
        $programs["recorder$node"] = $recorderProcesses[$node]
    }

    # the dashboard in plain mode on the cache and the alerter on the lossless feed
    $dashboardProcess = start_program $DASHBOARD @('--plain', '--values', $cacheDownstream, '--snapshot', $registrySnapshot,
                                            '--updates', $registryUpdates, '--seed', $SEED) 'dashboard'
    $programs['dashboard'] = $dashboardProcess
    $alerterProcess = start_program $ALERTER @('--rules', (Join-Path $SOURCE_DIRECTORY 'apps/fleet/rules.txt'), '--feed', $centralAlerter,
                                        '--seed', $SEED, '--control', $WILDCARD) 'alerter'
    $alerterControl = started_endpoint 'alerter' 'ControlServer' 1 $alerterProcess
    $programs['alerter'] = $alerterProcess

    # the devices are sharded over both regional proxies, on the live and on the durable path
    # a device in a dropout answers no rate command, so the ramp runs without dropouts
    $devicesProcess = start_program $DEVICES @('--devices', "$DEVICES_TOTAL", '--sensors', "$SENSOR_COUNT", '--sites', "$SITE_COUNT",
                                        '--rate', "$(ramp_rate 0)", '--seed', $SEED, '--dropout-chance', '0', '--live', "$($regional[1].Ingest),$regionalIngest2",
                                        '--bind', $EMPTY, '--durable', "$($regional[1].Input),$regionalInput2", '--layout', 'row',
                                        '--presence', $registryPresence, '--command', $WILDCARD, '--rollout', $EMPTY, '--announce', $EMPTY,
                                        '--control', $WILDCARD) 'devices'
    $devicesControl = started_endpoint 'devices' 'ControlServer' 1 $devicesProcess
    $script:devicesCommand = started_endpoint 'devices' 'DeviceFleet' 1 $devicesProcess
    $programs['devices'] = $devicesProcess

    # check that the kill case is over: the restarted proxy delivers again or had its time to do so, and the given up
    # batches stood still for the time of the backlog, so that a later batch of its device shows every gap in the recording
    function kill_case_over {
        if ($KILL_PROXY_AT -eq 0 -or $restartedText -eq 'failed') { return $true }
        if ($restartedText -eq 'no') { return $false }
        $second = $stopwatch.Elapsed.TotalSeconds
        if ($script:firstCheckSecond -eq 0) { $script:firstCheckSecond = $second }
        $givenUp = statistic $devicesControl 'given_up'
        if ($givenUp -ne $script:lastGivenUp) {
            $script:lastGivenUp = $givenUp
            $script:givenUpSecond = $second
        }
        if ($second -ge ($script:firstCheckSecond + $DRAIN_SECONDS)) { return $true }
        return ($second - $script:givenUpSecond) -gt $BACKLOG_SECONDS `
            -and ((statistic $recorderControl[2] 'records') -gt $recordsAtRestart) `
            -and ((statistic $alerterControl 'samples') -gt $alerterSamplesAtRestart)
    }

    # ramp the rate in steps, kill a regional proxy at the given second and start it again on the same endpoints
    $step = 1
    $killed = $false
    $restartedText = 'no'
    $killSecond = 0
    $firstCheckSecond = 0
    $lastGivenUp = [int64]-1
    $givenUpSecond = 0
    $killedForged = [int64]0
    $killedGivenUp = [int64]0
    $alerterSamplesAtRestart = [int64]0
    $recordsAtRestart = [int64]0
    $stopwatch.Restart()
    $lastRampSecond = 0
    while (-not $devicesProcess.HasExited) {
        check_timeout
        sample_memory
        $elapsed = [int][math]::Floor($stopwatch.Elapsed.TotalSeconds)
        if ($step -lt $RAMP_STEP_COUNT -and $elapsed -ge [int][math]::Floor($RUN_SECONDS * $step / $RAMP_STEP_COUNT)) {
            print_ramp_line ($step - 1) ($RAMP_START + [int64][math]::Floor(($RAMP_END - $RAMP_START) * ($step - 1) / ($RAMP_STEP_COUNT - 1)))
            set_rate (ramp_rate $step)
            $step += 1
        }
        if ($KILL_PROXY_AT -gt 0 -and -not $killed -and $elapsed -ge $KILL_PROXY_AT) {
            $killedForged = (statistic $regional[2].Control 'durable_forged') + (statistic $regional[2].Control 'durable_malformed')
            $killedGivenUp = statistic $devicesControl 'given_up'
            Stop-Process -Id $regional[2].Process.Id -Force -ErrorAction SilentlyContinue
            $null = $regional[2].Process.WaitForExit(10000)
            $programs.Remove('regional2')
            $killed = $true
            $killSecond = $elapsed
        }
        if ($killed -and $restartedText -eq 'no' -and $elapsed -ge ($killSecond + $RESTART_DELAY_SECONDS)) {
            try {
                $regional[2] = start_regional 'regional2b' 2 $regionalIngest2 $regionalInput2 $regionalOutput2
                $restartedText = 'yes'
                $programs['regional2b'] = $regional[2].Process
                $alerterSamplesAtRestart = statistic $alerterControl 'samples'
                $recordsAtRestart = statistic $recorderControl[2] 'records'
            } catch {
                $restartedText = 'failed'
            }
        }
        if ($step -eq $RAMP_STEP_COUNT -and $stopwatch.Elapsed.TotalSeconds -ge $RUN_SECONDS -and (kill_case_over)) {
            break
        }
        Start-Sleep -Seconds 1
    }
    print_ramp_line ($step - 1) $RAMP_END
    stop_program $devicesControl $devicesProcess
    $programs.Remove('devices')

    # the recorders and the alerter drain until their counters stand still for three checks, within the bound
    function wait_for_quiet([string] $endpoint, [string] $key) {
        $previous = [int64]-1
        $quiet = 0
        for ($attempt = 0; $attempt -lt ($DRAIN_SECONDS * 2); $attempt += 1) {
            check_timeout
            $current = statistic $endpoint $key
            if ($current -eq $previous) { $quiet += 1 } else { $quiet = 0 }
            $previous = $current
            if ($quiet -ge 3) { return }
            Start-Sleep -Milliseconds 500
        }
    }
    foreach ($node in 1, 2) {
        wait_for_quiet $recorderControl[$node] 'received'
    }
    wait_for_quiet $alerterControl 'samples'
    sample_memory

    # read the counters of the proxies before they stop, a killed instance reported until its kill
    $proxyReported = $killedForged
    foreach ($node in 1, 2) {
        $proxyReported += (statistic $regional[$node].Control 'durable_forged') + (statistic $regional[$node].Control 'durable_malformed')
    }
    $alerterProxyDropped = statistic $script:centralControl 'alerter_dropped'
    $recordsAtEnd = statistic $recorderControl[2] 'records'
    $recorderFailed = (statistic $recorderControl[1] 'failed') + (statistic $recorderControl[2] 'failed')

    # stop the programs, the recorders, the alerter and the devices print their final lines
    foreach ($node in 1, 2) {
        stop_program $recorderControl[$node] $recorderProcesses[$node]
    }
    stop_program $alerterControl $alerterProcess
    Stop-Process -Id $dashboardProcess.Id -Force -ErrorAction SilentlyContinue
    stop_program $registryControl $registry
    stop_program $cacheControl $cacheProcess
    foreach ($node in 1, 2) {
        stop_program $regional[$node].Control $regional[$node].Process
    }
    stop_program $script:centralControl $central
    if ($relayProcess) {
        Stop-Process -Id $relayProcess.Id -Force -ErrorAction SilentlyContinue
    }

    # replay both recordings as fast as they read
    $replayExitCode = @{}
    foreach ($node in 1, 2) {
        $replay = start_program $RECORDER @('replay', '--directory', (Join-Path $WORK_DIRECTORY "recording$node"), '--speed', '0') "replay$node"
        if (-not $replay.WaitForExit(120000)) {
            Stop-Process -Id $replay.Id -Force
            $replayExitCode[$node] = 124
        } else {
            $replay.WaitForExit()
            $replayExitCode[$node] = $replay.ExitCode
        }
    }
    $replay1 = Join-Path $WORK_DIRECTORY 'replay1.out'
    $replay2 = Join-Path $WORK_DIRECTORY 'replay2.out'
    $replayedBatches = (field $replay1 'batches') + (field $replay2 'batches')
    $batchGaps = (field $replay1 'batch gaps') + (field $replay2 'batch gaps')
    $repeated = (field $replay1 'repeated batches') + (field $replay2 'repeated batches')
    $undecoded = (field $replay1 'undecoded records') + (field $replay2 'undecoded records')
    $skippedBytes = (field $replay1 'skipped bytes') + (field $replay2 'skipped bytes')
    $devicesOut = Join-Path $WORK_DIRECTORY 'devices.out'
    $devicesTaken = field $devicesOut 'batches'
    $devicesGivenUp = field $devicesOut 'given up'
    $generatedBatches = $devicesTaken + $devicesGivenUp
    $alerterSamples = field (Join-Path $WORK_DIRECTORY 'alerter.out') 'samples'
    $alerterGaps = field (Join-Path $WORK_DIRECTORY 'alerter.out') 'gaps'
    $killedText = if ($killed) { 'yes' } else { 'no' }

    # the invariant lines, the same as the shell script prints
    $passed = $replayExitCode[1] -eq 0 -and $replayExitCode[2] -eq 0 -and $replayedBatches -gt 0 -and $undecoded -eq 0 `
        -and $skippedBytes -eq 0 -and $repeated -eq 0 -and $recorderFailed -eq 0
    invariant 'recording replays' $passed `
        "batches=$replayedBatches undecoded=$undecoded skipped_bytes=$skippedBytes repeated=$repeated failed=$recorderFailed"

    $passed = $generatedBatches -gt 0 -and ($replayedBatches + $batchGaps) -eq $generatedBatches
    invariant 'recording equals generated minus gaps' $passed "generated=$generatedBatches replayed=$replayedBatches gaps=$batchGaps"

    $reportedDrops = $devicesGivenUp + $proxyReported
    $killedLost = $batchGaps - $reportedDrops
    $passed = (-not $killed -and $killedLost -eq 0) -or ($killed -and $killedLost -ge 0 -and $killedLost -le $NODE_DURABLE_QUEUE)
    invariant 'gaps equal reported drops' $passed `
        "gaps=$batchGaps given_up=$devicesGivenUp proxy_dropped=$proxyReported lost_in_killed_proxy=$killedLost"

    $alerterLost = $alerterGaps - $alerterProxyDropped
    $passed = $alerterSamples -gt 0 -and ((-not $killed -and -not $RELAY_PROFILE -and $alerterLost -eq 0) `
            -or (($killed -or $RELAY_PROFILE) -and $alerterLost -ge 0))
    invariant 'alerter gaps within reported drops and upstream loss' $passed `
        "samples=$alerterSamples gaps=$alerterGaps proxy_dropped=$alerterProxyDropped lost_upstream=$alerterLost"

    $passed = $KILL_PROXY_AT -eq 0 -or ($killed -and $restartedText -eq 'yes' -and $recordsAtEnd -gt $recordsAtRestart `
            -and $alerterSamples -gt $alerterSamplesAtRestart)
    invariant 'killed proxy restarted and delivered again' $passed `
        "killed=$killedText restarted=$restartedText records_at_restart=$recordsAtRestart records_at_end=$recordsAtEnd given_up_at_kill=$killedGivenUp"

    $dashboardLines = @(Get-Content (Join-Path $WORK_DIRECTORY 'dashboard.out') -ErrorAction SilentlyContinue)
    $passed = @($dashboardLines | Where-Object { $_ -match '[0-9]' }).Count -gt 0
    invariant 'dashboard printed its summary' $passed "lines=$($dashboardLines.Count)"

    $passed = $true
    $memoryDetail = ''
    foreach ($name in @($peakMemory.Keys | Sort-Object)) {
        $memoryDetail += $(if ($memoryDetail) { ' ' } else { '' }) + "$name=$($peakMemory[$name])"
        if ($peakMemory[$name] -gt $RSS_BAND) { $passed = $false }
    }
    invariant 'resident memory within band' $passed "band_mib=$RSS_BAND $memoryDetail"
} catch {
    [Console]::Error.WriteLine($_.Exception.Message)
    $failedCount += 1
} finally {
    # stop the programs that are still running and remove the work directory
    foreach ($process in $startedProcesses) {
        if (-not $process.HasExited) {
            Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
        }
    }
    Remove-Item -Recurse -Force $WORK_DIRECTORY -ErrorAction SilentlyContinue
}
if ($failedCount -gt 0) {
    [Console]::Error.WriteLine("$failedCount invariants failed")
    exit 1
}
exit 0
