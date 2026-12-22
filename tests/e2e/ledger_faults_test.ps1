#
# ledger_faults_test.ps1
#
# Chaos test of the ledger through the hostile relay (L069).
#
# The PowerShell twin of tests/e2e/ledger_faults_test.sh for Windows, it prints the same invariant lines.
# Clients send transfers to a server through tools/hostile_relay.py with a profile (flaky, wan, stall, partition,
# blackhole; corrupt needs CURVE) and a seed, while the audit follower follows the feed through a second relay.
# Every request ends with an answer or OUTCOME_UNKNOWN and its retry report; unknown outcomes are retried with
# their request keys after the faults, so every transfer is applied once.
# netcom_ledger_admin check prints the invariant lines, and verify-audit checks the store of the follower.
# It needs PowerShell 7 (pwsh), the Windows PowerShell 5.1 of the system is too old.
#
# usage: tests/e2e/ledger_faults_test.ps1 [build directory] [--relay PROFILE] [--seed SEED]
#

#Requires -Version 7.0

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# settings with overridable defaults
$SOURCE_DIRECTORY = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$BUILD_DIRECTORY = if ($env:BUILD_DIRECTORY) { $env:BUILD_DIRECTORY } else { Join-Path $SOURCE_DIRECTORY 'build' }
$TIMEOUT_SECONDS = if ($env:TIMEOUT_SECONDS) { [int]$env:TIMEOUT_SECONDS } else { 120 }
$RELAY_PROFILE = if ($env:RELAY_PROFILE) { $env:RELAY_PROFILE } else { 'flaky' }
$SEED = if ($env:SEED) { $env:SEED } else { '7' }

# print the usage text
function print_usage {
    Write-Output 'usage: tests/e2e/ledger_faults_test.ps1 [build directory] [--relay PROFILE] [--seed SEED]'
    Write-Output "  build directory  CMake build directory with the ledger programs (default $BUILD_DIRECTORY)"
    Write-Output "  --relay PROFILE  profile of tools/hostile_relay.py (default $RELAY_PROFILE)"
    Write-Output "  --seed SEED      seed of the relay and of the amounts (default $SEED)"
    Write-Output "  TIMEOUT_SECONDS stops a program after that time (default $TIMEOUT_SECONDS)"
}

# check the arguments
$index = 0
while ($index -lt $args.Count) {
    $argument = $args[$index]
    if ($argument -eq '--help') {
        print_usage
        exit 0
    }
    if ($argument -eq '--relay' -and $index + 1 -lt $args.Count) {
        $RELAY_PROFILE = $args[$index + 1]
        $index += 2
        continue
    }
    if ($argument -eq '--seed' -and $index + 1 -lt $args.Count) {
        $SEED = $args[$index + 1]
        $index += 2
        continue
    }
    if ($argument.StartsWith('-')) {
        [Console]::Error.WriteLine("unexpected argument: $argument")
        print_usage
        exit 64
    }
    $BUILD_DIRECTORY = $argument
    $index += 1
}
$BUILD_DIRECTORY = (Resolve-Path $BUILD_DIRECTORY).Path

