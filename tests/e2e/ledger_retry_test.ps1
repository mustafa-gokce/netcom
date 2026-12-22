#
# ledger_retry_test.ps1
#
# End-to-end test of the idempotent retries and the failover of the ledger client (L063).
#
# The PowerShell twin of tests/e2e/ledger_retry_test.sh for Windows, it prints the same invariant lines.
# Two servers share one database; the first is reached through tools/hostile_relay.py with the flaky profile.
# The client sends its transfers with --server <relay>,<second server>, and the first server is stopped in the
# middle, so requests are retried with the same request key and fail over to the second server.
# A transfer sent again by hand with --request-key is answered from its stored response.
# The statements show every transfer once; the retry reports name the attempts and the endpoints.
# netcom_ledger_admin check prints the invariant lines, "no transfer applied twice" among them.
# It needs PowerShell 7 (pwsh), the Windows PowerShell 5.1 of the system is too old.
#
# usage: tests/e2e/ledger_retry_test.ps1 [build directory] [--seed SEED]
#

#Requires -Version 7.0

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# settings with overridable defaults
$SOURCE_DIRECTORY = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$BUILD_DIRECTORY = if ($env:BUILD_DIRECTORY) { $env:BUILD_DIRECTORY } else { Join-Path $SOURCE_DIRECTORY 'build' }
$TIMEOUT_SECONDS = if ($env:TIMEOUT_SECONDS) { [int]$env:TIMEOUT_SECONDS } else { 120 }
$SEED = if ($env:SEED) { $env:SEED } else { '11' }

