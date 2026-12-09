#
# netcom_cli_test.ps1
#
# End-to-end test of netcom_cli with real processes on 127.0.0.1.
#
# The PowerShell twin of tests/e2e/netcom_cli_test.sh for Windows, it builds nothing either.
# The build directory must hold netcom_cli and the example 33 program, every program binds tcp://127.0.0.1:* and the
# script reads the bound endpoint from its "Started <Class> on <endpoint>" line, so no port is fixed.
# Every case runs before the exit code is set, 0 means that every case passed.
# It needs PowerShell 7 (pwsh), the Windows PowerShell 5.1 of the system is too old.
#
# usage: tests/e2e/netcom_cli_test.ps1 [build directory]
#

#Requires -Version 7.0

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# settings with overridable defaults
$SOURCE_DIRECTORY = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$BUILD_DIRECTORY = if ($env:BUILD_DIRECTORY) { $env:BUILD_DIRECTORY } else { Join-Path $SOURCE_DIRECTORY 'build' }
$TIMEOUT_SECONDS = if ($env:TIMEOUT_SECONDS) { [int]$env:TIMEOUT_SECONDS } else { 60 }
$EXECUTABLE_SUFFIX = if ($IsWindows) { '.exe' } else { '' }

# print the usage text
function print_usage {
    Write-Output 'usage: tests/e2e/netcom_cli_test.ps1 [build directory]'
    Write-Output "  build directory  CMake build directory with netcom_cli (default $BUILD_DIRECTORY)"
    Write-Output "  TIMEOUT_SECONDS stops a program after that time (default $TIMEOUT_SECONDS)"
}

# check the arguments
if ($args.Count -ge 1 -and $args[0] -eq '--help') {
    print_usage
    exit 0
}
if ($args.Count -gt 1 -or ($args.Count -eq 1 -and $args[0].StartsWith('-'))) {
    [Console]::Error.WriteLine("unexpected argument: $($args[0])")
    print_usage
    exit 64
}
if ($args.Count -eq 1) {
    $BUILD_DIRECTORY = $args[0]
}
$BUILD_DIRECTORY = (Resolve-Path $BUILD_DIRECTORY).Path
$CLI = Join-Path $BUILD_DIRECTORY "netcom_cli$EXECUTABLE_SUFFIX"
$SERVER = Join-Path $BUILD_DIRECTORY "netcom_example_33_heartbeat_control$EXECUTABLE_SUFFIX"
foreach ($program in @($CLI, $SERVER)) {
    if (-not (Test-Path $program)) {
        [Console]::Error.WriteLine("$program is not built")
        exit 1
    }
}
$WORK_DIRECTORY = Join-Path ([System.IO.Path]::GetTempPath()) "netcom-cli-test-$PID"
New-Item -ItemType Directory -Path $WORK_DIRECTORY | Out-Null

# count the cases
$passedCount = 0
$failedCount = 0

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

