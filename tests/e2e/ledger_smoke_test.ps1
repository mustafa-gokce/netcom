#
# ledger_smoke_test.ps1
#
# End-to-end smoke test of the ledger server and client with real processes on 127.0.0.1 (L062).
#
# The PowerShell twin of tests/e2e/ledger_smoke_test.sh for Windows, it prints the same invariant lines.
# It starts netcom_ledger_server --insecure on tcp://127.0.0.1:* with a database in a temporary directory and
# reads the bound endpoint from its "Started LedgerServer on <endpoint>" line.
# The client opens alice with 10000 and bob with 0, transfers 2500 from alice to bob, and the script checks the
# balances 7500 and 2500, the statement lines of both, the refusals INSUFFICIENT_FUNDS, UNKNOWN_ACCOUNT and
# SAME_ACCOUNT, the line mode of the shell command, and STATUS and STOP through the control endpoint.
# netcom_ledger_admin check prints the invariant lines "invariant,ledger,<name>,ok|FAILED,<detail>".
# A misused command line of the server ends with 64, a database or key directory that it can not open with 1.
# It needs PowerShell 7 (pwsh), the Windows PowerShell 5.1 of the system is too old.
#
# usage: tests/e2e/ledger_smoke_test.ps1 [build directory]
#

#Requires -Version 7.0

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# settings with overridable defaults
$SOURCE_DIRECTORY = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$BUILD_DIRECTORY = if ($env:BUILD_DIRECTORY) { $env:BUILD_DIRECTORY } else { Join-Path $SOURCE_DIRECTORY 'build' }
$TIMEOUT_SECONDS = if ($env:TIMEOUT_SECONDS) { [int]$env:TIMEOUT_SECONDS } else { 120 }

# print the usage text
function print_usage {
    Write-Output 'usage: tests/e2e/ledger_smoke_test.ps1 [build directory]'
    Write-Output "  build directory  CMake build directory with the ledger programs (default $BUILD_DIRECTORY)"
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
$CLI = Join-Path $BUILD_DIRECTORY "netcom_cli$EXECUTABLE_SUFFIX"
foreach ($program in @($SERVER, $CLIENT, $ADMIN, $CLI)) {
    if (-not (Test-Path $program)) {
        [Console]::Error.WriteLine("$program is not built")
        exit 1
    }
}
$WORK_DIRECTORY = Join-Path ([System.IO.Path]::GetTempPath()) "ledger-smoke-test-$PID"
New-Item -ItemType Directory -Path $WORK_DIRECTORY | Out-Null
$DATABASE = Join-Path $WORK_DIRECTORY 'ledger.db'

# count the cases
$passedCount = 0
$failedCount = 0
$startedProcesses = @()
$programNumber = 0
$serverEndpoint = ''
$serverControl = ''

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
        PassThru = $true
        NoNewWindow = $true
        RedirectStandardOutput = Join-Path $WORK_DIRECTORY "$name.out"
        RedirectStandardError = Join-Path $WORK_DIRECTORY "$name.err"
    }
    if ($arguments.Count -gt 0) {
        $startArguments.ArgumentList = $arguments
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
            return ($matchedLine -replace '^Started [A-Za-z]+ on ', '')
        }
        Start-Sleep -Milliseconds 100
    }
    return $null
}

# run a program to its end, keep its output in the variables out and err and expose its exit code
function run_program([string] $program, [string[]] $arguments, [string] $inputFile = '') {
    $script:programNumber += 1
    $process = start_program $program $arguments "run-$($script:programNumber)" $inputFile
    $exitCode = wait_for_program $process
    $script:out = (Get-Content (Join-Path $WORK_DIRECTORY "run-$($script:programNumber).out") -Raw -ErrorAction SilentlyContinue)
    if ($null -eq $script:out) { $script:out = '' }
    $script:err = (Get-Content (Join-Path $WORK_DIRECTORY "run-$($script:programNumber).err") -Raw -ErrorAction SilentlyContinue)
    if ($null -eq $script:err) { $script:err = '' }
    return $exitCode
}

# run the client in the lab mode against the server
function run_client([string[]] $arguments) {
    return run_program $CLIENT (@('--insecure', '--server', $script:serverEndpoint) + $arguments)
}

# count the lines of a text that match the pattern
function count_lines([string] $text, [string] $pattern) {
    return ([regex]::Matches($text, "(?m)$pattern")).Count
}

# get the value of a counter of the STATISTICS answer of the control endpoint
function get_statistic([string] $name) {
    $null = run_program $CLI @('control', $script:serverControl, 'statistics')
    $matched = [regex]::Match($script:out, "(?m)^$([regex]::Escape($name))\s+([0-9]+)")
    if ($matched.Success) { return [int]$matched.Groups[1].Value }
    return -1
}