# print the usage text
function print_usage {
    Write-Output 'usage: tests/e2e/ledger_retry_test.ps1 [build directory] [--seed SEED]'
    Write-Output "  build directory  CMake build directory with the ledger programs (default $BUILD_DIRECTORY)"
    Write-Output "  --seed SEED      seed of the relay profile (default $SEED)"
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
$RELAY = Join-Path $SOURCE_DIRECTORY 'tools/hostile_relay.py'
$TRANSFER_COUNT = 12
$KILL_AFTER_COUNT = 5
$HAND_RETRY_COUNT = 3
$OPENING_AMOUNT = 1000000
$TRANSFER_AMOUNT = 100
foreach ($program in @($SERVER, $CLIENT, $ADMIN)) {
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
$WORK_DIRECTORY = Join-Path ([System.IO.Path]::GetTempPath()) "ledger-retry-test-$PID"
New-Item -ItemType Directory -Path $WORK_DIRECTORY | Out-Null
$DATABASE = Join-Path $WORK_DIRECTORY 'ledger.db'

# count the cases
$passedCount = 0
$failedCount = 0
$startedProcesses = @()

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

# run the client to its end, keep its output in the variable out and expose its exit code
function run_client([string] $servers, [string[]] $arguments) {
    $clientArguments = @('--insecure', '--server', $servers, '--seed', $SEED) + $arguments
    $process = start_program $CLIENT $clientArguments 'client'
    $exitCode = wait_for_program $process
    $script:out = (Get-Content (Join-Path $WORK_DIRECTORY 'client.out') -Raw -ErrorAction SilentlyContinue)
    if ($null -eq $script:out) { $script:out = '' }
    return $exitCode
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

# start a server on the shared database and expose its bound endpoint
function start_server([string] $name) {
    $arguments = @('--insecure', '--database', $DATABASE, '--endpoint', 'tcp://127.0.0.1:*', '--audit-endpoint', 'none',
                   '--control', 'tcp://127.0.0.1:*', '--workers', '2', '--seed', $SEED)
    $process = start_program $SERVER $arguments $name
    $endpoint = wait_for_endpoint $name '^Started LedgerServer on tcp://127\.0\.0\.1:[0-9]+$'
    return @{ Process = $process; Endpoint = $endpoint }
}

try {
    # two servers on one WAL database
    $first = start_server 'first'
    $second = start_server 'second'
    if (-not $first.Endpoint -or -not $second.Endpoint) {
        [Console]::Error.WriteLine('a server did not start')
        exit 1
    }
    report 'two servers on one database' $true

    # the first server is reached through the relay with the flaky profile
    $relay = start_program $PYTHON @('-u', $RELAY, '--target', ($first.Endpoint -replace '^tcp://', ''), '--listen', '127.0.0.1:0',
                                     '--profile', 'flaky', '--seed', $SEED, '--log', (Join-Path $WORK_DIRECTORY 'relay.log')) 'relay'
    $relayEndpoint = wait_for_endpoint 'relay' '^Started HostileRelay on tcp://127\.0\.0\.1:[0-9]+$'
    if (-not $relayEndpoint) {
        [Console]::Error.WriteLine('the relay did not start')
        exit 1
    }
    report 'relay with the flaky profile' $true
    $secondEndpoint = $second.Endpoint
    $endpointList = "$relayEndpoint,$secondEndpoint"

    # open the accounts through the second server, which the relay does not touch
    $exitCode = run_client $secondEndpoint @('open', 'alice', "$OPENING_AMOUNT")
    $opened = $exitCode -eq 0 -and $out -match '(?m)^status: ACCEPTED'
    $exitCode = run_client $secondEndpoint @('open', 'bob', '0')
    report 'accounts opened' ($opened -and $exitCode -eq 0 -and $out -match '(?m)^status: ACCEPTED')

    # send the transfers with the relay first in the list, and stop the first server in the middle
    # a client run that ends without ACCEPTED is sent again by hand with the same key, at most three times with a backoff
    $transferOutputs = @{}
    $acceptedCount = 0
    $failedOverCount = 0
    $retriedCount = 0
    $handRetryTotal = 0
    $stopped = $false
    $firstStoppedInMiddle = $false
    for ($number = 1; $number -le $TRANSFER_COUNT; $number += 1) {
        if ($number -eq $KILL_AFTER_COUNT + 1 -and -not $stopped) {
            Stop-Process -Id $first.Process.Id -Force
            $first.Process.WaitForExit()
            $firstStoppedInMiddle = $true
            $stopped = $true
        }
        $key = get_request_key $number
        $handRetries = 0
        while ($true) {
            $exitCode = run_client $endpointList @('transfer', 'alice', 'bob', "$TRANSFER_AMOUNT", '--request-key', $key)
            if ($exitCode -eq 0 -and $out -match '(?m)^status: ACCEPTED') {
                break
            }
            $handRetries += 1
            if ($handRetries -gt $HAND_RETRY_COUNT) {
                break
            }
            Start-Sleep -Milliseconds (500 * $handRetries)
        }
        $handRetryTotal += $handRetries
        $transferOutputs[$number] = $out
        if ($out -match '(?m)^status: ACCEPTED') {
            $acceptedCount += 1
        }
        $reportLine = get_field $out 'report'
        if ($reportLine) {
            $retriedCount += 1
            if ($reportLine.Contains($secondEndpoint)) {
                $failedOverCount += 1
            }
        }
    }
    report 'first server stopped in the middle' $firstStoppedInMiddle
    report "every transfer answered ACCEPTED ($acceptedCount of $TRANSFER_COUNT)" ($acceptedCount -eq $TRANSFER_COUNT)
    report 'a request failed over to the second server' ($failedOverCount -ge 1)
    Write-Output "info     transfers=$TRANSFER_COUNT retried=$retriedCount failed_over=$failedOverCount hand_retries=$handRetryTotal seed=$SEED"

    # the statements show every transfer once
    $exitCode = run_client $secondEndpoint @('statement', 'alice')
    $transferLines = ([regex]::Matches($out, '(?m)^line: [0-9]+ transfer -1\.00 EUR ')).Count
    $allLines = ([regex]::Matches($out, '(?m)^line: ')).Count
    report "statement of alice shows every transfer once ($transferLines transfers in $allLines lines)" `
        ($exitCode -eq 0 -and $transferLines -eq $TRANSFER_COUNT -and $allLines -eq $TRANSFER_COUNT + 1)
    $exitCode = run_client $secondEndpoint @('balance', 'alice')
    report 'balance of alice' ($exitCode -eq 0 -and (get_field $out 'balance') -eq ('{0}.00 EUR' -f (($OPENING_AMOUNT - $TRANSFER_COUNT * $TRANSFER_AMOUNT) / 100)))
    $exitCode = run_client $secondEndpoint @('balance', 'bob')
    report 'balance of bob' ($exitCode -eq 0 -and (get_field $out 'balance') -eq ('{0}.00 EUR' -f ($TRANSFER_COUNT * $TRANSFER_AMOUNT / 100)))

    # a transfer sent again by hand with its request key is answered from its stored response
    $originalEntry = get_field $transferOutputs[3] 'entry id'
    $exitCode = run_client $secondEndpoint @('transfer', 'alice', 'bob', "$TRANSFER_AMOUNT", '--request-key', (get_request_key 3))
    report 'a repeated request key gets the stored response' ($exitCode -eq 0 -and $originalEntry -ne '' -and (get_field $out 'entry id') -eq $originalEntry -and $out -match '(?m)^status: ACCEPTED')

    # the same request key with another amount is refused
    $exitCode = run_client $secondEndpoint @('transfer', 'alice', 'bob', '200', '--request-key', (get_request_key 3))
    report 'a repeated request key with other content is refused' ($exitCode -ne 0 -and $out -match '(?m)^status: DUPLICATE_REQUEST')

    # the statement is the same after the repeated requests
    $exitCode = run_client $secondEndpoint @('statement', 'alice')
    report 'the repeated requests posted nothing' (([regex]::Matches($out, '(?m)^line: ')).Count -eq $TRANSFER_COUNT + 1)

    # stop the second server and check the database, the invariant lines are the ones of the other scripts
    Stop-Process -Id $second.Process.Id -Force -ErrorAction SilentlyContinue
    $second.Process.WaitForExit()
    $admin = start_program $ADMIN @('check', '--database', $DATABASE) 'admin'
    $checkExitCode = wait_for_program $admin
    $checkText = Get-Content (Join-Path $WORK_DIRECTORY 'admin.out') -Raw -ErrorAction SilentlyContinue
    if ($null -eq $checkText) { $checkText = '' }
    ([regex]::Matches($checkText, '(?m)^invariant,ledger,.*$')) | ForEach-Object { Write-Output $_.Value.TrimEnd() }
    report 'invariants of the database' ($checkExitCode -eq 0 `
        -and $checkText -match '(?m)^invariant,ledger,no transfer applied twice,ok,' `
        -and $checkText -match '(?m)^invariant,ledger,money conserved,ok,' `
        -and $checkText -match '(?m)^invariant,ledger,audit chain valid,ok,')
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
