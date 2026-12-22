#
# fleet_web_test.ps1
#
# End-to-end test of the browser dashboard relay of the fleet, with real processes on 127.0.0.1 (L119).
#
# The PowerShell twin of tests/e2e/fleet_web_test.sh for Windows, it builds nothing either.
# The build directory must be a WebSocket test build that holds netcom_fleet_web
# (tools/run_websocket_test.ps1 --build-dir build-ws); another build skips the script with exit 0.
# It runs the same programs and browsers in the same order and prints the same
# "invariant,fleet_web,NAME,ok|FAILED,DETAIL" lines as the shell script.
# It needs PowerShell 7 (pwsh), the Windows PowerShell 5.1 of the system is too old.
#
# usage: tests/e2e/fleet_web_test.ps1 [build directory] [--devices N] [--seconds S] [--seed N]
#

#Requires -Version 7.0

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# settings with overridable defaults
$SOURCE_DIRECTORY = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$BUILD_DIRECTORY = if ($env:BUILD_DIRECTORY) { $env:BUILD_DIRECTORY } else { Join-Path $SOURCE_DIRECTORY 'build-ws' }
$TIMEOUT_SECONDS = if ($env:TIMEOUT_SECONDS) { [int]$env:TIMEOUT_SECONDS } else { 180 }
$DEFAULT_DEVICE_COUNT = '20'
$DEFAULT_RUN_SECONDS = '12'
$DEFAULT_SEED = '1'
$DEVICE_COUNT = $DEFAULT_DEVICE_COUNT
$RUN_SECONDS = $DEFAULT_RUN_SECONDS
$SEED = $DEFAULT_SEED

# print the usage text
function print_usage {
    Write-Output 'usage: tests/e2e/fleet_web_test.ps1 [build directory] [--devices N] [--seconds S] [--seed N]'
    Write-Output "  build directory  WebSocket test build directory with netcom_fleet_web (default $BUILD_DIRECTORY)"
    Write-Output "  --devices N      simulated devices on two sites (default $DEFAULT_DEVICE_COUNT)"
    Write-Output "  --seconds S      seconds that the devices publish, at least 10 (default $DEFAULT_RUN_SECONDS)"
    Write-Output "  --seed N         seed of the devices (default $DEFAULT_SEED)"
    Write-Output "  TIMEOUT_SECONDS  stops the whole run after that time (default $TIMEOUT_SECONDS)"
}

