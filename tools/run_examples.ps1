#
# run_examples.ps1
#
# Run every example program of a build directory and fail when one of them does not end with exit code 0.
#
# The PowerShell twin of tools/run_examples.sh for Windows, it builds nothing either.
# Every example ends by itself in its default mode, a long-running one gets the arguments that examples/README.md lists
# for the runner, so its output stays deterministic. The draft example is skipped with a line when it is not built.
# So is every other example that only a build with the draft API, PGM or NORM has.
# So is an example of the WebSocket, TLS or VMCI test build in every build without that transport.
# Every example must also answer --help with its usage on the standard output and exit code 0, and an unknown option with its
# usage on the standard error and exit code 64.
# Exit code 0 of an example is the expected result, 1 is not, 64 is a wrong command line.
# Every example runs before the exit code is set.
# It needs PowerShell 7 (pwsh), the Windows PowerShell 5.1 of the system is too old.
#
# usage: tools/run_examples.ps1 [build directory]
#

#Requires -Version 7.0

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# settings with overridable defaults
$SOURCE_DIRECTORY = Split-Path -Parent $PSScriptRoot
$TIMEOUT_SECONDS = if ($env:TIMEOUT_SECONDS) { [int]$env:TIMEOUT_SECONDS } else { 60 }
$RUN_SECONDS = if ($env:RUN_SECONDS) { [int]$env:RUN_SECONDS } else { 2 }
$EXECUTABLE_SUFFIX = if ($IsWindows) { '.exe' } else { '' }

# print the usage text
function print_usage {
    Write-Output 'usage: tools/run_examples.ps1 [build directory]'
    Write-Output '  build directory  CMake build directory with the example programs (default build)'
    Write-Output "  TIMEOUT_SECONDS stops an example after that time (default $TIMEOUT_SECONDS)"
    Write-Output "  RUN_SECONDS sets the run time of the examples that take --seconds (default $RUN_SECONDS)"
}

# check the arguments
if ($args.Count -ge 1 -and $args[0] -eq '--help') {
    print_usage
    exit 0
}
if ($args.Count -gt 1) {
    [Console]::Error.WriteLine("unexpected argument: $($args[1])")
    print_usage
    exit 64
}

# select the build directory
$BUILD_DIRECTORY = (Resolve-Path $(if ($args.Count -ge 1) { $args[0] } else { Join-Path $SOURCE_DIRECTORY 'build' })).Path
$WORK_DIRECTORY = Join-Path ([System.IO.Path]::GetTempPath()) "netcom-examples-$PID"
New-Item -ItemType Directory -Path $WORK_DIRECTORY | Out-Null

# get the runner arguments of an example from its row in examples/README.md, none when it has no row
function get_example_arguments([string] $exampleName) {
    $indexFile = Join-Path $SOURCE_DIRECTORY 'examples/README.md'
    if (-not (Test-Path $indexFile)) {
        return @()
    }
    foreach ($line in Get-Content $indexFile) {
        $columns = $line.Split('|')
        if ($columns.Count -ge 4 -and $columns[1].Trim() -eq $exampleName) {
            $arguments = $columns[3].Replace('`', '').Trim().Replace('SECONDS', [string]$RUN_SECONDS)
            if ($arguments -eq '') {
                return @()
            }
            return @($arguments -split ' +')
        }
    }
    return @()
}

# get the part of libzmq that a build needs for an example, empty for an example of every build
function get_example_build_part([string] $exampleName) {
    if ($exampleName -like '*draft*' -or $exampleName -eq '43_multicast_radio_dish' -or $exampleName -eq '44_dgram_gateway') {
        return 'the draft API'
    }
    if ($exampleName -eq '45_pgm_feed') {
        return 'PGM'
    }
    if ($exampleName -eq '46_norm_feed') {
        return 'NORM'
    }
    if ($exampleName -eq '47_websocket') {
        return 'WebSocket'
    }
    if ($exampleName -eq '48_secure_websocket') {
        return 'TLS'
    }
    if ($exampleName -eq '49_vm_transports') {
        return 'VMCI'
    }
    return ''
}

# run an example with its runner arguments, stop it after the timeout and expose its exit code
function run_example([string] $program, [string] $logFile, [string] $exampleName) {
    $startArguments = @{
        FilePath = $program
        PassThru = $true
        NoNewWindow = $true
        RedirectStandardOutput = $logFile
        RedirectStandardError = "$logFile.err"
    }
    $arguments = @(get_example_arguments $exampleName)
    if ($arguments.Count -gt 0) {
        $startArguments.ArgumentList = $arguments
    }
    $process = Start-Process @startArguments
    $null = $process.Handle
    if (-not $process.WaitForExit($TIMEOUT_SECONDS * 1000)) {
        Stop-Process -Id $process.Id -Force
        return 124
    }
    $process.WaitForExit()
    return $process.ExitCode
}

