#
# ledger_curve_test.ps1
#
# End-to-end test of CURVE, ZAP, the allow-list and the key rotation of the ledger (L064).
#
# The PowerShell twin of tests/e2e/ledger_curve_test.sh for Windows, it prints the same invariant lines.
# netcom_ledger_admin keygen writes the server keys and the session key, add-client-key allows alice.
# The script checks that alice is accepted and that a wrong key and no key are refused, each refusal counted by
# the ZapHandler in the STATISTICS answer of the control endpoint; a revoked key is refused after the restart.
# A rotation runs a second server with --key-name server-next while the clients move with --server-key.
# add-user stores a password hash, login prints the session and its expiry, a request without it is refused.
# It needs PowerShell 7 (pwsh), the Windows PowerShell 5.1 of the system is too old.
#
# usage: tests/e2e/ledger_curve_test.ps1 [build directory]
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
    Write-Output 'usage: tests/e2e/ledger_curve_test.ps1 [build directory]'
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
$OPENING_AMOUNT = 100000
$STOP_WAIT_SECONDS = 10
$PASSWORD = 'a long password of the test'
foreach ($program in @($SERVER, $CLIENT, $ADMIN, $CLI)) {
    if (-not (Test-Path $program)) {
        [Console]::Error.WriteLine("$program is not built")
        exit 1
    }
}
$WORK_DIRECTORY = Join-Path ([System.IO.Path]::GetTempPath()) "ledger-curve-test-$PID"
New-Item -ItemType Directory -Path $WORK_DIRECTORY | Out-Null
$KEYS = Join-Path $WORK_DIRECTORY 'keys'
New-Item -ItemType Directory -Path $KEYS | Out-Null
$DATABASE = Join-Path $WORK_DIRECTORY 'ledger.db'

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
    $script:err = (Get-Content (Join-Path $WORK_DIRECTORY "run-$($script:programNumber).err") -Raw -ErrorAction SilentlyContinue)
    if ($null -eq $script:err) { $script:err = '' }
    return $exitCode
}

# run the admin to its end
function run_admin([string[]] $arguments) {
    return run_program $ADMIN $arguments
}

# run the client as a key name against a server
function run_client([string] $keyName, [string] $serverKey, [string] $endpoint, [string[]] $arguments) {
    $clientArguments = @('--keys', $KEYS, '--name', $keyName, '--server-key', $serverKey, '--server', $endpoint,
                         '--password-file', (Join-Path $WORK_DIRECTORY 'password.txt')) + $arguments
    return run_program $CLIENT $clientArguments
}

# get the value of a counter of the STATISTICS answer of a control endpoint
function get_statistic([string] $control, [string] $name) {
    $null = run_program $CLI @('control', $control, 'statistics')
    $matched = [regex]::Match($script:out, "(?m)^$([regex]::Escape($name))\s+([0-9]+)")
    if ($matched.Success) { return [int]$matched.Groups[1].Value }
    return 0
}

# start a secured server on the shared database and expose its process and its endpoints
function start_server([string] $name, [string] $keyName) {
    $arguments = @('--keys', $KEYS, '--key-name', $keyName, '--database', $DATABASE, '--endpoint', 'tcp://127.0.0.1:*',
                   '--audit-endpoint', 'none', '--control', 'tcp://127.0.0.1:*', '--workers', '1')
    $process = start_program $SERVER $arguments $name
    $endpoint = wait_for_endpoint $name '^Started LedgerServer on tcp://127\.0\.0\.1:[0-9]+$'
    $control = wait_for_endpoint $name '^Started ControlServer on tcp://127\.0\.0\.1:[0-9]+$'
    if (-not $endpoint) {
        [Console]::Error.WriteLine("the server $name did not start")
        exit 1
    }
    return @{ Process = $process; Endpoint = $endpoint; Control = $control }
}

# stop a server through its control endpoint, then by force after a bounded wait
function stop_server($server) {
    if ($server.Control) {
        $null = run_program $CLI @('control', $server.Control, 'stop')
    }
    if (-not $server.Process.WaitForExit($STOP_WAIT_SECONDS * 1000)) {
        Stop-Process -Id $server.Process.Id -Force -ErrorAction SilentlyContinue
        $null = $server.Process.WaitForExit($STOP_WAIT_SECONDS * 1000)
    }
}

