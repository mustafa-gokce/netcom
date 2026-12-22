#
# jobq_failover_test.ps1
#
# Failover test of the Binary Star pair with real processes on 127.0.0.1: every queued job completes after the failover.
#
# The PowerShell twin of tests/e2e/jobq_failover_test.sh for Windows, with the same options and the same output lines.
# It starts a primary and a backup broker, workers that know both, and a client with both endpoints,
# stops the primary while jobs are queued and waits until the backup is ACTIVE and the client is done.
# It counts the jobs that were unfinished at the kill and the jobs completed after it and prints
# "jobs queued at the failover: N; completed after: N" and "invariant,jobq,failover completed,ok|FAILED,DETAIL".
# The exit code is 1 when the two counts differ or a job ended without a result.
# Every wait has a deadline, the processes are stopped with Stop-Process -Force and the script ends them on exit.
# It needs PowerShell 7 (pwsh), the Windows PowerShell 5.1 of the system is too old.
#
# usage: tests/e2e/jobq_failover_test.ps1 [build directory] [--jobs N] [--seed N]
#

#Requires -Version 7.0

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# settings with overridable defaults
$SOURCE_DIRECTORY = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$BUILD_DIRECTORY = if ($env:BUILD_DIRECTORY) { $env:BUILD_DIRECTORY } else { Join-Path $SOURCE_DIRECTORY 'build' }
$JOB_COUNT = '100'
$SEED = '1'

# print the usage text
function print_usage {
    Write-Output 'tests/e2e/jobq_failover_test.ps1 [build directory] [--jobs N] [--seed N]'
    Write-Output "  build directory  CMake build directory with the jobq programs (default $BUILD_DIRECTORY)"
    Write-Output '  --jobs N         jobs that the client submits (default 100)'
    Write-Output '  --seed N         seed of the client and the kill time (default 1)'
}

# parse the arguments
$index = 0
while ($index -lt $args.Count) {
    $argument = [string]$args[$index]
    switch -CaseSensitive ($argument) {
        '--jobs' {
            if ($index + 1 -ge $args.Count) {
                [Console]::Error.WriteLine('--jobs needs a value')
                print_usage
                exit 64
            }
            $JOB_COUNT = [string]$args[$index + 1]
            $index += 2
        }
        '--seed' {
            if ($index + 1 -ge $args.Count) {
                [Console]::Error.WriteLine('--seed needs a value')
                print_usage
                exit 64
            }
            $SEED = [string]$args[$index + 1]
            $index += 2
        }
        '--help' {
            print_usage
            exit 0
        }
        default {
            if ($argument.StartsWith('-')) {
                [Console]::Error.WriteLine("unknown option: $argument")
                print_usage
                exit 64
            }
            $BUILD_DIRECTORY = $argument
            $index += 1
        }
    }
}

# the values must be valid
if ($JOB_COUNT -notmatch '^[0-9]+$' -or [long]$JOB_COUNT -lt 1) {
    [Console]::Error.WriteLine("--jobs needs a number of at least 1, got: $JOB_COUNT")
    exit 64
}
if ($SEED -notmatch '^[0-9]+$') {
    [Console]::Error.WriteLine("--seed needs a number, got: $SEED")
    exit 64
}
if (-not (Test-Path -PathType Container $BUILD_DIRECTORY)) {
    [Console]::Error.WriteLine("$BUILD_DIRECTORY is not a directory")
    exit 66
}
$BUILD_DIRECTORY = (Resolve-Path $BUILD_DIRECTORY).Path

