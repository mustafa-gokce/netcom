#
# run_consumers.ps1
#
# Build and run the consumer projects of the examples and two generated probes against this checkout of netcom.
#
# The PowerShell twin of tools/run_consumers.sh for Windows, with the compiler and Ninja on the path of the README.
# The examples NN_consume_with_add_subdirectory, NN_consume_with_fetch_content and NN_consume_installed_package are
# found by their names; each builds a program named like its directory without the number, which must exit with 0.
# The fetch content example takes the checkout through FETCHCONTENT_SOURCE_DIR_NETCOM in place of the download.
# The installed package example and the installed probe find netcom with find_package in the prefix that this script
# installs the checkout into, with the tests and the programs of netcom off.
# The standard probe adds the checkout without a C++ standard of its own, netcom must require C++17 of it.
# No compile command of a consumer may hold -Werror or -Wold-style-cast of netcom, and no build may print a compiler
# warning outside dep/; dependency warnings stay allowed as in the main build.
# CC and CXX select the compilers, as CMake reads them.
# It needs PowerShell 7 (pwsh), the Windows PowerShell 5.1 of the system is too old.
#
# usage: tools/run_consumers.ps1 [--build-dir DIR]
#

#Requires -Version 7.0

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# settings with overridable defaults
$SOURCE_DIRECTORY = Split-Path -Parent $PSScriptRoot
$BUILD_DIRECTORY = if ($env:BUILD_DIRECTORY) { $env:BUILD_DIRECTORY } else {
    Join-Path $SOURCE_DIRECTORY 'build-consumers'
}
$BUILD_TYPE = if ($env:BUILD_TYPE) { $env:BUILD_TYPE } else { 'Debug' }
$GENERATOR = if ($env:CMAKE_GENERATOR) { $env:CMAKE_GENERATOR } else { 'Ninja' }
$TIMEOUT_SECONDS = if ($env:TIMEOUT_SECONDS) { [int]$env:TIMEOUT_SECONDS } else { 60 }
$JOBS = if ($env:JOBS) { [int]$env:JOBS } elseif ($env:CMAKE_BUILD_PARALLEL_LEVEL) {
    [int]$env:CMAKE_BUILD_PARALLEL_LEVEL
} else { [Environment]::ProcessorCount }
$EXECUTABLE_SUFFIX = if ($IsWindows) { '.exe' } else { '' }
$STANDARD_PROBE_PROJECT = 'consume_without_cxx_standard'
$INSTALLED_PROBE_PROJECT = 'consume_installed_probe'

# print the usage text
function print_usage {
    Write-Output 'usage: tools/run_consumers.ps1 [--build-dir DIR]'
    Write-Output "  --build-dir DIR  build directory of the projects and of the installed package (default $BUILD_DIRECTORY)"
    Write-Output "  BUILD_TYPE sets the build type (default $BUILD_TYPE), CMAKE_GENERATOR the generator (default"
    Write-Output "  $GENERATOR), TIMEOUT_SECONDS stops a program after that time (default $TIMEOUT_SECONDS), CC and CXX"
    Write-Output '  select the compilers'
    Write-Output "  JOBS sets the build jobs (default $JOBS`: CMAKE_BUILD_PARALLEL_LEVEL, else the processor count)"
}