try {
    # keys: the server and its successor, the allowed client alice and the stranger mallory
    $keysOk = $true
    foreach ($keyName in @('server', 'server-next', 'alice', 'mallory')) {
        if ((run_admin @('keygen', '--directory', $KEYS, '--name', $keyName)) -ne 0) { $keysOk = $false }
    }
    report 'keygen wrote the key pairs and the session key' ($keysOk -and (Test-Path (Join-Path $KEYS 'session.secret')) -and (Test-Path (Join-Path $KEYS 'server.key_secret')))
    $exitCode = run_admin @('keygen', '--directory', $KEYS, '--name', 'alice')
    report 'keygen does not overwrite a key pair' ($exitCode -eq 1)

    # the allow-list holds alice only, a file that is no key is refused
    $exitCode = run_admin @('add-client-key', '--directory', $KEYS, '--role', 'client', 'alice', (Join-Path $KEYS 'alice.key'))
    Set-Content -Path (Join-Path $WORK_DIRECTORY 'garbage.key') -Value 'this is not a key'
    $garbageExitCode = run_admin @('add-client-key', '--directory', $KEYS, '--role', 'client', 'garbage', (Join-Path $WORK_DIRECTORY 'garbage.key'))
    $accessText = Get-Content (Join-Path $KEYS 'ledger.access') -Raw -ErrorAction SilentlyContinue
    report 'add-client-key allows alice and refuses a file without a key' ($exitCode -eq 0 -and $garbageExitCode -eq 1 `
        -and $accessText -match '(?m)^client alice' -and $accessText -notmatch 'garbage')

    # add-user reads the password from a file and never prints it
    Set-Content -Path (Join-Path $WORK_DIRECTORY 'password.txt') -Value $PASSWORD
    $exitCode = run_admin @('add-user', '--database', $DATABASE, '--password-file', (Join-Path $WORK_DIRECTORY 'password.txt'), 'alice')
    report 'add-user stores alice and prints no password' ($exitCode -eq 0 -and $out -match '(?m)^user stored: alice' `
        -and -not $out.Contains($PASSWORD) -and -not $err.Contains($PASSWORD))

    # the secured server of the shard
    $first = start_server 'server-one' 'server'

    # the right key and the session of a login are accepted
    $exitCode = run_client 'alice' 'server' $first.Endpoint @('login', 'alice')
    report 'login with the right key and password prints the session and its expiry' ($exitCode -eq 0 `
        -and $out -match '(?m)^status: ACCEPTED' -and $out -match '(?m)^expires: [0-9]+' -and (Test-Path (Join-Path $KEYS 'alice.session')))
    $exitCode = run_client 'alice' 'server' $first.Endpoint @('open', 'alice', "$OPENING_AMOUNT")
    $openAccepted = $exitCode -eq 0 -and $out -match '(?m)^status: ACCEPTED'
    $allowedCount = get_statistic $first.Control 'zap_allowed'
    report 'the right key is accepted and counted as allowed' ($openAccepted -and $allowedCount -ge 1)

    # a wrong password gets no session
    Set-Content -Path (Join-Path $WORK_DIRECTORY 'wrong-password.txt') -Value 'another password of the test'
    $wrongSession = Join-Path $WORK_DIRECTORY 'wrong.session'
    $exitCode = run_program $CLIENT @('--keys', $KEYS, '--name', 'alice', '--server-key', 'server', '--server', $first.Endpoint,
                                      '--session', $wrongSession, '--password-file', (Join-Path $WORK_DIRECTORY 'wrong-password.txt'), 'login', 'alice')
    report 'login with a wrong password is refused and keeps no session' ($exitCode -ne 0 -and $out -notmatch '(?m)^status: ACCEPTED' -and -not (Test-Path $wrongSession))

    # the right key without a session is refused by the server
    $exitCode = run_program $CLIENT @('--keys', $KEYS, '--name', 'alice', '--server-key', 'server', '--server', $first.Endpoint,
                                      '--session', (Join-Path $WORK_DIRECTORY 'no-such.session'), 'balance', 'alice')
    report 'a request without a session is refused' ($exitCode -ne 0 -and $out -match '(?m)^status: NOT_AUTHENTICATED')

    # a key that is not on the allow-list is refused and counted as denied
    $deniedBefore = get_statistic $first.Control 'zap_denied'
    $exitCode = run_client 'mallory' 'server' $first.Endpoint @('balance', 'alice')
    $malloryAccepted = $out -match '(?m)^status: ACCEPTED'
    $deniedAfter = get_statistic $first.Control 'zap_denied'
    report "a wrong key is refused and counted as denied ($deniedBefore to $deniedAfter)" ($exitCode -ne 0 -and -not $malloryAccepted -and $deniedAfter -gt $deniedBefore)

    # a client without CURVE never passes the handshake, so ZAP is not asked for it and the allowed counter stays
    $allowedBefore = get_statistic $first.Control 'zap_allowed'
    $exitCode = run_program $CLIENT @('--insecure', '--server', $first.Endpoint, 'balance', 'alice')
    $noKeyAccepted = $out -match '(?m)^status: ACCEPTED'
    $allowedAfter = get_statistic $first.Control 'zap_allowed'
    report 'a client without a key is refused and nothing is allowed' ($exitCode -ne 0 -and -not $noKeyAccepted -and $allowedAfter -eq $allowedBefore)

    # the allowed client is not disturbed by the refusals
    $exitCode = run_client 'alice' 'server' $first.Endpoint @('balance', 'alice')
    report 'the allowed key still works after the refusals' ($exitCode -eq 0 -and $out -match '(?m)^balance: 1000\.00 EUR')

    # a revoked key works until the server restarts
    $exitCode = run_admin @('revoke', '--directory', $KEYS, 'alice')
    $accessText = Get-Content (Join-Path $KEYS 'ledger.access') -Raw -ErrorAction SilentlyContinue
    report 'revoke removes alice from the allow-list' ($exitCode -eq 0 -and "$accessText" -notmatch 'alice')
    $exitCode = run_client 'alice' 'server' $first.Endpoint @('balance', 'alice')
    report 'a revoked key is still accepted until the restart' ($exitCode -eq 0 -and $out -match '(?m)^status: ACCEPTED')
    stop_server $first
    $second = start_server 'server-two' 'server'
    $exitCode = run_client 'alice' 'server' $second.Endpoint @('balance', 'alice')
    $revokedAccepted = $out -match '(?m)^status: ACCEPTED'
    $deniedCount = get_statistic $second.Control 'zap_denied'
    report 'a revoked key is refused after the restart' ($exitCode -ne 0 -and -not $revokedAccepted -and $deniedCount -ge 1)
    stop_server $second

    # key rotation: alice is allowed again, the old and the new server run on the same database
    $null = run_admin @('add-client-key', '--directory', $KEYS, '--role', 'client', 'alice', (Join-Path $KEYS 'alice.key'))
    $old = start_server 'server-old' 'server'
    $new = start_server 'server-new' 'server-next'
    $exitCode = run_client 'alice' 'server' $old.Endpoint @('balance', 'alice')
    report 'rotation: the old server answers a client that trusts the old key' ($exitCode -eq 0 -and $out -match '(?m)^status: ACCEPTED')
    $exitCode = run_client 'alice' 'server-next' $new.Endpoint @('balance', 'alice')
    report 'rotation: the new server answers a client with --server-key server-next' ($exitCode -eq 0 -and $out -match '(?m)^status: ACCEPTED' -and $out -match '(?m)^balance: 1000\.00 EUR')
    $exitCode = run_client 'alice' 'server' $new.Endpoint @('balance', 'alice')
    report 'rotation: a client that still trusts the old key does not reach the new server' ($exitCode -ne 0 -and $out -notmatch '(?m)^status: ACCEPTED')
    stop_server $old
    $exitCode = run_client 'alice' 'server-next' $new.Endpoint @('balance', 'alice')
    report 'rotation: the new server alone serves the clients' ($exitCode -eq 0 -and $out -match '(?m)^status: ACCEPTED')
    stop_server $new

    # the database of the whole run holds its invariants
    $checkExitCode = run_admin @('check', '--database', $DATABASE)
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