# the programs of the build directory, a Windows build has the suffix .exe
$suffix = if ($IsWindows) { '.exe' } else { '' }
$BROKER = Join-Path $BUILD_DIRECTORY "netcom_jobq_broker$suffix"
$WORKER = Join-Path $BUILD_DIRECTORY "netcom_jobq_worker$suffix"
$CLIENT = Join-Path $BUILD_DIRECTORY "netcom_jobq_client$suffix"
$CLI = Join-Path $BUILD_DIRECTORY "netcom_cli$suffix"
foreach ($program in @($BROKER, $WORKER, $CLIENT, $CLI)) {
    if (-not (Test-Path -PathType Leaf $program)) {
        [Console]::Error.WriteLine("$program is not built")
        exit 66
    }
}
$WORKER_COUNT = 2
$BURN_MILLISECONDS = 40
$STEP_SECONDS = if ($env:STEP_SECONDS) { [int]$env:STEP_SECONDS } else { 60 }
$RUN_SECONDS = if ($env:RUN_SECONDS) { [int]$env:RUN_SECONDS } else { 180 }
$START_ATTEMPTS = 3
$WORK_DIRECTORY = Join-Path ([System.IO.Path]::GetTempPath()) ("jobq_failover_" + [System.Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $WORK_DIRECTORY | Out-Null
$PROCESSES = [System.Collections.Generic.List[System.Diagnostics.Process]]::new()

# suspend and resume a process, Windows has no signal for it
if ($IsWindows) {
    Add-Type -Namespace Netcom -Name Native -MemberDefinition @'
[System.Runtime.InteropServices.DllImport("ntdll.dll")] public static extern int NtSuspendProcess(System.IntPtr handle);
[System.Runtime.InteropServices.DllImport("ntdll.dll")] public static extern int NtResumeProcess(System.IntPtr handle);
'@
}
function suspend_process([System.Diagnostics.Process]$process) {
    if ($IsWindows) { [void][Netcom.Native]::NtSuspendProcess($process.Handle) } else { & kill -STOP $process.Id }
}
function resume_process([System.Diagnostics.Process]$process) {
    if ($IsWindows) { [void][Netcom.Native]::NtResumeProcess($process.Handle) } else { & kill -CONT $process.Id }
}

# kill every program that the script started and remove the work directory
function clean_up {
    foreach ($process in $PROCESSES) {
        if (-not $process.HasExited) {
            try { resume_process $process } catch { }
            Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
        }
    }
    if ($env:KEEP_WORK_DIRECTORY) {
        Write-Output "the logs are in $WORK_DIRECTORY"
    } else {
        Remove-Item -Recurse -Force -ErrorAction SilentlyContinue $WORK_DIRECTORY
    }
}

# an error that nobody expected still ends every program that the script started
trap {
    [Console]::Error.WriteLine("$_")
    clean_up
    exit 1
}

# print a failed invariant, then end the run
function fail([string]$text) {
    [Console]::Error.WriteLine($text)
    Write-Output "invariant,jobq,failover completed,FAILED,$text"
    clean_up
    exit 1
}

# start a program with its output in files of the work directory
function start_program([string]$path, [string]$name, [string[]]$arguments) {
    $process = Start-Process -FilePath $path -ArgumentList $arguments -PassThru -NoNewWindow `
        -RedirectStandardOutput (Join-Path $WORK_DIRECTORY "$name.txt") -RedirectStandardError (Join-Path $WORK_DIRECTORY "$name.err")
    $PROCESSES.Add($process)
    return $process
}

# wait up to the step time for a line of a file that matches a pattern and get it, empty when there is none
function wait_for_line([string]$file, [string]$pattern) {
    $deadline = [DateTime]::UtcNow.AddSeconds($STEP_SECONDS)
    while ([DateTime]::UtcNow -lt $deadline) {
        if (Test-Path $file) {
            $line = Get-Content $file -ErrorAction SilentlyContinue | Where-Object { $_ -match $pattern } | Select-Object -First 1
            if ($line) { return $line }
        }
        Start-Sleep -Milliseconds 50
    }
    return ''
}

# wait up to the step time until a broker printed its started lines, false when the process ended before
function wait_for_start([string]$name, [System.Diagnostics.Process]$process) {
    $file = Join-Path $WORK_DIRECTORY "$name.txt"
    $deadline = [DateTime]::UtcNow.AddSeconds($STEP_SECONDS)
    while ([DateTime]::UtcNow -lt $deadline) {
        if ((Test-Path $file) -and (Get-Content $file -ErrorAction SilentlyContinue | Where-Object { $_ -match '^Started BrokerPair on ' })) { return $true }
        if ($process.HasExited) { return $false }
        Start-Sleep -Milliseconds 50
    }
    return $false
}

# get the endpoint of the "Started <class> on <endpoint>" line of a program
function get_endpoint([string]$name, [string]$class) {
    $line = wait_for_line (Join-Path $WORK_DIRECTORY "$name.txt") "^Started $class on tcp://127\.0\.0\.1:[0-9]+$"
    if (-not $line) { fail "no Started $class line of $name" }
    return $line.Substring($line.LastIndexOf(' on ') + 4).Trim()
}

# get a counter of a broker from its control endpoint, zero when the broker does not answer
function get_counter([string]$endpoint, [string]$name) {
    $lines = & $CLI control $endpoint statistics --timeout 1000 2> $null
    foreach ($line in $lines) {
        if ($line -match "^$name\s+([0-9]+)\s*$") { return [int]$Matches[1] }
    }
    return 0
}

# get a free port, the system chooses it for a listener that closes at once
function get_free_port {
    $listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
    $listener.Start()
    $port = $listener.LocalEndpoint.Port
    $listener.Stop()
    return $port
}

# start the pair on two free state ports, each broker needs the port of the other at its start; a port that another
# program took between the reservation and the bind ends a broker, then the pair starts again on other ports,
# at most START_ATTEMPTS times, and a failure reports every attempt
$common = @('--seed', $SEED, '--clients', 'tcp://127.0.0.1:*', '--workers', 'tcp://127.0.0.1:*', '--statistics', 'tcp://127.0.0.1:*', '--control', 'tcp://127.0.0.1:*')
$start_report = ''
$pair_started = $false
for ($attempt = 1; $attempt -le $START_ATTEMPTS; $attempt++) {
    $PRIMARY_STATE_PORT = get_free_port
    $BACKUP_STATE_PORT = get_free_port
    $PRIMARY_NAME = "primary-$attempt"
    $BACKUP_NAME = "backup-$attempt"
    $PRIMARY_PROCESS = start_program $BROKER $PRIMARY_NAME ($common + @('--primary', '--state', "tcp://127.0.0.1:$PRIMARY_STATE_PORT", '--peer', "tcp://127.0.0.1:$BACKUP_STATE_PORT"))
    $BACKUP_PROCESS = start_program $BROKER $BACKUP_NAME ($common + @('--backup', '--state', "tcp://127.0.0.1:$BACKUP_STATE_PORT", '--peer', "tcp://127.0.0.1:$PRIMARY_STATE_PORT"))
    if ((wait_for_start $PRIMARY_NAME $PRIMARY_PROCESS) -and (wait_for_start $BACKUP_NAME $BACKUP_PROCESS)) {
        $pair_started = $true
        break
    }
    $start_report += "attempt $attempt on the state ports $PRIMARY_STATE_PORT and $BACKUP_STATE_PORT did not start; "
    foreach ($process in @($PRIMARY_PROCESS, $BACKUP_PROCESS)) {
        if (-not $process.HasExited) { Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue }
    }
}
if (-not $pair_started) { fail "the pair did not start after $START_ATTEMPTS attempts: $start_report" }
if ($start_report) { Write-Output "the pair started after a retry: $start_report" }
$PRIMARY_CLIENTS = get_endpoint $PRIMARY_NAME 'Broker'
$PRIMARY_WORKERS = get_endpoint $PRIMARY_NAME 'BrokerWorkers'
$PRIMARY_CONTROL = get_endpoint $PRIMARY_NAME 'ControlServer'
$BACKUP_CLIENTS = get_endpoint $BACKUP_NAME 'Broker'
$BACKUP_WORKERS = get_endpoint $BACKUP_NAME 'BrokerWorkers'
$BACKUP_CONTROL = get_endpoint $BACKUP_NAME 'ControlServer'

# the pair must have seen each other before the jobs come, a backup that never heard the primary does not take over
if (-not (wait_for_line (Join-Path $WORK_DIRECTORY "$PRIMARY_NAME.txt") '^primary: ACTIVE')) { fail 'the primary did not become ACTIVE' }
if (-not (wait_for_line (Join-Path $WORK_DIRECTORY "$BACKUP_NAME.txt") '^backup: PASSIVE')) { fail 'the backup did not become PASSIVE' }

# the workers know both brokers, the client knows both brokers
$WORKER_PROCESSES = @()
for ($index = 1; $index -le $WORKER_COUNT; $index++) {
    $WORKER_PROCESSES += start_program $WORKER "worker$index" @('--service', 'burn', '--ms', "$BURN_MILLISECONDS", '--seed', "$([int]$SEED * 100 + $index)", '--name', "failover-$index", '--brokers', "$PRIMARY_WORKERS,$BACKUP_WORKERS", '--control', 'tcp://127.0.0.1:*')
}
$CLIENT_PROCESS = start_program $CLIENT 'client' @('--brokers', "$PRIMARY_CLIENTS,$BACKUP_CLIENTS", '--seed', $SEED, '--timeout', '120000', 'submit-batch', 'burn', $JOB_COUNT)

# the kill time comes from the seed: after this many finished jobs, a fifth to three fifths of the batch
$jobs = [int]$JOB_COUNT
$KILL_AFTER = [int][Math]::Floor($jobs / 5) + (([long]$SEED * 7919) % ([int][Math]::Floor($jobs * 2 / 5) + 1))
if ($KILL_AFTER -ge $jobs) { $KILL_AFTER = $jobs - 1 }
$deadline = [DateTime]::UtcNow.AddSeconds($RUN_SECONDS)
while ([DateTime]::UtcNow -lt $deadline) {
    $finished_primary = get_counter $PRIMARY_CONTROL 'finished'
    if ($finished_primary -ge $KILL_AFTER) { break }
    if ($CLIENT_PROCESS.HasExited) { break }
    Start-Sleep -Milliseconds 50
}

# freeze the workers so that no job completes during the count, let the results in flight arrive, then count and kill
foreach ($process in $WORKER_PROCESSES) { suspend_process $process }
Start-Sleep -Milliseconds 500
$finished_primary = get_counter $PRIMARY_CONTROL 'finished'
Stop-Process -Id $PRIMARY_PROCESS.Id -Force
foreach ($process in $WORKER_PROCESSES) { resume_process $process }
$queued_at_failover = $jobs - $finished_primary
if ($queued_at_failover -le 0) { fail "the batch of $jobs jobs was done before the kill, use more jobs" }

# the backup takes over when the client and the workers turn to it, the client ends when every job has a result
if (-not $CLIENT_PROCESS.WaitForExit($RUN_SECONDS * 1000)) { fail "the client did not end within $RUN_SECONDS s after the failover" }
$CLIENT_PROCESS.WaitForExit()
$client_status = $CLIENT_PROCESS.ExitCode
$summary = Get-Content (Join-Path $WORK_DIRECTORY 'client.txt') | Where-Object { $_ -match '^summary ' } | Select-Object -First 1
if (-not $summary) { fail "the client printed no summary, exit code $client_status" }
function get_summary_value([string]$name) {
    if ($summary -match " $name=([0-9]+)") { return [int]$Matches[1] }
    return -1
}
$done_count = get_summary_value 'done'
$failed_count = get_summary_value 'failed'
$wrong_count = get_summary_value 'wrong'
$resubmitted_count = get_summary_value 'resubmitted'
$failover_count = get_summary_value 'failovers'

# the backup finished what the primary had not, its counters reach the control endpoint within 20 ms
Start-Sleep -Milliseconds 300
$finished_backup = get_counter $BACKUP_CONTROL 'finished'
Write-Output $summary
Write-Output "jobs queued at the failover: $queued_at_failover; completed after: $finished_backup"
$detail = "$queued_at_failover queued at the kill of $jobs jobs, $finished_backup completed by the backup, client done=$done_count failed=$failed_count wrong=$wrong_count resubmitted=$resubmitted_count failovers=$failover_count"
if ($client_status -eq 0 -and $done_count -eq $jobs -and $failed_count -eq 0 -and $wrong_count -eq 0 -and $finished_backup -eq $queued_at_failover) {
    Write-Output "invariant,jobq,failover completed,ok,$detail"
    clean_up
    exit 0
}
Write-Output "invariant,jobq,failover completed,FAILED,$detail"
clean_up
exit 1