# run netcom_cli to its end, keep its output in the variables out and err and expose its exit code
function run_cli([string[]] $arguments) {
    $process = start_program $CLI $arguments 'cli'
    $exitCode = wait_for_program $process
    $script:out = (Get-Content (Join-Path $WORK_DIRECTORY 'cli.out') -Raw -ErrorAction SilentlyContinue)
    $script:err = (Get-Content (Join-Path $WORK_DIRECTORY 'cli.err') -Raw -ErrorAction SilentlyContinue)
    if ($null -eq $script:out) { $script:out = '' }
    if ($null -eq $script:err) { $script:err = '' }
    return $exitCode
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

try {
    # --help answers on the standard output with the exit code 0
    $exitCode = run_cli @('--help')
    report 'help' ($exitCode -eq 0 -and $out.StartsWith('usage: netcom_cli [options] COMMAND [ARGUMENT...]') -and $err -eq '')

    # --version answers on the standard output with the exit code 0
    $exitCode = run_cli @('--version')
    report 'version' ($exitCode -eq 0 -and $out -match '^netcom_cli [0-9]+\.[0-9]+\.[0-9]+ \(')

    # a wrong command line names its reason and prints the usage on the standard error and ends with the exit code 64
    foreach ($misuse in @('--bogus', 'bogus', 'ping', 'capabilities extra', 'send req tcp://127.0.0.1:1 text',
                          'control tcp://127.0.0.1:1 restart', '')) {
        $misuseArguments = @($misuse -split ' +' | Where-Object { $_ -ne '' })
        $exitCode = run_cli $misuseArguments
        $caseName = if ($misuse -eq '') { 'no arguments' } else { $misuse }
        report "misuse: $caseName" ($exitCode -eq 64 -and $out -eq '' -and $err.StartsWith('netcom_cli: ') `
                                    -and $err -match '(?m)^usage: netcom_cli \[options\] COMMAND')
    }

    # capabilities prints the capability line
    $exitCode = run_cli @('capabilities')
    report 'capabilities' ($exitCode -eq 0 -and $out -match '^libzmq [0-9]+\.[0-9]+\.[0-9]+ curve=1 ')

    # dump prints a file as text and names the status of a file that it refuses
    $arrayPath = Join-Path $WORK_DIRECTORY 'array.msgpack'
    [System.IO.File]::WriteAllBytes($arrayPath, [byte[]](0x93, 0x01, 0x02, 0x03))
    $exitCode = run_cli @('dump', $arrayPath)
    report 'dump' ($exitCode -eq 0 -and $out.StartsWith('array 3'))
    $bombPath = Join-Path $WORK_DIRECTORY 'bomb.msgpack'
    [System.IO.File]::WriteAllBytes($bombPath, [byte[]](0xDD, 0xFF, 0xFF, 0xFF, 0xFF))
    $exitCode = run_cli @('dump', $bombPath)
    report 'dump of a bomb' ($exitCode -eq 1 -and $out.Trim() -eq 'LIMIT_EXCEEDED')

    # keygen writes the key files into an existing directory and prints the public key only
    $keysDirectory = Join-Path $WORK_DIRECTORY 'keys'
    New-Item -ItemType Directory -Path $keysDirectory | Out-Null
    $exitCode = run_cli @('keygen', '--directory', $keysDirectory, '--name', 'server')
    $secretPath = Join-Path $keysDirectory 'server.key_secret'
    $keygenPassed = $exitCode -eq 0 -and (Test-Path (Join-Path $keysDirectory 'server.key')) -and (Test-Path $secretPath) `
        -and $out -match 'public key: '
    if ($keygenPassed) {
        $secretKey = (Get-Content $secretPath)[1]
        $keygenPassed = -not $out.Contains($secretKey)
    }
    report 'keygen' $keygenPassed

    # ping and control against a running program that binds a wildcard control endpoint
    $server = start_program $SERVER @('--seconds', '60', '--endpoint', 'tcp://127.0.0.1:*') 'server'
    $endpoint = wait_for_endpoint 'server' '^Started ControlServer on tcp://127\.0\.0\.1:[0-9]+$'
    if ($endpoint) {
        $exitCode = run_cli @('ping', $endpoint, '--attempts', '2')
        report 'ping' ($exitCode -eq 0 -and $out -match '(?m)^2 sent, 2 answered')
        $exitCode = run_cli @('control', $endpoint, 'statistics')
        report 'control statistics' ($exitCode -eq 0 -and $out -match '(?m)^STATISTICS: running' -and $out -match '(?m)^known_peers')
        $exitCode = run_cli @('control', $endpoint, 'stop')
        $serverExitCode = wait_for_program $server
        report 'control stop' ($exitCode -eq 0 -and $serverExitCode -eq 0 -and $out -match '(?m)^STOP: stopping')
    } else {
        Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue
        report 'ping' $false
        report 'control statistics' $false
        report 'control stop' $false
    }

    # a control command to an endpoint that nobody serves ends after its bounded retries with one report
    $exitCode = run_cli @('control', 'tcp://127.0.0.1:1', 'status', '--timeout', '100')
    report 'control retries' ($exitCode -eq 1 -and $err -match 'EXHAUSTED after 5 attempts')

    # send pub binds, waits for the first subscription and publishes, listen sub receives
    $sender = start_program $CLI @('send', 'pub', 'tcp://127.0.0.1:*', 'hello', '--count', '3', '--wait', '20000') 'send'
    $endpoint = wait_for_endpoint 'send' '^Started Publisher on tcp://127\.0\.0\.1:[0-9]+$'
    if ($endpoint) {
        $exitCode = run_cli @('listen', 'sub', $endpoint, '--limit', '3', '--seconds', '20')
        $senderExitCode = wait_for_program $sender
        report 'send pub and listen sub' ($exitCode -eq 0 -and $senderExitCode -eq 0 -and $out -match '(?m)^received 3, missed 0' -and $out -match 'request=3 ')
    } else {
        Stop-Process -Id $sender.Id -Force -ErrorAction SilentlyContinue
        report 'send pub and listen sub' $false
    }

    # listen pull binds, send push connects and sends
    $listener = start_program $CLI @('listen', 'pull', 'tcp://127.0.0.1:*', '--limit', '2', '--seconds', '20') 'listen'
    $endpoint = wait_for_endpoint 'listen' '^Started Puller on tcp://127\.0\.0\.1:[0-9]+$'
    if ($endpoint) {
        $exitCode = run_cli @('send', 'push', $endpoint, 'job', '--count', '2')
        $listenerExitCode = wait_for_program $listener
        $listenerOutput = Get-Content (Join-Path $WORK_DIRECTORY 'listen.out') -Raw
        report 'send push and listen pull' ($exitCode -eq 0 -and $listenerExitCode -eq 0 -and $listenerOutput -match '(?m)^received 2, missed 0')
    } else {
        Stop-Process -Id $listener.Id -Force -ErrorAction SilentlyContinue
        report 'send push and listen pull' $false
    }
} finally {
    Remove-Item -Recurse -Force $WORK_DIRECTORY -ErrorAction SilentlyContinue
}

# notify the user
if ($failedCount -gt 0) {
    [Console]::Error.WriteLine("netcom_cli cases failed: $failedCount, passed: $passedCount")
    exit 1
}
Write-Output "netcom_cli cases passed: $passedCount"