# read the arguments
$index = 0
while ($index -lt $args.Count) {
    $argument = [string]$args[$index]
    switch ($argument) {
        '--help' { print_usage; exit 0 }
        '--devices' { $DEVICE_COUNT = [string]$args[$index + 1]; $index += 2; continue }
        '--seconds' { $RUN_SECONDS = [string]$args[$index + 1]; $index += 2; continue }
        '--seed' { $SEED = [string]$args[$index + 1]; $index += 2; continue }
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

# the numbers are whole numbers, a fleet has a device on every site, the browsers need ten seconds of samples
$SENSOR_COUNT = 2
$SITE_COUNT = 2
$MINIMUM_SECONDS = 10
if ($DEVICE_COUNT -notmatch '^[0-9]+$' -or $RUN_SECONDS -notmatch '^[0-9]+$' -or $SEED -notmatch '^[0-9]+$' `
        -or [int]$DEVICE_COUNT -lt $SITE_COUNT -or [int]$RUN_SECONDS -lt $MINIMUM_SECONDS) {
    [Console]::Error.WriteLine("the values are whole numbers, at least $SITE_COUNT devices and $MINIMUM_SECONDS seconds")
    print_usage
    exit 64
}

$BUILD_DIRECTORY = (Resolve-Path $BUILD_DIRECTORY).Path
$EXECUTABLE_SUFFIX = if ($IsWindows) { '.exe' } else { '' }
$DEVICES = Join-Path $BUILD_DIRECTORY "netcom_fleet_devices$EXECUTABLE_SUFFIX"
$PROXY = Join-Path $BUILD_DIRECTORY "netcom_fleet_proxy$EXECUTABLE_SUFFIX"
$WEB = Join-Path $BUILD_DIRECTORY "netcom_fleet_web$EXECUTABLE_SUFFIX"
$CLI = Join-Path $BUILD_DIRECTORY "netcom_cli$EXECUTABLE_SUFFIX"
$ZWS_CLIENT = Join-Path $SOURCE_DIRECTORY 'tools/zws_client.py'
foreach ($program in @($DEVICES, $PROXY, $CLI)) {
    if (-not (Test-Path $program)) {
        [Console]::Error.WriteLine("$program is not built")
        exit 1
    }
}

# a build without the WebSocket transport has no netcom_fleet_web, the smoke of every script passes it by
if (-not (Test-Path $WEB)) {
    Write-Output "skipped  netcom_fleet_web: $BUILD_DIRECTORY is no WebSocket test build"
    exit 0
}
$PYTHON = if (Get-Command python3 -ErrorAction SilentlyContinue) { 'python3' } elseif (Get-Command python -ErrorAction SilentlyContinue) { 'python' } else { $null }
if (-not $PYTHON) {
    [Console]::Error.WriteLine('python3 is needed for the browsers')
    exit 1
}
$WORK_DIRECTORY = Join-Path ([System.IO.Path]::GetTempPath()) "fleet-web-test-$PID"
New-Item -ItemType Directory -Path $WORK_DIRECTORY | Out-Null
$WILDCARD = 'tcp://127.0.0.1:*'
$WEB_WILDCARD = 'ws://127.0.0.1:*/fleet'
$TCP_PATTERN = 'tcp://127\.0\.0\.1:[0-9]+$'
$WEB_PATTERN = 'ws://127\.0\.0\.1:[0-9]+/fleet$'
$EMPTY = '""'
$PUBLIC_PREFIX = 'site1.'
$DEVICE_PREFIX = 'site1.dev0001.'
$CONNECTION_LIMIT = 2
$SMALL_FRAME_SIZE = 32
$SUBSCRIPTION_SIZE = 256
$failedCount = 0
$startedProcesses = @()
$stopwatch = [System.Diagnostics.Stopwatch]::StartNew()

# report an invariant as the line that the shell script prints too
function invariant([string] $name, [bool] $passed, [string] $detail) {
    if ($passed) {
        Write-Output "invariant,fleet_web,$name,ok,$detail"
    } else {
        Write-Output "invariant,fleet_web,$name,FAILED,$detail"
        $script:failedCount += 1
    }
}

# the whole run must end in time, every wait of the script checks the bound
function check_timeout {
    if ($stopwatch.Elapsed.TotalSeconds -ge $TIMEOUT_SECONDS) {
        throw "fleet_web_test: timeout after $TIMEOUT_SECONDS s"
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
# the last of them, throw when the program ends or the lines do not come within 20 s
function started_endpoint([string] $name, [string] $class, [int] $number, $process, [string] $pattern) {
    $file = Join-Path $WORK_DIRECTORY "$name.out"
    for ($attempt = 0; $attempt -lt 200; $attempt += 1) {
        $lines = @(Get-Content $file -ErrorAction SilentlyContinue | Where-Object { $_ -match "^Started $class on $pattern" })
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

# get the statistics of a program as a table of counters, empty when the program does not answer;
# netcom_fleet_web sets its counters between two polls of 100 ms and a request gets those of the poll before,
# so the request waits for two polls
function read_statistics([string] $endpoint) {
    Start-Sleep -Milliseconds 200
    $statistics = @{}
    $text = (& $CLI control $endpoint statistics --timeout 1000 2>$null | Out-String)
    foreach ($matched in [regex]::Matches($text, '(?m)^([a-z_]+)\s+(\d+)\s*$')) {
        $statistics[$matched.Groups[1].Value] = [int64]$matched.Groups[2].Value
    }
    return $statistics
}

# get one counter of a table, 0 when it is missing
function statistic($statistics, [string] $key) {
    if ($statistics.ContainsKey($key)) { return $statistics[$key] }
    return [int64]0
}

# stop a program through its control endpoint, then by force, and wait for it
function stop_program([string] $endpoint, $process) {
    & $CLI control $endpoint stop --timeout 1000 *> $null
    if (-not $process.WaitForExit(10000)) {
        Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
    }
}

# wait for a program within the bound of the run
function wait_program($process) {
    while (-not $process.WaitForExit(100)) {
        check_timeout
    }
}

# get the lines of the output of a browser
function browser_lines([string] $name) {
    return @(Get-Content (Join-Path $WORK_DIRECTORY "$name.out") -ErrorAction SilentlyContinue)
}

# get a number of the summary line of a browser, such as samples or gaps, -1 without the line
function summary_number([string] $name, [string] $key) {
    $values = @(browser_lines $name | Where-Object { $_ -match "^received .* $key (\d+)" } | ForEach-Object { $Matches[1] })
    if ($values.Count -gt 0) { return [int64]$values[$values.Count - 1] }
    return [int64]-1
}

# get the topics of the sample lines of a browser
function sample_topics([string] $name) {
    return @(browser_lines $name | Where-Object { $_ -match '^sample ' } | ForEach-Object { ($_ -split ' ')[1] })
}

# run a browser that subscribes to a prefix for some seconds, its lines go to files of the work directory
function start_browser([string] $name, [string] $endpoint, [string] $prefix, [int] $seconds) {
    $subscription = if ($prefix) { $prefix } else { $EMPTY }
    return start_program $PYTHON @($ZWS_CLIENT, $endpoint, '--subscribe', $subscription, '--fleet', '--seconds', "$seconds") $name
}

try {
    # the central proxy without a durable path
    $proxyProcess = start_program $PROXY @('--mode', 'metrics', '--ingest', $WILDCARD, '--public', $WILDCARD, '--alerter', $EMPTY,
                                    '--durable-input', $EMPTY, '--interval', '3600', '--control', $WILDCARD) 'proxy'
    $proxyControl = started_endpoint 'proxy' 'ControlServer' 1 $proxyProcess $TCP_PATTERN
    $proxyIngest = started_endpoint 'proxy' 'IngestProxy' 1 $proxyProcess $TCP_PATTERN
    $proxyPublic = started_endpoint 'proxy' 'IngestProxy' 2 $proxyProcess $TCP_PATTERN

    # the relay of the public site with room for two browsers, and a relay whose frame cap is below every sample
    $webProcess = start_program $WEB @('--upstream', $proxyPublic, '--web', $WEB_WILDCARD, '--public', $PUBLIC_PREFIX,
                                '--max-connections', "$CONNECTION_LIMIT", '--control', $WILDCARD) 'web'
    $webControl = started_endpoint 'web' 'ControlServer' 1 $webProcess $TCP_PATTERN
    $webEndpoint = started_endpoint 'web' 'WebRelay' 1 $webProcess $WEB_PATTERN
    $smallWebProcess = start_program $WEB @('--upstream', $proxyPublic, '--web', $WEB_WILDCARD, '--public', $PUBLIC_PREFIX,
                                     '--max-frame', "$SMALL_FRAME_SIZE", '--control', $WILDCARD) 'small_web'
    $smallWebControl = started_endpoint 'small_web' 'ControlServer' 1 $smallWebProcess $TCP_PATTERN
    $smallWebEndpoint = started_endpoint 'small_web' 'WebRelay' 1 $smallWebProcess $WEB_PATTERN
    invariant 'web_started' $true "netcom_fleet_web on $webEndpoint and $smallWebEndpoint"

    # the devices publish on the live path on two sites for the run and end by themselves
    $devicesProcess = start_program $DEVICES @('--devices', $DEVICE_COUNT, '--sensors', "$SENSOR_COUNT", '--sites', "$SITE_COUNT",
                                        '--seed', $SEED, '--dropout-chance', '0', '--live', $proxyIngest, '--bind', $EMPTY,
                                        '--durable', $EMPTY, '--presence', $EMPTY, '--command', $EMPTY, '--rollout', $EMPTY,
                                        '--announce', $EMPTY, '--duration', $RUN_SECONDS, '--control', $WILDCARD) 'devices'
    Start-Sleep -Seconds 1

    # a browser of every topic for most of the run and a browser of one device for three seconds
    $browserSeconds = [int]$RUN_SECONDS - 3
    $allBrowser = start_browser 'all_browser' $webEndpoint '' $browserSeconds
    $deviceBrowser = start_browser 'device_browser' $webEndpoint $DEVICE_PREFIX 3
    Start-Sleep -Seconds 1

    # a third browser finds both places taken
    $refusedBefore = statistic (read_statistics $webControl) 'refused'
    wait_program (start_browser 'third_browser' $webEndpoint '' 2)
    $refusedAfter = statistic (read_statistics $webControl) 'refused'
    # the shutdown may reach the connection before or after libzmq answered the upgrade, a browser without an answer
    # prints no summary and received nothing
    $thirdSamples = summary_number 'third_browser' 'samples'
    $thirdEnds = @(browser_lines 'third_browser' | Where-Object { $_ -match 'the server (closed the connection|refused the upgrade)' } | ForEach-Object { $Matches[0] })
    if ($IsWindows) {
        # the relay has no connection limit on Windows, the shutdown aborts libzmq 4.3.5
        invariant 'connection_limit' ($thirdEnds.Count -eq 0 -and $thirdSamples -gt 0 -and $refusedAfter -eq 0) `
            "not enforced on Windows, third browser with $CONNECTION_LIMIT open: samples $thirdSamples, refused $refusedAfter"
    } elseif ($thirdEnds.Count -gt 0 -and $thirdSamples -le 0 -and $refusedAfter -gt $refusedBefore) {
        $thirdEnd = $thirdEnds[$thirdEnds.Count - 1]
        invariant 'connection_limit' $true "third browser shut down with $CONNECTION_LIMIT open ($thirdEnd), refused $refusedAfter"
    } else {
        invariant 'connection_limit' $false "samples $thirdSamples, refused $refusedBefore to $refusedAfter"
    }

    # the browser of one device sees that device only
    wait_program $deviceBrowser
    $deviceSamples = summary_number 'device_browser' 'samples'
    $deviceOthers = @(sample_topics 'device_browser' | Where-Object { -not $_.StartsWith($DEVICE_PREFIX) }).Count
    if ($deviceSamples -gt 0 -and $deviceOthers -eq 0) {
        invariant 'device_prefix' $true "$deviceSamples samples of $DEVICE_PREFIX and no other topic"
    } else {
        invariant 'device_prefix' $false "$deviceSamples samples, $deviceOthers of other topics"
    }

    # a subscription one byte above the size limit ends its connection before the relay reads it
    $subscriptionsBefore = statistic (read_statistics $webControl) 'subscriptions'
    wait_program (start_browser 'long_browser' $webEndpoint ('s' * $SUBSCRIPTION_SIZE) 2)
    $subscriptionsAfter = statistic (read_statistics $webControl) 'subscriptions'
    $longClosed = @(browser_lines 'long_browser' | Where-Object { $_ -match 'the server closed the connection' }).Count -gt 0
    if ($longClosed -and $subscriptionsAfter -eq $subscriptionsBefore) {
        invariant 'subscription_size' $true "a subscription of $($SUBSCRIPTION_SIZE + 1) bytes closed the connection"
    } else {
        invariant 'subscription_size' $false "subscriptions $subscriptionsBefore to $subscriptionsAfter"
    }

    # the relay with the small cap relays nothing and counts every sample
    wait_program (start_browser 'small_browser' $smallWebEndpoint '' 2)
    $smallSamples = summary_number 'small_browser' 'samples'
    $smallStatistics = read_statistics $smallWebControl
    $smallOversize = statistic $smallStatistics 'oversize'
    $smallRelayed = statistic $smallStatistics 'relayed'
    if ($smallSamples -eq 0 -and $smallOversize -gt 0 -and $smallRelayed -eq 0) {
        invariant 'frame_cap' $true "$smallOversize publications above $SMALL_FRAME_SIZE bytes, none relayed"
    } else {
        invariant 'frame_cap' $false "samples $smallSamples, oversize $smallOversize, relayed $smallRelayed"
    }

    # the browser of every topic decoded the public site only, without a gap, and stayed until its time was up
    wait_program $allBrowser
    $allSamples = summary_number 'all_browser' 'samples'
    $allTopics = summary_number 'all_browser' 'topics'
    $allGaps = summary_number 'all_browser' 'gaps'
    $allSkipped = summary_number 'all_browser' 'skipped'
    $allPrivate = @(sample_topics 'all_browser' | Where-Object { -not $_.StartsWith($PUBLIC_PREFIX) }).Count
    $publicDeviceCount = [int][math]::Floor(([int]$DEVICE_COUNT + $SITE_COUNT - 1) / $SITE_COUNT)
    $expectedTopics = $publicDeviceCount * $SENSOR_COUNT
    if ($allSamples -gt 0 -and $allPrivate -eq 0 -and $allTopics -eq $expectedTopics) {
        invariant 'public_only' $true "$allSamples samples of $allTopics topics, all of $PUBLIC_PREFIX"
    } else {
        invariant 'public_only' $false "$allSamples samples of $allTopics topics ($expectedTopics), $allPrivate private"
    }
    if ($allGaps -eq 0 -and $allSkipped -eq 1) {
        invariant 'decoded' $true 'every publication decoded, no gap, the one skipped message is the routing id'
    } else {
        invariant 'decoded' $false "gaps $allGaps, skipped $allSkipped"
    }
    $allLines = browser_lines 'all_browser'
    $lastLine = if ($allLines.Count -gt 0) { $allLines[$allLines.Count - 1] } else { '' }
    if ($lastLine -match ': the time was up$' -and -not $webProcess.HasExited) {
        invariant 'no_heartbeat' $true "a bare ZWS2.0 browser stayed $browserSeconds s, the relay runs"
    } else {
        invariant 'no_heartbeat' $false $lastLine
    }

    # the counters of the relay add up
    wait_program $devicesProcess
    $webStatistics = read_statistics $webControl
    $received = statistic $webStatistics 'received'
    $relayed = statistic $webStatistics 'relayed'
    $dropped = statistic $webStatistics 'dropped'
    $oversize = statistic $webStatistics 'oversize'
    $passed = $received -gt 0 -and $received -eq ($relayed + $dropped + $oversize) -and $dropped -eq 0
    invariant 'relay_counters' $passed "received $received, relayed $relayed, dropped $dropped, oversize $oversize"

    # stop the relays and the proxy
    stop_program $smallWebControl $smallWebProcess
    stop_program $webControl $webProcess
    stop_program $proxyControl $proxyProcess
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

# report the result
Write-Output "fleet_web_test: $failedCount failed"
if ($failedCount -gt 0) {
    exit 1
}
exit 0
