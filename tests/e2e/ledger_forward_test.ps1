#
# ledger_forward_test.ps1
#
# End-to-end test of the audit shipping to Fluentd with dropped acks and restarts on 127.0.0.1 (L138).
#
# The PowerShell twin of tests/e2e/ledger_forward_test.sh for Windows, it runs the same cases.
# It starts tools/fluent_forward_server.py in the role of Fluentd, one netcom_ledger_server --insecure with its audit
# feed and netcom_ledger_forwarder, which follows the feed, keeps the verified records in its store and ships them.
# A client shell posts --records entries, one audit record each, while the script restarts the receiver and then
# the forwarder --restarts times; every receiver run leaves its first --drop-acks acks unanswered.
# The forwarder runs one form after the other: packed, compressed, forward and message.
# The script checks that the receiver holds the sequences 1..n once with an intact chain, that every dropped ack
# brought its records twice, and that a restarted forwarder resumed after its acknowledged sequence.
# With fluent-bit on the PATH a forwarder ships a few records to its stdout output, else the case is skipped.
# A misused command line of the forwarder ends with 64.
# It needs PowerShell 7 (pwsh) and Python 3.
#
# usage: tests/e2e/ledger_forward_test.ps1 [build directory] [--records N] [--drop-acks N] [--restarts N] [--seed N]
#

#Requires -Version 7.0

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# settings with overridable defaults
$SOURCE_DIRECTORY = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$BUILD_DIRECTORY = if ($env:BUILD_DIRECTORY) { $env:BUILD_DIRECTORY } else { Join-Path $SOURCE_DIRECTORY 'build' }
$TIMEOUT_SECONDS = if ($env:TIMEOUT_SECONDS) { [int]$env:TIMEOUT_SECONDS } else { 120 }
$RECORDS = 1000
$DROP_ACKS = 5
$RESTARTS = 2
$SEED = 1

# print the usage text
function print_usage {
    Write-Output 'usage: tests/e2e/ledger_forward_test.ps1 [build directory] [--records N] [--drop-acks N] [--restarts N] [--seed N]'
    Write-Output "  build directory  CMake build directory with the ledger programs (default $BUILD_DIRECTORY)"
    Write-Output "  --records N      audit records that the client posts (default $RECORDS)"
    Write-Output "  --drop-acks N    acks that every run of the receiver leaves unanswered (default $DROP_ACKS)"
    Write-Output "  --restarts N     restarts of the receiver and of the forwarder (default $RESTARTS)"
    Write-Output "  --seed N         seed of the retry jitter of the forwarder (default $SEED)"
    Write-Output "  TIMEOUT_SECONDS stops a program after that time (default $TIMEOUT_SECONDS)"
}