# parse the arguments
for ($index = 0; $index -lt $args.Count; $index += 1) {
    $argument = $args[$index]
    if ($argument -eq '--help') {
        print_usage
        exit 0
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
New-Item -ItemType Directory -Force -Path $BUILD_DIRECTORY | Out-Null
$BUILD_DIRECTORY = (Resolve-Path $BUILD_DIRECTORY).Path
$INSTALL_DIRECTORY = Join-Path $BUILD_DIRECTORY 'netcom-install'

# run a command and stop the script when it fails
function invoke_checked([string] $command, [string[]] $arguments) {
    & $command @arguments
    if ($LASTEXITCODE -ne 0) {
        throw "$command $($arguments -join ' ') exited with $LASTEXITCODE"
    }
}

# configure and build a project with its compile commands and a build log
function build_project([string] $project, [string] $projectDirectory, [string[]] $options = @()) {
    Write-Output "build    $project"
    $projectBuildDirectory = Join-Path $BUILD_DIRECTORY $project
    invoke_checked 'cmake' (@('-S', $projectDirectory, '-B', $projectBuildDirectory, '-G', $GENERATOR,
                              "-DCMAKE_BUILD_TYPE=$BUILD_TYPE", '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON') + $options)
    $logFile = Join-Path $BUILD_DIRECTORY "$project.build.log"
    cmake --build $projectBuildDirectory --parallel $JOBS 2>&1 | Tee-Object -FilePath $logFile
    if ($LASTEXITCODE -ne 0) {
        throw "the build of $project exited with $LASTEXITCODE"
    }
}

# build the checkout without its tests and programs and install it into the prefix of the installed consumers
function install_netcom {
    Write-Output "install  netcom into $INSTALL_DIRECTORY"
    $netcomBuildDirectory = Join-Path $BUILD_DIRECTORY 'netcom'
    invoke_checked 'cmake' @('-S', $SOURCE_DIRECTORY, '-B', $netcomBuildDirectory, '-G', $GENERATOR,
                             "-DCMAKE_BUILD_TYPE=$BUILD_TYPE", '-DNETCOM_BUILD_BINARIES=OFF', '-DNETCOM_BUILD_TESTS=OFF')
    invoke_checked 'cmake' @('--build', $netcomBuildDirectory, '--parallel', "$JOBS")
    invoke_checked 'cmake' @('--install', $netcomBuildDirectory, '--prefix', $INSTALL_DIRECTORY)
}

# write the source of a probe that builds an endpoint with the core library and reports the CURVE of libzmq
function write_probe_source([string] $probeDirectory) {
    New-Item -ItemType Directory -Force -Path $probeDirectory | Out-Null
    $source = @'
#include <iostream>

#include <zmq.h>

#include "core/include/Endpoint.h"

int main()
{
    std::cout << "probe " << netcom::Endpoint::getTcpWildcardEndpoint("127.0.0.1")
              << " curve=" << zmq_has("curve") << std::endl;
    return zmq_has("curve") == 1 ? 0 : 1;
}
'@
    Set-Content -Path (Join-Path $probeDirectory 'main.cpp') -Value $source
}

# write a consumer that adds the checkout without a C++ standard of its own
function write_standard_probe {
    $probeDirectory = Join-Path $BUILD_DIRECTORY "$STANDARD_PROBE_PROJECT-source"
    write_probe_source $probeDirectory
    $sourceDirectory = $SOURCE_DIRECTORY.Replace('\', '/')
    $project = @"
cmake_minimum_required(VERSION 3.16)
project($STANDARD_PROBE_PROJECT LANGUAGES C CXX)
add_subdirectory("$sourceDirectory" netcom EXCLUDE_FROM_ALL)
add_executable($STANDARD_PROBE_PROJECT main.cpp)
target_link_libraries($STANDARD_PROBE_PROJECT PRIVATE netcom::settings netcom::core netcom::zeromq)
"@
    Set-Content -Path (Join-Path $probeDirectory 'CMakeLists.txt') -Value $project
    return $probeDirectory
}

# write a consumer of the installed package
function write_installed_probe {
    $probeDirectory = Join-Path $BUILD_DIRECTORY "$INSTALLED_PROBE_PROJECT-source"
    write_probe_source $probeDirectory
    $project = @"
cmake_minimum_required(VERSION 3.16)
project($INSTALLED_PROBE_PROJECT LANGUAGES C CXX)
find_package(netcom 1.0 CONFIG REQUIRED)
add_executable($INSTALLED_PROBE_PROJECT main.cpp)
target_link_libraries($INSTALLED_PROBE_PROJECT PRIVATE netcom::settings netcom::core netcom::zeromq netcom::sodium)
"@
    Set-Content -Path (Join-Path $probeDirectory 'CMakeLists.txt') -Value $project
    return $probeDirectory
}

# check that no compile command of a consumer project holds a warning flag of netcom
function test_compile_commands([string] $project) {
    $commands = @(Get-Content -Raw (Join-Path $BUILD_DIRECTORY "$project/compile_commands.json") | ConvertFrom-Json)
    $flagged = @($commands | Where-Object {
        $_.file -notmatch '[/\\]dep[/\\]' -and $_.command -match '-Werror|-Wold-style-cast' })
    if ($commands.Count -eq 0 -or $flagged.Count -ne 0) {
        [Console]::Error.WriteLine("failed   ${project}: $($flagged.Count) of $($commands.Count) compile commands hold -Werror or -Wold-style-cast")
        return $false
    }
    Write-Host "passed   ${project}: no compile command of its own holds -Werror or -Wold-style-cast"
    return $true
}

# check that the build of a consumer project printed no compiler warning outside dep/
function test_build_output([string] $project) {
    $warnings = @(Get-Content (Join-Path $BUILD_DIRECTORY "$project.build.log") |
                  Where-Object { $_ -match 'warning:' -and $_ -notmatch '[/\\]dep[/\\]' })
    if ($warnings.Count -ne 0) {
        [Console]::Error.WriteLine("failed   ${project}: its build printed $($warnings.Count) warnings outside dep/")
        return $false
    }
    Write-Host "passed   ${project}: its build printed no warning outside dep/"
    return $true
}

# run the program of a consumer project, it must exit with 0 before the timeout
function invoke_project([string] $project, [string] $program) {
    $logFile = Join-Path $BUILD_DIRECTORY "$project.run.log"
    $process = Start-Process -FilePath (Join-Path $BUILD_DIRECTORY "$project/$program$EXECUTABLE_SUFFIX") `
                             -NoNewWindow -PassThru -RedirectStandardOutput $logFile -RedirectStandardError "$logFile.err"
    $null = $process.Handle
    if (-not $process.WaitForExit($TIMEOUT_SECONDS * 1000)) {
        Stop-Process -Id $process.Id -Force
        return $false
    }
    $process.WaitForExit()
    Get-Content $logFile, "$logFile.err" -ErrorAction SilentlyContinue | ForEach-Object { Write-Host $_ }
    if ($process.ExitCode -ne 0) {
        return $false
    }

    # the generated probes have no usage contract, the examples have
    if ($project -notmatch '^[0-9][0-9]_') {
        return $true
    }

    # --help must print the usage on the standard output with 0, an unknown option on the standard error with 64
    $programPath = Join-Path $BUILD_DIRECTORY "$project/$program$EXECUTABLE_SUFFIX"
    $helpProcess = Start-Process -FilePath $programPath -ArgumentList '--help' -NoNewWindow -PassThru `
                                 -RedirectStandardOutput "$logFile.help" -RedirectStandardError "$logFile.help.err"
    $null = $helpProcess.Handle
    $helpProcess.WaitForExit()
    $misuseProcess = Start-Process -FilePath $programPath -ArgumentList '--unknown-option' -NoNewWindow -PassThru `
                                   -RedirectStandardOutput "$logFile.misuse" -RedirectStandardError "$logFile.misuse.err"
    $null = $misuseProcess.Handle
    $misuseProcess.WaitForExit()
    $helpText = Get-Content "$logFile.help" -Raw
    $misuseErrorText = Get-Content "$logFile.misuse.err" -Raw
    if ($helpProcess.ExitCode -ne 0 -or -not $helpText -or $helpText -notmatch '(?m)^usage: .* \[options\]') {
        [Console]::Error.WriteLine("failed   ${project}: --help must print the usage on the standard output and end with 0")
        return $false
    }
    if ($misuseProcess.ExitCode -ne 64 -or -not $misuseErrorText -or $misuseErrorText -notmatch '(?m)^usage: .* \[options\]') {
        [Console]::Error.WriteLine("failed   ${project}: an unknown option must print the usage on the standard error and end with 64")
        return $false
    }
    return $true
}

# install the checkout for the installed consumers
install_netcom

# build every consumer of the examples
$projects = @()
$programs = @()
$examplesDirectory = Join-Path $SOURCE_DIRECTORY 'examples'
$projectDirectories = @()
if (Test-Path $examplesDirectory) {
    $projectDirectories = @(Get-ChildItem $examplesDirectory -Directory | Where-Object { $_.Name -match '^[0-9][0-9]_consume_' } |
                            Sort-Object Name)
}
foreach ($projectDirectory in $projectDirectories) {
    $project = $projectDirectory.Name
    $options = @()
    if ($project -like '*_consume_with_fetch_content') {
        $options = @("-DFETCHCONTENT_SOURCE_DIR_NETCOM=$SOURCE_DIRECTORY")
    } elseif ($project -like '*_consume_installed_package') {
        $options = @("-DCMAKE_PREFIX_PATH=$INSTALL_DIRECTORY")
    }
    build_project $project $projectDirectory.FullName $options
    $projects += $project
    $programs += ($project -replace '^[0-9][0-9]_', '')
}

# build the two probes
build_project $STANDARD_PROBE_PROJECT (write_standard_probe)
$projects += $STANDARD_PROBE_PROJECT
$programs += $STANDARD_PROBE_PROJECT
build_project $INSTALLED_PROBE_PROJECT (write_installed_probe) @("-DCMAKE_PREFIX_PATH=$INSTALL_DIRECTORY")
$projects += $INSTALLED_PROBE_PROJECT
$programs += $INSTALLED_PROBE_PROJECT

# check and run every consumer
$failedSteps = @()
for ($index = 0; $index -lt $projects.Count; $index += 1) {
    $project = $projects[$index]
    if (-not (test_compile_commands $project)) {
        $failedSteps += "$project compile commands"
    }
    if (-not (test_build_output $project)) {
        $failedSteps += "$project warnings"
    }
    if (invoke_project $project $programs[$index]) {
        Write-Output "passed   $project"
    } else {
        [Console]::Error.WriteLine("failed   $project")
        $failedSteps += $project
    }
}

# notify the user
if ($failedSteps.Count -gt 0) {
    [Console]::Error.WriteLine("consumers failed: $($failedSteps -join ',')")
    exit 1
}
Write-Output "consumers passed: $($projects.Count), skipped: 0"
