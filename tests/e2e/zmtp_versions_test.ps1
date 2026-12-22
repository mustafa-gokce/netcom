#
# zmtp_versions_test.ps1
#
# End-to-end test of the wire versions that libzmq 4.3.5 still speaks: a netcom SUB against a ZMTP 3.1, 3.0 and 2.0
# peer.
#
# The PowerShell twin of tests/e2e/zmtp_versions_test.sh for Windows, it builds nothing either.
# The build directory must hold netcom_cli. For every version the script starts tools/zmtp_old_peer.py on 127.0.0.1
# with a free port, lets netcom_cli listen sub subscribe to "abc" there and compares what the peer read with the bytes
# of the RFCs. Every check prints one line "invariant,zmtp,NAME,ok|FAILED,DETAIL".
# Every case runs before the exit code is set, 0 means that every check passed.
# It needs PowerShell 7 (pwsh) and Python 3.
#
# usage: tests/e2e/zmtp_versions_test.ps1 [build directory]
#

#Requires -Version 7.0

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# settings with overridable defaults
$SOURCE_DIRECTORY = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$BUILD_DIRECTORY = if ($env:BUILD_DIRECTORY) { $env:BUILD_DIRECTORY } else { Join-Path $SOURCE_DIRECTORY 'build' }
$EXECUTABLE_SUFFIX = if ($IsWindows) { '.exe' } else { '' }

# print the usage text
function print_usage {
    Write-Output 'usage: tests/e2e/zmtp_versions_test.ps1 [build directory]'
    Write-Output "  build directory  build directory with netcom_cli (default $BUILD_DIRECTORY)"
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
$PEER = Join-Path $SOURCE_DIRECTORY 'tools/zmtp_old_peer.py'
if (-not (Test-Path $CLI)) {
    [Console]::Error.WriteLine("$CLI is not built")
    exit 1
}
$PYTHON = if (Get-Command python3 -ErrorAction SilentlyContinue) { 'python3' } elseif (Get-Command python -ErrorAction SilentlyContinue) { 'python' } else { $null }
if (-not $PYTHON) {
    [Console]::Error.WriteLine('python3 is needed for tools/zmtp_old_peer.py')
    exit 1
}
$WORK_DIRECTORY = Join-Path ([System.IO.Path]::GetTempPath()) "zmtp-versions-test-$PID"
New-Item -ItemType Directory -Path $WORK_DIRECTORY | Out-Null
$failedCount = 0

# report an invariant
function invariant([string] $name, [bool] $passed, [string] $detail) {
    if ($passed) {
        Write-Output "invariant,zmtp,$name,ok,$detail"
    } else {
        Write-Output "invariant,zmtp,$name,FAILED,$detail"
        $script:failedCount += 1
    }
}

# run the peer of a version against a subscriber of "abc", expose the lines that the peer read
function run_version([string] $version) {
    $output = Join-Path $WORK_DIRECTORY "peer-$version.out"
    $peer = Start-Process -FilePath $PYTHON -ArgumentList @('-u', $PEER, '--version', $version, '--timeout', '10') `
        -PassThru -NoNewWindow -RedirectStandardOutput $output `
        -RedirectStandardError (Join-Path $WORK_DIRECTORY "peer-$version.err")
    $null = $peer.Handle
    $endpoint = ''
    for ($index = 0; $index -lt 100 -and -not $endpoint; $index += 1) {
        $text = Get-Content $output -Raw -ErrorAction SilentlyContinue
        if ($text -and $text -match 'Started OldPeer on (tcp://127\.0\.0\.1:\d+)') {
            $endpoint = $Matches[1]
        } else {
            Start-Sleep -Milliseconds 100
        }
    }
    if ($endpoint) {
        $cli = Start-Process -FilePath $CLI -ArgumentList @('listen', 'sub', $endpoint, 'abc', '--seconds', '2') `
            -PassThru -NoNewWindow -RedirectStandardOutput (Join-Path $WORK_DIRECTORY 'cli.out') `
            -RedirectStandardError (Join-Path $WORK_DIRECTORY 'cli.err')
        $null = $cli.Handle
        if (-not $cli.WaitForExit(10000)) {
            Stop-Process -Id $cli.Id -Force
        }
    }
    if (-not $peer.WaitForExit(15000)) {
        Stop-Process -Id $peer.Id -Force
    }
    return @(Get-Content $output -ErrorAction SilentlyContinue)
}

# get the rest of the first line that starts with the prefix, empty without one
function get_field([string[]] $lines, [string] $prefix) {
    foreach ($line in $lines) {
        if ($line.StartsWith($prefix)) {
            return $line.Substring($prefix.Length)
        }
    }
    return ''
}

try {
    # ZMTP 3.1: the subscription is a SUBSCRIBE command
    $lines = run_version '3.1'
    $frame = get_field $lines 'frame '
    invariant 'subscribe_command_3_1' ($frame -eq '04 09 53 55 42 53 43 52 49 42 45 61 62 63') "frame $frame"

    # ZMTP 3.0: the subscription is a message that starts with 1
    $lines = run_version '3.0'
    $frame = get_field $lines 'frame '
    $greeting = (get_field $lines 'greeting ')
    $greetingStart = if ($greeting.Length -ge 35) { $greeting.Substring(0, 35) } else { $greeting }
    invariant 'subscribe_message_3_0' ($frame -eq '00 01 61 62 63' -and $greetingStart -eq 'ff 00 00 00 00 00 00 00 01 7f 03 01') `
        "greeting $greetingStart frame $frame"

    # ZMTP 2.0: the short greeting with the type of a SUB, an empty identity, the same message
    $lines = run_version '2.0'
    $frame = get_field $lines 'frame '
    $greeting = get_field $lines 'greeting '
    $identity = get_field $lines 'identity '
    invariant 'subscribe_message_2_0' ($greeting -eq 'ff 00 00 00 00 00 00 00 01 7f 03 02' -and $identity -eq 'flags 00 size 0' -and $frame -eq '00 01 61 62 63') `
        "greeting $greeting identity $identity frame $frame"
} finally {
    Remove-Item -Recurse -Force $WORK_DIRECTORY -ErrorAction SilentlyContinue
}

# report the result
Write-Output "zmtp_versions_test: $failedCount failed"
if ($failedCount -ne 0) {
    exit 1
}
exit 0