# check the usage contract of an example: --help prints the usage on the standard output and ends with 0,
# an unknown option names its reason and prints the usage on the standard error and ends with 64
function test_usage([string] $program, [string] $programName) {
    $helpLog = Join-Path $WORK_DIRECTORY "$programName.help"
    $misuseLog = Join-Path $WORK_DIRECTORY "$programName.misuse"
    $helpProcess = Start-Process -FilePath $program -ArgumentList '--help' -PassThru -NoNewWindow -RedirectStandardOutput $helpLog -RedirectStandardError "$helpLog.err"
    $null = $helpProcess.Handle
    $helpProcess.WaitForExit()
    $misuseProcess = Start-Process -FilePath $program -ArgumentList '--unknown-option' -PassThru -NoNewWindow -RedirectStandardOutput $misuseLog -RedirectStandardError "$misuseLog.err"
    $null = $misuseProcess.Handle
    $misuseProcess.WaitForExit()
    $helpText = (Get-Content $helpLog -Raw)
    $helpErrorText = (Get-Content "$helpLog.err" -Raw)
    $misuseText = (Get-Content $misuseLog -Raw)
    $misuseErrorText = (Get-Content "$misuseLog.err" -Raw)
    $usageLine = "usage: $programName [options]"
    if ($helpProcess.ExitCode -ne 0 -or $helpErrorText -or -not $helpText -or -not $helpText.StartsWith($usageLine)) {
        [Console]::Error.WriteLine("usage   ${programName}: --help must print the usage on the standard output and end with 0 (exit code $($helpProcess.ExitCode))")
        return $false
    }
    if ($misuseProcess.ExitCode -ne 64 -or $misuseText -or -not $misuseErrorText -or -not $misuseErrorText.Contains($usageLine)) {
        [Console]::Error.WriteLine("usage   ${programName}: an unknown option must print the usage on the standard error and end with 64 (exit code $($misuseProcess.ExitCode))")
        return $false
    }
    return $true
}

# run every example of the examples directory in the order of its number
$failedExamples = @()
$skippedExamples = @()
$passedCount = 0
try {
    $examplesDirectory = Join-Path $SOURCE_DIRECTORY 'examples'
    $sourceFiles = @()
    if (Test-Path $examplesDirectory) {
        $sourceFiles = @(Get-ChildItem $examplesDirectory -Filter '*.cpp' | Sort-Object Name)
    }
    foreach ($sourceFile in $sourceFiles) {
        if ($sourceFile.Name -notmatch '^[0-9][0-9]_') {
            continue
        }
        $exampleName = $sourceFile.BaseName
        $programName = "netcom_example_$exampleName"
        $program = Join-Path $BUILD_DIRECTORY "$programName$EXECUTABLE_SUFFIX"
        $logFile = Join-Path $WORK_DIRECTORY "$programName.log"

        # program must be built, the draft example only in the draft build
        if (-not (Test-Path $program) -and $exampleName -like '*draft*') {
            Write-Output "skipped  $programName (not built without the draft API)"
            $skippedExamples += $programName
            continue
        }

        # an example of another part of libzmq only in a build with that part
        $buildPart = get_example_build_part $exampleName
        if (-not (Test-Path $program) -and $buildPart -ne '') {
            Write-Output "skipped  $programName (not built without $buildPart)"
            $skippedExamples += $programName
            continue
        }
        if (-not (Test-Path $program)) {
            [Console]::Error.WriteLine("failed   $programName (not found in $BUILD_DIRECTORY)")
            $failedExamples += $programName
            continue
        }

        # run the example and keep its exit code
        $exitCode = run_example $program $logFile $exampleName
        if ($exitCode -ne 0) {
            Get-Content $logFile, "$logFile.err" -ErrorAction SilentlyContinue | ForEach-Object { [Console]::Error.WriteLine($_) }
            [Console]::Error.WriteLine("failed   $programName (exit code $exitCode)")
            $failedExamples += $programName
            continue
        }
        if (-not (test_usage $program $programName)) {
            $failedExamples += $programName
            continue
        }
        Write-Output "passed   $programName"
        $passedCount += 1
    }
} finally {
    Remove-Item -Recurse -Force $WORK_DIRECTORY -ErrorAction SilentlyContinue
}

# notify the user
if ($failedExamples.Count -gt 0) {
    [Console]::Error.WriteLine("examples failed: $($failedExamples -join ',')")
    exit 1
}
Write-Output "examples passed: $passedCount, skipped: $($skippedExamples.Count)"
