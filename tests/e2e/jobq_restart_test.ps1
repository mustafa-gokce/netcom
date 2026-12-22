#
# jobq_restart_test.ps1
#
# Restart test of the job broker with real processes on 127.0.0.1: a hard kill loses no accepted job.
#
# The PowerShell twin of tests/e2e/jobq_restart_test.sh for Windows, with the same options and the same output lines.
# It starts a broker with a journal in a temporary work directory, two burn workers and a client that submits a batch
# with a fixed seed. Every program binds tcp://127.0.0.1:* and the script reads the bound endpoints from the
# "Started <Class> on <endpoint>" lines. After a number of finished jobs that follows the seed it suspends the workers
# and the client, reads the counters of the broker from its control endpoint and stops it with Stop-Process -Force,
# the SIGKILL of Windows. It starts the broker again on the same journal and the same ports for clients and workers;
# the broker logs "recovered N jobs", the client resubmits the jobs that it still waits for and the workers register
# again.
# It prints the invariant lines "invariant,jobq,restart lost none,ok|FAILED,DETAIL" and
# "invariant,jobq,restart done once,ok|FAILED,DETAIL" and the measured line "measured,jobq,restart,flush=MODE,..."
# with the times of the batch; the exit code is 1 when one invariant failed.
# Every wait has a deadline, the processes are stopped with Stop-Process -Force and the script ends them on exit.
# It needs PowerShell 7 (pwsh), the Windows PowerShell 5.1 of the system is too old.
#
# usage: tests/e2e/jobq_restart_test.ps1 [build directory] [--jobs N] [--flush MODE] [--seed N]
#

#Requires -Version 7.0

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# settings with overridable defaults
$SOURCE_DIRECTORY = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$BUILD_DIRECTORY = if ($env:BUILD_DIRECTORY) { $env:BUILD_DIRECTORY } else { Join-Path $SOURCE_DIRECTORY 'build' }
$JOB_COUNT = '100'
$FLUSH_MODE = 'record'
$SEED = '1'

