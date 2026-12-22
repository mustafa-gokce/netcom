#
# run_websocket_test.ps1
#
# Build the project with the WebSocket transport of libzmq and run every test and every example against it.
#
# The PowerShell twin of tools/run_websocket_test.sh for Windows, with the compiler and Ninja on the path of the README.
# Without options the test build has ws:// with the builtin SHA1 of libzmq and no other dependency, with --tls it also
# asks for wss://, which libzmq leaves out without the GnuTLS headers, its tests then print a skip line.
# The switch reaches CMake through the NETCOM_TEST_WEBSOCKET or NETCOM_TEST_TLS environment variable, never through a
# -D option, which CMakeLists.txt does not read. The test run leaves out the six cases that prove in
# the default build that the extra transports are absent.
# CC and CXX select the compilers, as CMake reads them.
# It needs PowerShell 7 (pwsh), the Windows PowerShell 5.1 of the system is too old.
#
# usage: tools/run_websocket_test.ps1 [--tls] [--build-dir DIR]
#

#Requires -Version 7.0

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# settings with overridable defaults
$SOURCE_DIRECTORY = Split-Path -Parent $PSScriptRoot
$BUILD_DIRECTORY = if ($env:BUILD_DIRECTORY) { $env:BUILD_DIRECTORY } else { '' }
$GENERATOR = if ($env:CMAKE_GENERATOR) { $env:CMAKE_GENERATOR } else { 'Ninja' }
$JOBS = if ($env:JOBS) { [int]$env:JOBS } elseif ($env:CMAKE_BUILD_PARALLEL_LEVEL) {
    [int]$env:CMAKE_BUILD_PARALLEL_LEVEL
} else { [Environment]::ProcessorCount }
$EXECUTABLE_SUFFIX = if ($IsWindows) { '.exe' } else { '' }
$ABSENCE_CASES = '~[testUnsupportedTransports]~[testUnusedCapabilities]~[testReportAgainstTable]' +
    '~[testTextOfBuild]~[testMissingOptions]~[testHas]'

# print the usage text
function print_usage {
    Write-Output 'usage: tools/run_websocket_test.ps1 [--tls] [--build-dir DIR]'
    Write-Output '  --tls            also ask for wss with GnuTLS and the draft API (default build directory build-wss)'
    Write-Output '  --build-dir DIR  build directory (default build-ws in the source directory)'
    Write-Output "  CMAKE_GENERATOR sets the generator (default $GENERATOR), CC and CXX select the compilers"
    Write-Output "  JOBS sets the build jobs (default $JOBS`: CMAKE_BUILD_PARALLEL_LEVEL, else the processor count)"
}

# parse the arguments
$transport = 'ws'
for ($index = 0; $index -lt $args.Count; $index += 1) {
    $argument = $args[$index]
    if ($argument -eq '--help') {
        print_usage
        exit 0
    }
    if ($argument -eq '--tls') {
        $transport = 'wss'
        continue
    }
    if ($argument -eq '--build-dir' -and $index + 1 -lt $args.Count) {
        $index += 1
        $BUILD_DIRECTORY = $args[$index]
        continue
    }
    [Console]::Error.WriteLine("unknown option: $argument")
    print_usage
    exit 64
}
if (-not $BUILD_DIRECTORY) {
    $BUILD_DIRECTORY = Join-Path $SOURCE_DIRECTORY "build-$transport"
}
$switch = if ($transport -eq 'wss') { 'NETCOM_TEST_TLS' } else { 'NETCOM_TEST_WEBSOCKET' }

# run a command and stop the script when it fails
function invoke_checked([string] $command, [string[]] $arguments) {
    & $command @arguments
    if ($LASTEXITCODE -ne 0) {
        throw "$command $($arguments -join ' ') exited with $LASTEXITCODE"
    }
}

# configure the project with the transport
Write-Output "configure $transport test build with $switch=ON in $BUILD_DIRECTORY"
Set-Item -Path "env:$switch" -Value 'ON'
invoke_checked 'cmake' @('-S', $SOURCE_DIRECTORY, '-B', $BUILD_DIRECTORY, '-G', $GENERATOR, '-DCMAKE_BUILD_TYPE=Debug')

# build the project
invoke_checked 'cmake' @('--build', $BUILD_DIRECTORY, '--parallel', "$JOBS")

# run every test in declaration order but the cases that expect the default build
$testProgram = Join-Path $BUILD_DIRECTORY "netcom_test$EXECUTABLE_SUFFIX"
invoke_checked $testProgram @('--order', 'decl', '--reporter', 'console', $ABSENCE_CASES)

# run every example of the test build
invoke_checked 'pwsh' @('-NoProfile', '-File', (Join-Path $PSScriptRoot 'run_examples.ps1'), $BUILD_DIRECTORY)