# check the arguments
function get_number([string] $name, $value) {
    if ($null -eq $value -or "$value" -notmatch '^[0-9]+$') {
        [Console]::Error.WriteLine("$name needs a number")
        print_usage
        exit 64
    }
    return [int]$value
}
$index = 0
while ($index -lt $args.Count) {
    $argument = $args[$index]
    $value = if ($index + 1 -lt $args.Count) { $args[$index + 1] } else { $null }
    switch ($argument) {
        '--help' { print_usage; exit 0 }
        '--records' { $RECORDS = get_number $argument $value; $index += 2; continue }
        '--drop-acks' { $DROP_ACKS = get_number $argument $value; $index += 2; continue }
        '--restarts' { $RESTARTS = get_number $argument $value; $index += 2; continue }
        '--seed' { $SEED = get_number $argument $value; $index += 2; continue }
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
if ($RECORDS -lt 2) {
    [Console]::Error.WriteLine('--records needs at least 2')
    exit 64
}
$BUILD_DIRECTORY = (Resolve-Path $BUILD_DIRECTORY).Path

$EXECUTABLE_SUFFIX = if ($IsWindows) { '.exe' } else { '' }
$SERVER = Join-Path $BUILD_DIRECTORY "netcom_ledger_server$EXECUTABLE_SUFFIX"
$CLIENT = Join-Path $BUILD_DIRECTORY "netcom_ledger_client$EXECUTABLE_SUFFIX"
$FORWARDER = Join-Path $BUILD_DIRECTORY "netcom_ledger_forwarder$EXECUTABLE_SUFFIX"
$CLI = Join-Path $BUILD_DIRECTORY "netcom_cli$EXECUTABLE_SUFFIX"
$RECEIVER = Join-Path $SOURCE_DIRECTORY 'tools/fluent_forward_server.py'
foreach ($program in @($SERVER, $CLIENT, $FORWARDER, $CLI)) {
    if (-not (Test-Path $program)) {
        [Console]::Error.WriteLine("$program is not built")
        exit 1
    }
}
$PYTHON = if (Get-Command python3 -ErrorAction SilentlyContinue) { 'python3' } elseif (Get-Command python -ErrorAction SilentlyContinue) { 'python' } else { $null }
if (-not $PYTHON) {
    [Console]::Error.WriteLine('python3 is needed for tools/fluent_forward_server.py')
    exit 1
}
$WORK_DIRECTORY = Join-Path ([System.IO.Path]::GetTempPath()) "ledger-forward-test-$PID"
New-Item -ItemType Directory -Path $WORK_DIRECTORY | Out-Null
$OUTPUT = Join-Path $WORK_DIRECTORY 'received.jsonl'
$MODES = @('packed', 'compressed', 'forward', 'message')

# count the cases
$passedCount = 0
$failedCount = 0
$startedProcesses = @()
$receiverNumber = 0
$receiverProcess = $null
$receiverPort = 0
$forwarderNumber = 0
$forwarderProcess = $null
$forwarderControl = ''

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

# start a program in the background with its output in files of the work directory, the input from a file when given
function start_program([string] $program, [string[]] $arguments, [string] $name, [string] $inputFile = '') {
    $startArguments = @{
        FilePath = $program
        ArgumentList = $arguments
        PassThru = $true
        NoNewWindow = $true
        RedirectStandardOutput = Join-Path $WORK_DIRECTORY "$name.out"
        RedirectStandardError = Join-Path $WORK_DIRECTORY "$name.err"
    }
    if ($inputFile) {
        $startArguments.RedirectStandardInput = $inputFile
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
            return ($matchedLine.TrimEnd() -replace '^Started [A-Za-z]+ on ', '')
        }
        Start-Sleep -Milliseconds 100
    }
    return $null
}

# get the number of records that the receiver kept
function get_received_count {
    if (-not (Test-Path $OUTPUT)) { return 0 }
    return @(Get-Content $OUTPUT | Where-Object { $_ }).Count
}

# wait until the receiver kept at least that many records, up to the timeout
function wait_for_received([int] $count) {
    for ($attempt = 0; $attempt -lt $TIMEOUT_SECONDS * 10; $attempt += 1) {
        if ((get_received_count) -ge $count) { return $true }
        Start-Sleep -Milliseconds 100
    }
    return $false
}

# sum a counter over the summary lines of a set of files
function sum_counter([string] $name, [string[]] $files) {
    $sum = 0
    foreach ($file in $files) {
        $text = Get-Content $file -Raw -ErrorAction SilentlyContinue
        $matched = [regex]::Match("$text", "(?m)^summary .*\b$([regex]::Escape($name))=([0-9]+)")
        if ($matched.Success) { $sum += [int]$matched.Groups[1].Value }
    }
    return $sum
}

# the receiver keeps its port over its restarts, a forced stop keeps its summary file
function start_receiver {
    $script:receiverNumber += 1
    $name = "receiver-$($script:receiverNumber)"
    $script:receiverProcess = start_program $PYTHON @('-u', $RECEIVER, '--listen', "127.0.0.1:$($script:receiverPort)", '--output', $OUTPUT,
                                                      '--drop-acks', "$DROP_ACKS", '--summary', (Join-Path $WORK_DIRECTORY "$name.summary")) $name
    $endpoint = wait_for_endpoint $name '^Started FluentForward on tcp://127\.0\.0\.1:[0-9]+'
    if (-not $endpoint) { return $false }
    $script:receiverPort = [int]($endpoint -replace '^.*:', '')
    return $true
}
function stop_receiver {
    Stop-Process -Id $script:receiverProcess.Id -Force -ErrorAction SilentlyContinue
    $null = $script:receiverProcess.WaitForExit($TIMEOUT_SECONDS * 1000)
}

# the forwarder resumes from its checkpoint and its store over its restarts, each run takes the next form
function start_forwarder {
    $mode = $MODES[$script:forwarderNumber % $MODES.Count]
    $script:forwarderNumber += 1
    $name = "forwarder-$($script:forwarderNumber)"
    $script:forwarderProcess = start_program $FORWARDER @('--insecure', '--follow', $script:auditEndpoint, '--server', $script:serverEndpoint,
                                                          '--seed', "$SEED", '--store', (Join-Path $WORK_DIRECTORY 'store.journal'),
                                                          '--checkpoint', (Join-Path $WORK_DIRECTORY 'checkpoint.journal'),
                                                          '--fluentd', "tcp://127.0.0.1:$($script:receiverPort)", '--mode', $mode,
                                                          '--batch', '50', '--ack-timeout', '300', '--control', 'tcp://127.0.0.1:*') $name
    if (-not (wait_for_endpoint $name '^Started AuditForwarder on ')) { return $false }
    $script:forwarderControl = wait_for_endpoint $name '^Started ControlServer on '
    [Console]::Out.WriteLine("info     forwarder run $($script:forwarderNumber) ships the form $mode")
    return $true
}

# wait until the forwarder runs together got the ack of every record, up to the timeout: the receiver holds the records
# of a chunk before a dropped ack is sent again, and only an acknowledged record is skipped by the next run
function wait_for_acknowledged([int] $count) {
    $earlier = sum_counter 'acknowledged' @(1..$script:forwarderNumber | ForEach-Object { Join-Path $WORK_DIRECTORY "forwarder-$_.out" })
    $deadline = (Get-Date).AddSeconds($TIMEOUT_SECONDS)
    while ((Get-Date) -lt $deadline) {
        $text = (& $CLI control $script:forwarderControl statistics 2>$null | Out-String)
        $current = [regex]::Match($text, '(?m)^acknowledged\s+(\d+)').Groups[1].Value
        if ($current -ne '' -and $earlier + [int]$current -ge $count) { return $true }
        Start-Sleep -Milliseconds 100
    }
    return $false
}

# stop the forwarder through its control endpoint and wait for its end
function stop_forwarder {
    $stopper = start_program $CLI @('control', $script:forwarderControl, 'stop') "stop-$($script:forwarderNumber)"
    $null = wait_for_program $stopper
    $null = wait_for_program $script:forwarderProcess
}

try {
    # a misused command line of the forwarder ends with 64 before it connects anything
    $exitCode = wait_for_program (start_program $FORWARDER @('--bogus') 'bogus')
    $modeExitCode = wait_for_program (start_program $FORWARDER @('--insecure', '--mode', 'gzip') 'mode')
    report "forwarder refuses an unknown option and an unknown form with 64 ($exitCode, $modeExitCode)" ($exitCode -eq 64 -and $modeExitCode -eq 64)

    # the receiver, the lab server with its audit feed and the forwarder
    if (-not (start_receiver)) { throw 'the receiver did not start' }
    $server = start_program $SERVER @('--insecure', '--database', (Join-Path $WORK_DIRECTORY 'ledger.db'), '--endpoint', 'tcp://127.0.0.1:*',
                                      '--audit-endpoint', 'tcp://127.0.0.1:*', '--control', 'tcp://127.0.0.1:*', '--workers', '2') 'server'
    $serverEndpoint = wait_for_endpoint 'server' '^Started LedgerServer on tcp://127\.0\.0\.1:[0-9]+'
    $auditEndpoint = wait_for_endpoint 'server' '^Started AuditPublisher on tcp://127\.0\.0\.1:[0-9]+'
    $serverControl = wait_for_endpoint 'server' '^Started ControlServer on '
    if (-not $serverEndpoint -or -not $auditEndpoint) { throw 'the server did not start' }
    if (-not (start_forwarder)) { throw 'the forwarder did not start' }

    # the client posts the records in the background: two openings, then deposits
    $shellInput = Join-Path $WORK_DIRECTORY 'shell-input.txt'
    $lines = @('open alice 100000', 'open bob 0') + @(1..($RECORDS - 2) | ForEach-Object { 'deposit bob 1' })
    Set-Content -Path $shellInput -Value $lines
    $client = start_program $CLIENT @('--insecure', '--server', $serverEndpoint, 'shell') 'shell' $shellInput

    # restart the receiver, then the forwarder, at even steps of the received records
    $restartFailed = $false
    for ($restart = 1; $restart -le $RESTARTS; $restart += 1) {
        if (-not (wait_for_received ([math]::Floor($RECORDS * $restart / ($RESTARTS + 1))))) { $restartFailed = $true }
        stop_receiver
        if (-not (start_receiver)) { $restartFailed = $true }
        stop_forwarder
        if (-not (start_forwarder)) { $restartFailed = $true }
    }
    $clientExitCode = wait_for_program $client
    $shellOut = Get-Content (Join-Path $WORK_DIRECTORY 'shell.out') -Raw -ErrorAction SilentlyContinue
    $acceptedCount = ([regex]::Matches("$shellOut", '(?m)^status: ACCEPTED\r?$')).Count
    report "client posts $RECORDS records over $RESTARTS restarts ($clientExitCode, $acceptedCount accepted)" `
        (-not $restartFailed -and $clientExitCode -eq 0 -and $acceptedCount -eq $RECORDS)

    # every record arrives and is acknowledged, then the forwarder and the receiver stop
    $null = wait_for_received $RECORDS
    $null = wait_for_acknowledged $RECORDS
    stop_forwarder
    stop_receiver
    $null = wait_for_program (start_program $CLI @('control', $serverControl, 'stop') 'stop-server')
    $null = wait_for_program $server
    $receivedCount = get_received_count
    $checkExitCode = wait_for_program (start_program $PYTHON @($RECEIVER, '--check', $OUTPUT, '--records', "$RECORDS") 'check')
    Get-Content (Join-Path $WORK_DIRECTORY 'check.out') | ForEach-Object { Write-Output $_ }
    report "receiver holds $receivedCount of $RECORDS records once by sequence with an intact chain" ($checkExitCode -eq 0 -and $receivedCount -eq $RECORDS)

    # every dropped ack brought its chunk again, so its records came twice, and the chain never broke
    $receiverFiles = @(Get-ChildItem $WORK_DIRECTORY -Filter 'receiver-*.summary' | ForEach-Object { $_.FullName })
    $forwarderFiles = @(1..$forwarderNumber | ForEach-Object { Join-Path $WORK_DIRECTORY "forwarder-$_.out" })
    $droppedCount = sum_counter 'dropped' $receiverFiles
    $duplicateCount = sum_counter 'duplicates' $receiverFiles
    $brokenCount = sum_counter 'broken' $receiverFiles
    $gapCount = sum_counter 'gaps' $receiverFiles
    $sentCount = sum_counter 'sent' $forwarderFiles
    $resentCount = sum_counter 'resent' $forwarderFiles
    $acknowledgedCount = sum_counter 'acknowledged' $forwarderFiles
    $exhaustedCount = sum_counter 'exhausted' $forwarderFiles
    Write-Output "info     sent $sentCount chunks, resent $resentCount, acknowledged $acknowledgedCount records, exhausted $exhaustedCount"
    Write-Output "info     receiver dropped $droppedCount acks, dropped $duplicateCount duplicates"
    report "dropped acks are resent and received once (dropped $droppedCount, resent $resentCount, gaps $gapCount, broken $brokenCount)" `
        ($droppedCount -ge $DROP_ACKS -and $droppedCount -le $DROP_ACKS * ($RESTARTS + 1) -and $duplicateCount -ge $droppedCount `
         -and $brokenCount -eq 0 -and $gapCount -eq 0 -and $acknowledgedCount -ge $RECORDS -and ($DROP_ACKS -eq 0 -or $resentCount -ge 1))
    $firstErr = Get-Content (Join-Path $WORK_DIRECTORY 'forwarder-1.err') -Raw -ErrorAction SilentlyContinue
    report 'an exhausted retry policy is reported and the chunk is kept' ($DROP_ACKS -lt 5 -or "$firstErr".Contains('stays unacknowledged, it is kept'))

    # a restarted forwarder resumes after its acknowledged sequence
    $lastRead = sum_counter 'read' @((Join-Path $WORK_DIRECTORY "forwarder-$forwarderNumber.out"))
    report "restarted forwarder resumes after its acknowledged sequence (read $lastRead of $RECORDS)" ($RESTARTS -eq 0 -or $lastRead -lt $RECORDS)

    # Fluent Bit takes the same forms when it is installed
    $fluentBit = Get-Command fluent-bit -ErrorAction SilentlyContinue
    if ($fluentBit) {
        Remove-Item -Force (Join-Path $WORK_DIRECTORY 'checkpoint.journal') -ErrorAction SilentlyContinue
        $listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
        $listener.Start()
        $script:receiverPort = $listener.LocalEndpoint.Port
        $listener.Stop()
        $fluent = start_program $fluentBit.Source @('-i', 'forward', '-p', 'listen=127.0.0.1', '-p', "port=$($script:receiverPort)",
                                                    '-o', 'stdout', '-m', '*') 'fluent-bit'
        Start-Sleep -Seconds 1
        $null = start_forwarder
        Start-Sleep -Seconds 3
        stop_forwarder
        Stop-Process -Id $fluent.Id -Force -ErrorAction SilentlyContinue
        $fluentOut = Get-Content (Join-Path $WORK_DIRECTORY 'fluent-bit.out') -Raw -ErrorAction SilentlyContinue
        report 'Fluent Bit prints the shipped records' ("$fluentOut".Contains('ledger.audit'))
    } else {
        Write-Output 'skipped: fluent-bit not found'
    }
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