$EXECUTABLE_SUFFIX = if ($IsWindows) { '.exe' } else { '' }
$SERVER = Join-Path $BUILD_DIRECTORY "netcom_ledger_server$EXECUTABLE_SUFFIX"
$CLIENT = Join-Path $BUILD_DIRECTORY "netcom_ledger_client$EXECUTABLE_SUFFIX"
$ADMIN = Join-Path $BUILD_DIRECTORY "netcom_ledger_admin$EXECUTABLE_SUFFIX"
$AUDIT = Join-Path $BUILD_DIRECTORY "netcom_ledger_audit$EXECUTABLE_SUFFIX"
$CLI = Join-Path $BUILD_DIRECTORY "netcom_cli$EXECUTABLE_SUFFIX"
$RELAY = Join-Path $SOURCE_DIRECTORY 'tools/hostile_relay.py'
$TRANSFER_COUNT = 16
$FAULT_SECONDS = 25
$FOLLOWER_WAIT_SECONDS = 60
$STOP_WAIT_SECONDS = 10
$OPENING_AMOUNT = 1000000
foreach ($program in @($SERVER, $CLIENT, $ADMIN, $AUDIT, $CLI)) {
    if (-not (Test-Path $program)) {
        [Console]::Error.WriteLine("$program is not built")
        exit 1
    }
}
$PYTHON = if (Get-Command python3 -ErrorAction SilentlyContinue) { 'python3' } elseif (Get-Command python -ErrorAction SilentlyContinue) { 'python' } else { $null }
if (-not $PYTHON) {
    [Console]::Error.WriteLine('python3 is needed for tools/hostile_relay.py')
    exit 1
}
$WORK_DIRECTORY = Join-Path ([System.IO.Path]::GetTempPath()) "ledger-faults-test-$PID"
New-Item -ItemType Directory -Path $WORK_DIRECTORY | Out-Null
$DATABASE = Join-Path $WORK_DIRECTORY 'ledger.db'
$STORE = Join-Path $WORK_DIRECTORY 'audit.journal'

# count the cases
$passedCount = 0
$failedCount = 0
$startedProcesses = @()
$programNumber = 0