try {
    # a server refuses a misused command line with 64 and a database it can not open with 1, before it binds anything
    $exitCode = run_program $SERVER @('--insecure', '--bogus')
    $shardExitCode = run_program $SERVER @('--insecure', '--shard', '1', '--shards', '1', '--database', (Join-Path $WORK_DIRECTORY 'shard.db'),
                                           '--endpoint', 'tcp://127.0.0.1:*', '--control', 'tcp://127.0.0.1:*')
    report "server refuses an unknown option and a shard outside --shards with 64 ($exitCode, $shardExitCode)" ($exitCode -eq 64 -and $shardExitCode -eq 64)
    $exitCode = run_program $SERVER @('--insecure', '--audit-endpoint', 'none', '--database', (Join-Path $WORK_DIRECTORY 'no/such/directory/ledger.db'),
                                      '--endpoint', 'tcp://127.0.0.1:*', '--control', 'tcp://127.0.0.1:*')
    $noDirectoryStarted = $out -match '(?m)^Started LedgerServer'
    $keysExitCode = run_program $SERVER @('--keys', (Join-Path $WORK_DIRECTORY 'no-keys'), '--audit-endpoint', 'none',
                                          '--database', (Join-Path $WORK_DIRECTORY 'keys.db'), '--endpoint', 'tcp://127.0.0.1:*',
                                          '--control', 'tcp://127.0.0.1:*')
    $noKeysStarted = $out -match '(?m)^Started LedgerServer'
    report "server without its database or without its keys ends with 1 and never starts ($exitCode, $keysExitCode)" `
        ($exitCode -eq 1 -and $keysExitCode -eq 1 -and -not $noDirectoryStarted -and -not $noKeysStarted)

    # the lab server of the smoke test, with one worker and no audit feed
    $server = start_program $SERVER @('--insecure', '--database', $DATABASE, '--endpoint', 'tcp://127.0.0.1:*', '--audit-endpoint', 'none',
                                      '--control', 'tcp://127.0.0.1:*', '--workers', '1') 'server'
    $script:serverEndpoint = wait_for_endpoint 'server' '^Started LedgerServer on tcp://127\.0\.0\.1:[0-9]+$'
    $script:serverControl = wait_for_endpoint 'server' '^Started ControlServer on tcp://127\.0\.0\.1:[0-9]+$'
    if (-not $script:serverEndpoint -or -not $script:serverControl) {
        [Console]::Error.WriteLine('the server did not start')
        exit 1
    }
    $serverErr = Get-Content (Join-Path $WORK_DIRECTORY 'server.err') -Raw -ErrorAction SilentlyContinue
    report 'server names the lab mode when it starts' ("$serverErr".Contains('(--insecure: no CURVE, no ZAP, no sessions, never for real money)'))

    # alice opens with 10000 cents and bob with nothing
    $exitCode = run_client @('open', 'alice', '10000')
    $aliceOut = $out
    $bobExitCode = run_client @('open', 'bob', '0')
    report 'open alice 10000 and bob 0' ($exitCode -eq 0 -and $bobExitCode -eq 0 -and $aliceOut -match '(?m)^status: ACCEPTED\r?$' `
        -and $aliceOut -match '(?m)^shard: shard-0\r?$' -and $aliceOut -match '(?m)^entry id: [0-9]+\r?$' `
        -and $aliceOut -match '(?m)^balance: 100\.00 EUR\r?$' -and $out -match '(?m)^balance: 0\.00 EUR\r?$')

    # a transfer of 2500 leaves 7500 and 2500
    $exitCode = run_client @('transfer', 'alice', 'bob', '2500')
    $transferOut = $out
    $null = run_client @('balance', 'alice')
    $aliceOut = $out
    $null = run_client @('balance', 'bob')
    report 'transfer 2500 from alice to bob gives the balances 7500 and 2500' ($exitCode -eq 0 -and $transferOut -match '(?m)^status: ACCEPTED\r?$' `
        -and $aliceOut -match '(?m)^balance: 75\.00 EUR\r?$' -and $out -match '(?m)^balance: 25\.00 EUR\r?$')

    # each statement holds the opening and the transfer, newest balance last
    $aliceExitCode = run_client @('statement', 'alice')
    $aliceLines = @([regex]::Matches($out, '(?m)^line: .*$') | ForEach-Object { $_.Value.TrimEnd() })
    $aliceMore = $out -match '(?m)^more: no\r?$'
    $bobExitCode = run_client @('statement', 'bob')
    $bobLines = @([regex]::Matches($out, '(?m)^line: .*$') | ForEach-Object { $_.Value.TrimEnd() })
    report 'statements of alice and bob' ($aliceExitCode -eq 0 -and $bobExitCode -eq 0 -and $aliceLines.Count -eq 2 -and $bobLines.Count -eq 2 `
        -and $aliceLines[0] -match '^line: [0-9]+ open 100\.00 EUR balance 100\.00 EUR time [0-9]+$' `
        -and $aliceLines[1] -match '^line: [0-9]+ transfer .* balance 75\.00 EUR time [0-9]+$' `
        -and $bobLines[1] -match '^line: [0-9]+ transfer .* balance 25\.00 EUR time [0-9]+$' -and $aliceMore)

    # the refusals of the book end the client with 1 and change nothing
    $exitCode = run_client @('transfer', 'bob', 'alice', '999999')
    report 'transfer above the balance is INSUFFICIENT_FUNDS' ($exitCode -eq 1 -and $out -match '(?m)^status: INSUFFICIENT_FUNDS\r?$')
    $exitCode = run_client @('balance', 'nobody')
    report 'balance of an account that does not exist is UNKNOWN_ACCOUNT' ($exitCode -eq 1 -and $out -match '(?m)^status: UNKNOWN_ACCOUNT\r?$')
    $exitCode = run_client @('transfer', 'alice', 'alice', '100')
    $sameOut = $out
    $null = run_client @('balance', 'bob')
    report 'transfer to the same account is SAME_ACCOUNT and the balances stay' ($exitCode -eq 1 -and $sameOut -match '(?m)^status: SAME_ACCOUNT\r?$' `
        -and $out -match '(?m)^balance: 25\.00 EUR\r?$')

    # the shell runs one command per line, skips comments and stops at exit
    $shellInput = Join-Path $WORK_DIRECTORY 'shell-input.txt'
    [System.IO.File]::WriteAllText($shellInput, "deposit bob 500`n# a comment`n`nbalance bob`nexit`nwithdraw bob 500`n")
    $exitCode = run_program $CLIENT @('--insecure', '--server', $script:serverEndpoint, 'shell') $shellInput
    report 'shell runs the lines up to exit' ($exitCode -eq 0 -and (count_lines $out '^status: ACCEPTED\r?$') -eq 2 `
        -and (count_lines $out '^balance: 30\.00 EUR\r?$') -eq 2)
    $misuseInput = Join-Path $WORK_DIRECTORY 'shell-misuse.txt'
    [System.IO.File]::WriteAllText($misuseInput, "balance bob`nbogus words`nbalance alice`n")
    $exitCode = run_program $CLIENT @('--insecure', '--server', $script:serverEndpoint, 'shell') $misuseInput
    report 'shell goes on after a misused line and ends with 64' ($exitCode -eq 64 -and (count_lines $out '^status: ACCEPTED\r?$') -eq 2)

    # the control endpoint answers STATUS and the counters of the server
    $exitCode = run_program $CLI @('control', $script:serverControl, 'status')
    $statusOut = $out
    $postedCount = get_statistic 'posted'
    $staleCount = get_statistic 'stale'
    $requestsCount = get_statistic 'requests'
    report "control STATUS and STATISTICS (posted $postedCount, requests $requestsCount)" ($exitCode -eq 0 `
        -and $statusOut -match '(?m)^STATUS: running\r?$' -and $postedCount -eq 4 -and $staleCount -eq 0 -and $requestsCount -ge 14)

    # STOP closes the server cleanly with 0
    $exitCode = run_program $CLI @('control', $script:serverControl, 'stop')
    $stopOut = $out
    $serverExitCode = wait_for_program $server
    $serverOut = Get-Content (Join-Path $WORK_DIRECTORY 'server.out') -Raw -ErrorAction SilentlyContinue
    report "control STOP closes the server with 0 ($serverExitCode)" ($exitCode -eq 0 -and $serverExitCode -eq 0 `
        -and $stopOut -match '(?m)^STOP: stopping\r?$' -and "$serverOut" -match '(?m)^Closed LedgerServer\r?$')

    # the database of the whole run holds its invariants
    $checkExitCode = run_program $ADMIN @('check', '--database', $DATABASE)
    $invariantLines = @([regex]::Matches($out, '(?m)^invariant,ledger,.*$') | ForEach-Object { $_.Value.TrimEnd() })
    $invariantLines | ForEach-Object { Write-Output $_ }
    $failedLines = @($invariantLines | Where-Object { $_ -match '^invariant,ledger,[^,]*,FAILED,' })
    report 'invariants of the database' ($checkExitCode -eq 0 -and $invariantLines.Count -gt 0 -and $failedLines.Count -eq 0)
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