# print the usage text
function print_usage {
    Write-Output 'usage: tests/e2e/jobq_restart_test.ps1 [build directory] [--jobs N] [--flush MODE] [--seed N]'
    Write-Output "  build directory  CMake build directory with the jobq programs (default $BUILD_DIRECTORY)"
    Write-Output '  --jobs N         jobs that the client submits (default 100)'
    Write-Output '  --flush MODE     journal flush of the broker, record or batch (default record)'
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
        '--flush' {
            if ($index + 1 -ge $args.Count) {
                [Console]::Error.WriteLine('--flush needs a value')
                print_usage
                exit 64
            }
            $FLUSH_MODE = [string]$args[$index + 1]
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
if ($JOB_COUNT -notmatch '^[0-9]+$' -or $JOB_COUNT -match '^0+$') {
    [Console]::Error.WriteLine("--jobs needs a number above 0, got: $JOB_COUNT")
    exit 64
}
if ($FLUSH_MODE -cnotin @('record', 'batch')) {
    [Console]::Error.WriteLine("--flush must be one of record, batch, got: $FLUSH_MODE")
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
$BURN_MILLISECONDS = 50
$CLIENT_TIMEOUT_MILLISECONDS = 30000 + [long]$JOB_COUNT * $BURN_MILLISECONDS
$STEP_SECONDS = if ($env:STEP_SECONDS) { [int]$env:STEP_SECONDS } else { 60 }
$RUN_SECONDS = if ($env:RUN_SECONDS) { [int]$env:RUN_SECONDS } else { [int][Math]::Floor($CLIENT_TIMEOUT_MILLISECONDS / 1000) + 60 }
$WORK_DIRECTORY = Join-Path ([System.IO.Path]::GetTempPath()) ("jobq_restart_" + [System.Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $WORK_DIRECTORY | Out-Null
$JOURNAL = Join-Path $WORK_DIRECTORY 'jobq.journal'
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
            [void]$process.WaitForExit(5000)
        }
    }
    Remove-Item -Recurse -Force -ErrorAction SilentlyContinue $WORK_DIRECTORY
}

# print the end of every output file, for a failed run
function print_logs {
    foreach ($file in Get-ChildItem -Path $WORK_DIRECTORY -File -ErrorAction SilentlyContinue | Where-Object { $_.Extension -in @('.txt', '.err') }) {
        [Console]::Error.WriteLine("--- $($file.Name)")
        foreach ($line in (Get-Content $file.FullName -Tail 15 -ErrorAction SilentlyContinue)) {
            [Console]::Error.WriteLine($line)
        }
    }
}

# print both invariants as failed, then end the run
function fail([string]$text) {
    [Console]::Error.WriteLine($text)
    print_logs
    Write-Output "invariant,jobq,restart lost none,FAILED,$text"
    Write-Output "invariant,jobq,restart done once,FAILED,$text"
    clean_up
    exit 1
}

# start a program with its output in files of the work directory
function start_program([string]$path, [string]$name, [string[]]$arguments) {
    $process = Start-Process -FilePath $path -ArgumentList $arguments -PassThru -NoNewWindow `
        -RedirectStandardOutput (Join-Path $WORK_DIRECTORY "$name.txt") -RedirectStandardError (Join-Path $WORK_DIRECTORY "$name.err")
    $null = $process.Handle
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

# get the endpoint of the "Started <class> on <endpoint>" line of a program
function get_endpoint([string]$name, [string]$class) {
    $line = wait_for_line (Join-Path $WORK_DIRECTORY "$name.txt") "^Started $class on tcp://127\.0\.0\.1:[0-9]+$"
    if (-not $line) { fail "no Started $class line of $name" }
    return $line.Substring($line.LastIndexOf(' on ') + 4).Trim()
}

# get a counter of a broker from its control endpoint, -1 when the broker does not answer
function get_counter([string]$endpoint, [string]$name) {
    $lines = & $CLI control $endpoint statistics --timeout 1000 2> $null
    foreach ($line in $lines) {
        if ($line -match "^$name\s+([0-9]+)\s*$") { return [int]$Matches[1] }
    }
    return -1
}

# start the broker on the journal with the endpoints of clients and workers
function start_broker([string]$name, [string]$clients, [string]$workers) {
    return start_program $BROKER $name @('--name', 'restart', '--seed', $SEED, '--clients', $clients, '--workers', $workers,
        '--statistics', 'tcp://127.0.0.1:*', '--control', 'tcp://127.0.0.1:*', '--journal', $JOURNAL, '--flush', $FLUSH_MODE)
}

# the first broker binds free ports, the second one takes them over
$BROKER_PROCESS = start_broker 'broker1' 'tcp://127.0.0.1:*' 'tcp://127.0.0.1:*'
$CLIENTS_ENDPOINT = get_endpoint 'broker1' 'Broker'
$WORKERS_ENDPOINT = get_endpoint 'broker1' 'BrokerWorkers'
$CONTROL_ENDPOINT = get_endpoint 'broker1' 'ControlServer'

# the burn workers and the client with the fixed seed
$WORKER_PROCESSES = @()
for ($index = 1; $index -le $WORKER_COUNT; $index++) {
    $WORKER_PROCESSES += start_program $WORKER "worker$index" @('--service', 'burn', '--ms', "$BURN_MILLISECONDS", '--capacity', '1', '--seed', "$([long]$SEED * 100 + $index)", '--name', "restart-$index", '--brokers', $WORKERS_ENDPOINT, '--control', 'tcp://127.0.0.1:*')
    $null = get_endpoint "worker$index" 'Worker'
}
$CLIENT_PROCESS = start_program $CLIENT 'client' @('--name', 'client', '--brokers', $CLIENTS_ENDPOINT, '--seed', $SEED, '--timeout', "$CLIENT_TIMEOUT_MILLISECONDS", 'submit-batch', 'burn', $JOB_COUNT)
$stopwatch = [System.Diagnostics.Stopwatch]::StartNew()

# the kill time comes from the seed: after this many finished jobs, a fifth to three fifths of the batch
$jobs = [int]$JOB_COUNT
$KILL_AFTER = [int][Math]::Floor($jobs / 5) + (([long]$SEED * 7919) % ([int][Math]::Floor($jobs * 2 / 5) + 1))
if ($KILL_AFTER -ge $jobs) { $KILL_AFTER = $jobs - 1 }
$deadline = [DateTime]::UtcNow.AddSeconds($RUN_SECONDS)
while ([DateTime]::UtcNow -lt $deadline) {
    if ((get_counter $CONTROL_ENDPOINT 'finished') -ge $KILL_AFTER) { break }
    if ($CLIENT_PROCESS.HasExited) { break }
    Start-Sleep -Milliseconds 50
}

# freeze the workers and the client so that the counters stand still, let the last batch reach the journal
foreach ($process in ($WORKER_PROCESSES + @($CLIENT_PROCESS))) {
    if (-not $process.HasExited) { suspend_process $process }
}
Start-Sleep -Milliseconds 500
$accepted_count = get_counter $CONTROL_ENDPOINT 'accepted'
$finished_count = get_counter $CONTROL_ENDPOINT 'finished'
$failed_count = get_counter $CONTROL_ENDPOINT 'failed'
if ($accepted_count -lt 0 -or $finished_count -lt 0 -or $failed_count -lt 0) { fail 'the broker did not answer on its control endpoint before the kill' }
$open_count = $accepted_count - $finished_count - $failed_count
if ($open_count -le 0) { fail "the batch of $jobs jobs was done before the kill, use more jobs" }

# the hard kill, no flush and no goodbye
Stop-Process -Id $BROKER_PROCESS.Id -Force
[void]$BROKER_PROCESS.WaitForExit(5000)

# the broker starts again on the same journal and the same ports, then the workers and the client go on
$null = start_broker 'broker2' $CLIENTS_ENDPOINT $WORKERS_ENDPOINT
$RESTARTED_CONTROL_ENDPOINT = get_endpoint 'broker2' 'ControlServer'
$null = get_endpoint 'broker2' 'BrokerWorkers'
$recovered_line = wait_for_line (Join-Path $WORK_DIRECTORY 'broker2.err') 'recovered [0-9]+ jobs'
if (-not $recovered_line) { fail 'the restarted broker did not recover its journal' }
$recovered_count = [int]($recovered_line -replace '.*recovered ([0-9]+) jobs.*', '$1')
Write-Output "jobs open at the kill: $open_count; recovered after it: $recovered_count"
foreach ($process in ($WORKER_PROCESSES + @($CLIENT_PROCESS))) {
    if (-not $process.HasExited) { resume_process $process }
}

# the client ends when every job has a result
if (-not $CLIENT_PROCESS.WaitForExit($RUN_SECONDS * 1000)) { fail "the client did not end within $RUN_SECONDS s after the restart" }
$CLIENT_PROCESS.WaitForExit()
$client_status = $CLIENT_PROCESS.ExitCode
$elapsed_milliseconds = $stopwatch.ElapsedMilliseconds
$summary = Get-Content (Join-Path $WORK_DIRECTORY 'client.txt') | Where-Object { $_ -match '^summary ' } | Select-Object -First 1
if (-not $summary) { fail "the client printed no summary, exit code $client_status" }
function get_summary_value([string]$name) {
    if ($summary -match " $name=([0-9]+)") { return [long]$Matches[1] }
    return -1
}
$submitted_count = get_summary_value 'submitted'
$done_count = get_summary_value 'done'
$client_failed_count = get_summary_value 'failed'
$wrong_count = get_summary_value 'wrong'
$duplicate_count = get_summary_value 'duplicates'
$resubmitted_count = get_summary_value 'resubmitted'
Write-Output $summary

# the restarted broker ended every job that it knew, its gauges reach the control endpoint within 20 ms
Start-Sleep -Milliseconds 300
$queued_count = get_counter $RESTARTED_CONTROL_ENDPOINT 'queued_jobs'
$running_count = get_counter $RESTARTED_CONTROL_ENDPOINT 'running_jobs'
$unroutable_count = get_counter $RESTARTED_CONTROL_ENDPOINT 'unroutable'

# no accepted job lost: the journal brought back every job that was open at the kill and the broker ended them all
$invariant_failures = 0
$lost_detail = "$open_count open at the kill of $accepted_count accepted, $finished_count finished and $failed_count failed, $recovered_count recovered, $(if ($queued_count -ge 0) { $queued_count } else { 'unknown' }) queued and $(if ($running_count -ge 0) { $running_count } else { 'unknown' }) running at the end"
if ($recovered_count -ge $open_count -and $queued_count -eq 0 -and $running_count -eq 0) {
    Write-Output "invariant,jobq,restart lost none,ok,$lost_detail"
} else {
    Write-Output "invariant,jobq,restart lost none,FAILED,$lost_detail"
    $invariant_failures += 1
}

# every job exactly once at the client: each one done, none failed, none counted twice and every result right
$once_detail = "client exit $client_status, submitted=$submitted_count done=$done_count failed=$client_failed_count wrong=$wrong_count, $duplicate_count second results dropped, $resubmitted_count resubmitted, $(if ($unroutable_count -ge 0) { $unroutable_count } else { 'unknown' }) unroutable at the restarted broker"
if ($client_status -eq 0 -and $submitted_count -eq $jobs -and $done_count -eq $jobs -and $client_failed_count -eq 0 -and $wrong_count -eq 0) {
    Write-Output "invariant,jobq,restart done once,ok,$once_detail"
} else {
    Write-Output "invariant,jobq,restart done once,FAILED,$once_detail"
    $invariant_failures += 1
}

# the times of the batch with the flush mode, the freeze of half a second included
$client_elapsed = get_summary_value 'elapsed_ms'
$p50_milliseconds = get_summary_value 'p50_ms'
$p99_milliseconds = get_summary_value 'p99_ms'
Write-Output "measured,jobq,restart,flush=$FLUSH_MODE,jobs=$jobs,milliseconds=$elapsed_milliseconds,client_ms=$client_elapsed,p50_ms=$p50_milliseconds,p99_ms=$p99_milliseconds,recovered=$recovered_count"

# a failed invariant fails the run
if ($invariant_failures -gt 0) {
    print_logs
    clean_up
    exit 1
}
clean_up
exit 0