# report a case
function report([string] $name, [bool] $passed) {
    if ($passed) {
        Write-Output "passed   $name"
        $script:passedCount += 1
    } else {
        [Console]::Error.WriteLine("failed   $name")
        $script:failedCount += 1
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

# wait for a program and expose its exit code, stop it after the timeout
function wait_for_program($process) {
    if (-not $process.WaitForExit($TIMEOUT_SECONDS * 1000)) {
        Stop-Process -Id $process.Id -Force
        return 124
    }
    $process.WaitForExit()
    return $process.ExitCode
}

# wait until the output file of a program holds a line that matches the pattern and expose the endpoint of that line
function wait_for_endpoint([string] $name, [string] $pattern) {
    $file = Join-Path $WORK_DIRECTORY "$name.out"
    for ($attempt = 0; $attempt -lt 100; $attempt += 1) {
        $matchedLine = Get-Content $file -ErrorAction SilentlyContinue | Where-Object { $_ -match $pattern } | Select-Object -First 1
        if ($matchedLine) {
            return ($matchedLine -replace '^Started [A-Za-z]+ on ', '')
        }
        Start-Sleep -Milliseconds 100
    }
    return $null
}

# run a program to its end, keep its output in the variable out and expose its exit code
function run_program([string] $program, [string[]] $arguments) {
    $script:programNumber += 1
    $process = start_program $program $arguments "run-$($script:programNumber)"
    $exitCode = wait_for_program $process
    $script:out = (Get-Content (Join-Path $WORK_DIRECTORY "run-$($script:programNumber).out") -Raw -ErrorAction SilentlyContinue)
    if ($null -eq $script:out) { $script:out = '' }
    return $exitCode
}

# run the client to its end against an endpoint list
function run_client([string] $servers, [string[]] $arguments) {
    return run_program $CLIENT (@('--insecure', '--server', $servers, '--seed', $SEED) + $arguments)
}

# get the value of a "name: value" line of the client output
function get_field([string] $text, [string] $name) {
    $matched = [regex]::Match($text, "(?m)^$([regex]::Escape($name)): (.*?)\r?$")
    if ($matched.Success) { return $matched.Groups[1].Value }
    return ''
}

# get the 32 hexadecimal digits of the request key of a transfer
function get_request_key([int] $number) {
    return ('{0:x32}' -f $number)
}

# get the amount in cents of a transfer, it depends on the seed and the number
function get_amount([int] $number) {
    return (([int]$SEED * 31 + $number * 17) % 90 + 10)
}

# start a relay in front of an endpoint with the profile of the run for a bounded time and expose its endpoint
function start_relay([string] $name, [string] $target) {
    $null = start_program $PYTHON @('-u', $RELAY, '--target', ($target -replace '^tcp://', ''), '--listen', '127.0.0.1:0',
                                    '--profile', $RELAY_PROFILE, '--seed', $SEED, '--until', "$FAULT_SECONDS",
                                    '--log', (Join-Path $WORK_DIRECTORY "$name.log")) $name
    return wait_for_endpoint $name '^Started HostileRelay on tcp://127\.0\.0\.1:[0-9]+$'
}

# stop a program through its control endpoint, then by force after a bounded wait
function stop_program($process, [string] $control) {
    if ($null -eq $process) {
        return
    }
    if ($control) {
        $null = run_program $CLI @('control', $control, 'stop')
    }
    if (-not $process.WaitForExit($STOP_WAIT_SECONDS * 1000)) {
        Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
        $null = $process.WaitForExit($STOP_WAIT_SECONDS * 1000)
    }
}

# get the number of records of a chain from a "chain valid: N records" line, empty when it is not valid
function get_chain_count([string[]] $arguments) {
    $exitCode = run_program $ADMIN (@('verify-audit') + $arguments)
    $matched = [regex]::Match($script:out, '(?m)^chain valid: ([0-9]+) records')
    if ($exitCode -eq 0 -and $matched.Success) { return $matched.Groups[1].Value }
    return ''
}

try {
    # the server with its audit feed
    $server = start_program $SERVER @('--insecure', '--database', $DATABASE, '--endpoint', 'tcp://127.0.0.1:*', '--audit-endpoint', 'tcp://127.0.0.1:*',
                                      '--control', 'tcp://127.0.0.1:*', '--workers', '2', '--seed', $SEED) 'server'
    $serverEndpoint = wait_for_endpoint 'server' '^Started LedgerServer on tcp://127\.0\.0\.1:[0-9]+$'
    $auditEndpoint = wait_for_endpoint 'server' '^Started AuditPublisher on tcp://127\.0\.0\.1:[0-9]+$'
    if (-not $serverEndpoint -or -not $auditEndpoint) {
        [Console]::Error.WriteLine('the server did not start')
        exit 1
    }
    $serverControl = "$(wait_for_endpoint 'server' '^Started ControlServer on tcp://127\.0\.0\.1:[0-9]+$')"

    # the relays in front of the requests and in front of the feed
    $requestRelay = start_relay 'request-relay' $serverEndpoint
    $feedRelay = start_relay 'feed-relay' $auditEndpoint
    if (-not $requestRelay -or -not $feedRelay) {
        [Console]::Error.WriteLine('a relay did not start')
        exit 1
    }
    report "server and relays with the profile $RELAY_PROFILE and the seed $SEED" $true

    # the follower follows the feed through its relay and fills gaps from the server
    $follower = start_program $AUDIT @('--insecure', '--follow', $feedRelay, '--server', $serverEndpoint, '--store', $STORE,
                                       '--control', 'tcp://127.0.0.1:*', '--seed', $SEED) 'follower'
    $followerStarted = wait_for_endpoint 'follower' '^Started AuditFollower on '
    report 'audit follower started' ($null -ne $followerStarted)

    # the accounts are opened straight on the server, the faults start with the transfers
    $exitCode = run_client $serverEndpoint @('open', 'alice', "$OPENING_AMOUNT")
    $opened = $exitCode -eq 0 -and $out -match '(?m)^status: ACCEPTED'
    $exitCode = run_client $serverEndpoint @('open', 'bob', '0')
    report 'accounts opened' ($opened -and $exitCode -eq 0 -and $out -match '(?m)^status: ACCEPTED')

    # every request through the relay ends with ACCEPTED or OUTCOME_UNKNOWN and its report, never with another status
    $otherCount = 0
    $unknownNumbers = @()
    $totalAmount = 0
    for ($number = 1; $number -le $TRANSFER_COUNT; $number += 1) {
        $amount = get_amount $number
        $totalAmount += $amount
        $exitCode = run_client $requestRelay @('transfer', 'alice', 'bob', "$amount", '--request-key', (get_request_key $number))
        $status = get_field $out 'status'
        if ($status -eq 'OUTCOME_UNKNOWN' -or ($exitCode -ne 0 -and $status -eq '')) {
            $unknownNumbers += $number
        } elseif ($status -ne 'ACCEPTED') {
            $otherCount += 1
        }
    }
    Write-Output "info     profile=$RELAY_PROFILE seed=$SEED transfers=$TRANSFER_COUNT unknown=$($unknownNumbers.Count)"
    if ($otherCount -eq 0) {
        report 'every request ended ACCEPTED or OUTCOME_UNKNOWN' $true
    } else {
        report "every request ended ACCEPTED or OUTCOME_UNKNOWN ($otherCount other)" $false
    }

    # the unknown outcomes are repeated with their request keys straight on the server
    $retryFailed = 0
    foreach ($number in $unknownNumbers) {
        $exitCode = run_client $serverEndpoint @('transfer', 'alice', 'bob', "$(get_amount $number)", '--request-key', (get_request_key $number))
        if ($exitCode -ne 0 -or $out -notmatch '(?m)^status: ACCEPTED') { $retryFailed += 1 }
    }
    if ($retryFailed -eq 0) {
        report "unknown outcomes repeated with their keys are answered ACCEPTED ($($unknownNumbers.Count) repeated)" $true
    } else {
        report "unknown outcomes repeated with their keys are answered ACCEPTED ($retryFailed failed)" $false
    }

    # every transfer is in the statement once, whatever the faults did
    $exitCode = run_client $serverEndpoint @('statement', 'alice')
    $transferLines = ([regex]::Matches($out, '(?m)^line: [0-9]+ transfer ')).Count
    report "statement of alice shows every transfer once ($transferLines of $TRANSFER_COUNT)" ($exitCode -eq 0 -and $transferLines -eq $TRANSFER_COUNT)
    $expectedBob = '{0}.{1:d2} EUR' -f [math]::Floor($totalAmount / 100), ($totalAmount % 100)
    $exitCode = run_client $serverEndpoint @('balance', 'bob')
    report "balance of bob is the sum of the amounts ($expectedBob)" ($exitCode -eq 0 -and (get_field $out 'balance') -eq $expectedBob)

    # the follower stores the whole chain of the shard in spite of the faults of its feed
    $databaseCount = get_chain_count @('--database', $DATABASE)
    $storeCount = ''
    for ($attempt = 0; $attempt -lt $FOLLOWER_WAIT_SECONDS * 2; $attempt += 1) {
        $storeCount = get_chain_count @('--journal', $STORE)
        if ($storeCount -ne '' -and $storeCount -eq $databaseCount) {
            break
        }
        Start-Sleep -Milliseconds 500
    }
    report "verify-audit of the store of the follower: $storeCount records like the database" ($databaseCount -ne '' -and $storeCount -eq $databaseCount)

    # the follower reports no broken chain
    $followerControl = wait_for_endpoint 'follower' '^Started ControlServer on tcp://127\.0\.0\.1:[0-9]+$'
    $null = run_program $CLI @('control', $followerControl, 'statistics')
    $broken = [regex]::Match($out, '(?m)^broken\s+([0-9]+)')
    report 'the audit follower counts no broken chain' ($broken.Success -and $broken.Groups[1].Value -eq '0')
    stop_program $follower "$followerControl"

    # the invariant lines of the database at rest
    stop_program $server $serverControl
    $checkExitCode = run_program $ADMIN @('check', '--database', $DATABASE)
    ([regex]::Matches($out, '(?m)^invariant,ledger,.*$')) | ForEach-Object { Write-Output $_.Value.TrimEnd() }
    report 'invariants of the database' ($checkExitCode -eq 0)
} finally {
    $startedProcesses | ForEach-Object { if (-not $_.HasExited) { Stop-Process -Id $_.Id -Force -ErrorAction SilentlyContinue } }
    Remove-Item -Recurse -Force $WORK_DIRECTORY -ErrorAction SilentlyContinue
}

# every case ran, the exit code tells whether all of them passed
Write-Output "result   passed=$passedCount failed=$failedCount"
if ($failedCount -gt 0) {
    exit 1
}
exit 0
