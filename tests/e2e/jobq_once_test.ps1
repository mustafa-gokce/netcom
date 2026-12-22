#
# jobq_once_test.ps1
#
# Chaos test of the job broker with real processes on 127.0.0.1: every job is done once and none is lost or failed.
#
# The PowerShell twin of tests/e2e/jobq_once_test.sh for Windows, with the same options and the same output lines.
# It runs a broker pair with journals, workers and a client, and while the client submits it kills workers at
# random, restarts the broker, fails the pair over and, with --relay, puts tools/hostile_relay.py with the profile
# between the client and the brokers. It samples the resident memory of every process once a second.
# It prints the invariant lines "invariant,jobq,done once,...", "invariant,jobq,none lost,..." and
# "invariant,jobq,memory flat,..." in the words of the .ps1 twin; the exit code is 1 when one failed.
# Every wait has a deadline, the processes are stopped with Stop-Process -Force and the script ends them on exit.
# It needs PowerShell 7 (pwsh), the Windows PowerShell 5.1 of the system is too old.
#
# usage: tests/e2e/jobq_once_test.ps1 [build directory] [--jobs N] [--kill-workers N] [--failover N] [--relay PROFILE] [--seed N] [--restart-broker]
#

#Requires -Version 7.0

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# settings with overridable defaults
$SOURCE_DIRECTORY = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$BUILD_DIRECTORY = if ($env:BUILD_DIRECTORY) { $env:BUILD_DIRECTORY } else { Join-Path $SOURCE_DIRECTORY 'build' }
$JOB_COUNT = '200'
$KILL_WORKER_COUNT = '2'
$FAILOVER_COUNT = '0'
$RELAY_PROFILE = ''
$SEED = '1'
$RESTART_BROKER = 'false'

# print the usage text
function print_usage {
    Write-Output 'tests/e2e/jobq_once_test.ps1 [build directory] [--jobs N] [--kill-workers N] [--failover N] [--relay PROFILE] [--seed N] [--restart-broker]'
    Write-Output "  build directory  CMake build directory with the jobq programs (default $BUILD_DIRECTORY)"
    Write-Output '  --jobs N         jobs that the client submits (default 200)'
    Write-Output '  --kill-workers N workers killed at random during the run (default 2)'
    Write-Output '  --failover N     failovers of the broker pair during the run (default 0)'
    Write-Output '  --relay PROFILE  profile of tools/hostile_relay.py between client and brokers, none by default'
    Write-Output '  --seed N         seed of the client, the kills and the relay (default 1)'
    Write-Output '  --restart-broker kill and restart the active broker once during the run'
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
        '--kill-workers' {
            if ($index + 1 -ge $args.Count) {
                [Console]::Error.WriteLine('--kill-workers needs a value')
                print_usage
                exit 64
            }
            $KILL_WORKER_COUNT = [string]$args[$index + 1]
            $index += 2
        }
        '--failover' {
            if ($index + 1 -ge $args.Count) {
                [Console]::Error.WriteLine('--failover needs a value')
                print_usage
                exit 64
            }
            $FAILOVER_COUNT = [string]$args[$index + 1]
            $index += 2
        }
        '--relay' {
            if ($index + 1 -ge $args.Count) {
                [Console]::Error.WriteLine('--relay needs a value')
                print_usage
                exit 64
            }
            $RELAY_PROFILE = [string]$args[$index + 1]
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
        '--restart-broker' {
            $RESTART_BROKER = 'true'
            $index += 1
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
if ($KILL_WORKER_COUNT -notmatch '^[0-9]+$') {
    [Console]::Error.WriteLine("--kill-workers needs a number, got: $KILL_WORKER_COUNT")
    exit 64
}
if ($FAILOVER_COUNT -notmatch '^[0-9]+$') {
    [Console]::Error.WriteLine("--failover needs a number, got: $FAILOVER_COUNT")
    exit 64
}
if ($RELAY_PROFILE -ne '' -and $RELAY_PROFILE -cnotin @('clean', 'lan', 'wan', 'slow', 'flaky', 'blackhole', 'partition', 'stall', 'corrupt')) {
    [Console]::Error.WriteLine("--relay must be one of clean, lan, wan, slow, flaky, blackhole, partition, stall, corrupt, got: $RELAY_PROFILE")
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
$PYTHON = if (Get-Command python3 -ErrorAction SilentlyContinue) { 'python3' } else { 'python' }
$BURN_MILLISECONDS = 25
$STEP_SECONDS = if ($env:STEP_SECONDS) { [int]$env:STEP_SECONDS } else { 60 }
$RUN_SECONDS = if ($env:RUN_SECONDS) { [int]$env:RUN_SECONDS } else { 300 }
$START_ATTEMPTS = 3
$MEMORY_BAND_PERCENT = if ($env:MEMORY_BAND_PERCENT) { [int]$env:MEMORY_BAND_PERCENT } else { 25 }
$MEMORY_SLACK_KIB = if ($env:MEMORY_SLACK_KIB) { [int]$env:MEMORY_SLACK_KIB } else { 8192 }
$jobs = [int]$JOB_COUNT
$kill_workers = [int]$KILL_WORKER_COUNT
$failovers = [int]$FAILOVER_COUNT
$WORKER_COUNT = [Math]::Max(3, $kill_workers + 1)
$WORK_DIRECTORY = Join-Path ([System.IO.Path]::GetTempPath()) ("jobq_once_" + [System.Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $WORK_DIRECTORY | Out-Null
$PROCESSES = [System.Collections.Generic.List[System.Diagnostics.Process]]::new()
$CLOCK = [System.Diagnostics.Stopwatch]::StartNew()

# kill every program that the script started and remove the work directory
function clean_up {
    foreach ($process in $PROCESSES) {
        if (-not $process.HasExited) { Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue }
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
    Write-Output "invariant,jobq,done once,FAILED,$text"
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
function wait_for_start([string]$file, [System.Diagnostics.Process]$process) {
    $deadline = [DateTime]::UtcNow.AddSeconds($STEP_SECONDS)
    while ([DateTime]::UtcNow -lt $deadline) {
        if ((Test-Path $file) -and (Get-Content $file -ErrorAction SilentlyContinue | Where-Object { $_ -match '^Started BrokerWorkers on ' })) { return $true }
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

# get free ports, the brokers need the same ports after a restart
function get_free_port {
    $listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
    $listener.Start()
    $port = $listener.LocalEndpoint.Port
    $listener.Stop()
    return $port
}
# the ports of one broker: clients, workers, statistics, state, control
function reserve_ports {
    $script:PORTS = @{ primary = @(1..5 | ForEach-Object { get_free_port }); backup = @(1..5 | ForEach-Object { get_free_port }) }
}

# the pair or the single broker, with its journal in the work directory
$PAIR = $failovers -gt 0
$BROKER_PROCESS = @{}
$BROKER_LOG = @{}
$BROKER_STARTS = @{ primary = 0; backup = 0 }

# start a broker of a role on its ports and wait until it listens, false when it ended before
function start_broker([string]$role) {
    $own_ports = $PORTS[$role]
    $other = if ($role -eq 'primary') { 'backup' } else { 'primary' }
    $BROKER_STARTS[$role] += 1
    $name = "$role-$($BROKER_STARTS[$role])"
    $arguments = @('--name', $role, '--seed', $SEED, '--journal', (Join-Path $WORK_DIRECTORY "$role.journal"),
        '--clients', "tcp://127.0.0.1:$($own_ports[0])", '--workers', "tcp://127.0.0.1:$($own_ports[1])",
        '--statistics', "tcp://127.0.0.1:$($own_ports[2])", '--control', "tcp://127.0.0.1:$($own_ports[4])")
    if ($PAIR) {
        $arguments += @("--$role", '--state', "tcp://127.0.0.1:$($own_ports[3])", '--peer', "tcp://127.0.0.1:$($PORTS[$other][3])")
    }
    $BROKER_PROCESS[$role] = start_program $BROKER $name $arguments
    $BROKER_LOG[$role] = Join-Path $WORK_DIRECTORY "$name.txt"
    return wait_for_start $BROKER_LOG[$role] $BROKER_PROCESS[$role]
}

# start a worker with a name and a seed
$WORKER_STARTS = 0
function start_worker {
    $script:WORKER_STARTS += 1
    $brokers = "tcp://127.0.0.1:$($PORTS['primary'][1])"
    if ($PAIR) { $brokers += ",tcp://127.0.0.1:$($PORTS['backup'][1])" }
    return start_program $WORKER "worker-$WORKER_STARTS" @('--service', 'burn', '--ms', "$BURN_MILLISECONDS", '--seed', "$([int]$SEED * 1000 + $WORKER_STARTS)",
        '--name', "once-$WORKER_STARTS", '--brokers', $brokers, '--control', 'tcp://127.0.0.1:*')
}

# start the brokers on free ports; a port that another program took between the reservation and the bind ends a
# broker, then the brokers start again on other ports, at most START_ATTEMPTS times, and a failure reports every attempt
$start_report = ''
$brokers_started = $false
for ($attempt = 1; $attempt -le $START_ATTEMPTS; $attempt++) {
    reserve_ports
    if ((start_broker 'primary') -and (-not $PAIR -or (start_broker 'backup'))) {
        $brokers_started = $true
        break
    }
    $start_report += "attempt $attempt on the ports $($PORTS['primary'] -join ' ') $($PORTS['backup'] -join ' ') did not start; "
    foreach ($process in @($BROKER_PROCESS.Values)) {
        if (-not $process.HasExited) { Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue }
    }
    Remove-Item -Force -ErrorAction SilentlyContinue (Join-Path $WORK_DIRECTORY 'primary.journal'), (Join-Path $WORK_DIRECTORY 'backup.journal')
}
if (-not $brokers_started) { fail "the brokers did not start after $START_ATTEMPTS attempts: $start_report" }
if ($start_report) { Write-Output "the brokers started after a retry: $start_report" }
if ($PAIR) {
    # the pair must have seen each other, a backup that never heard the primary does not take over
    if (-not (wait_for_line $BROKER_LOG['primary'] '^primary: ACTIVE')) { fail 'the primary did not become ACTIVE' }
    if (-not (wait_for_line $BROKER_LOG['backup'] '^backup: PASSIVE')) { fail 'the backup did not become PASSIVE' }
}
$WORKER_PROCESSES = @()
for ($index = 0; $index -lt $WORKER_COUNT; $index++) { $WORKER_PROCESSES += start_worker }

# the client reaches the brokers directly or through the hostile relay of its profile
$targets = @($PORTS['primary'][0])
if ($PAIR) { $targets += $PORTS['backup'][0] }
$client_brokers = @()
$relay_index = 0
foreach ($port in $targets) {
    if ($RELAY_PROFILE) {
        $relay_index += 1
        $null = start_program $PYTHON "relay-$relay_index" @((Join-Path $SOURCE_DIRECTORY 'tools/hostile_relay.py'), '--target', "127.0.0.1:$port", '--listen', '127.0.0.1:0', '--profile', $RELAY_PROFILE, '--seed', $SEED)
        $client_brokers += get_endpoint "relay-$relay_index" 'HostileRelay'
    } else {
        $client_brokers += "tcp://127.0.0.1:$port"
    }
}
$CLIENT_PROCESS = start_program $CLIENT 'client' @('--brokers', ($client_brokers -join ','), '--seed', $SEED, '--timeout', '240000', 'submit-batch', 'burn', "$jobs")

# the events of the run at random times of the seed, within the expected time of the batch
$random = [System.Random]::new([int]$SEED)
$span_milliseconds = [int]($jobs * $BURN_MILLISECONDS / $WORKER_COUNT * 6 / 10 + 600)
$events = @()
for ($index = 0; $index -lt $kill_workers; $index++) { $events += [pscustomobject]@{ time = 300 + $random.Next($span_milliseconds); kind = 'worker' } }
for ($index = 0; $index -lt $failovers; $index++) { $events += [pscustomobject]@{ time = 300 + $random.Next($span_milliseconds); kind = 'failover' } }
if ($RESTART_BROKER -eq 'true') { $events += [pscustomobject]@{ time = 300 + $random.Next($span_milliseconds); kind = 'restart' } }
$events = @($events | Sort-Object time)

# get the role that the clients talk to, the one whose log ends with ACTIVE
function get_active_role {
    foreach ($role in @('primary', 'backup')) {
        if (-not $BROKER_LOG.ContainsKey($role)) { continue }
        $last = Get-Content $BROKER_LOG[$role] -ErrorAction SilentlyContinue | Where-Object { $_ -match "^${role}: " } | Select-Object -Last 1
        if ($last -eq "${role}: ACTIVE") { return $role }
    }
    return 'primary'
}

# wait up to the step time until a broker has this many workers
function wait_for_workers([string]$endpoint, [int]$count) {
    $deadline = [DateTime]::UtcNow.AddSeconds($STEP_SECONDS)
    while ([DateTime]::UtcNow -lt $deadline) {
        if ((get_counter $endpoint 'workers') -ge $count) { return $true }
        Start-Sleep -Milliseconds 100
    }
    return $false
}

# kill the active broker and start it again on its ports with its journal
$broker_kills = 0
function kill_active_broker {
    $role = get_active_role
    Stop-Process -Id $BROKER_PROCESS[$role].Id -Force
    $script:broker_kills += 1
    if ($PAIR) {
        $other = if ($role -eq 'primary') { 'backup' } else { 'primary' }
        if (-not (wait_for_line $BROKER_LOG[$other] "^${other}: ACTIVE")) { fail "the $other broker did not become ACTIVE after the kill of $role" }

        # a restarted broker is PRIMARY or BACKUP until it hears its peer and takes workers in that time,
        # so it starts again when the workers have registered at the broker that is ACTIVE now
        if (-not (wait_for_workers "tcp://127.0.0.1:$($PORTS[$other][4])" $WORKER_COUNT)) { fail "the workers did not register at the $other broker" }
    }
    if (-not (start_broker $role)) { fail "the $role broker did not start again on its ports" }

    # a restarted broker that has not heard its peer never takes over, so the next kill waits until it is PASSIVE
    if ($PAIR) {
        if (-not (wait_for_line $BROKER_LOG[$role] "^${role}: PASSIVE")) { fail "the restarted $role broker did not hear its peer" }
    }
}

# kill a random worker and start another one in its place
$worker_kills = 0
function kill_random_worker {
    $victim = $random.Next($WORKER_PROCESSES.Count)
    Stop-Process -Id $WORKER_PROCESSES[$victim].Id -Force -ErrorAction SilentlyContinue
    $script:WORKER_PROCESSES[$victim] = start_worker
    $script:worker_kills += 1
}

# run the events while the client works, sample the resident memory once a second
$MEMORY_FIRST = @{}
$MEMORY_LAST = @{}
$MEMORY_SAMPLES = @{}
function sample_memory {
    $sampled = @($CLIENT_PROCESS) + @($BROKER_PROCESS.Values) + @($WORKER_PROCESSES)
    foreach ($process in $sampled) {
        if ($process.HasExited) { continue }
        $process.Refresh()
        $memory = [long]($process.WorkingSet64 / 1024)
        $key = $process.Id
        $count = 1 + $(if ($MEMORY_SAMPLES.ContainsKey($key)) { $MEMORY_SAMPLES[$key] } else { 0 })
        $MEMORY_SAMPLES[$key] = $count
        if ($count -eq 2) { $MEMORY_FIRST[$key] = $memory }
        $MEMORY_LAST[$key] = $memory
    }
}
$event_index = 0
$last_sample_second = -1
$deadline = [DateTime]::UtcNow.AddSeconds($RUN_SECONDS)
while (-not $CLIENT_PROCESS.HasExited) {
    if ([DateTime]::UtcNow -ge $deadline) { fail "the client did not end within $RUN_SECONDS s" }
    if ($event_index -lt $events.Count -and $CLOCK.ElapsedMilliseconds -ge $events[$event_index].time) {
        $kind = $events[$event_index].kind
        $event_index += 1
        if ($kind -eq 'worker') { kill_random_worker } else { kill_active_broker }
    }
    $second = [int][Math]::Floor($CLOCK.Elapsed.TotalSeconds)
    if ($second -ne $last_sample_second) {
        $last_sample_second = $second
        sample_memory
    }
    Start-Sleep -Milliseconds 50
}
$CLIENT_PROCESS.WaitForExit()
$client_status = $CLIENT_PROCESS.ExitCode

# the client summary tells how every job ended
$summary = Get-Content (Join-Path $WORK_DIRECTORY 'client.txt') | Where-Object { $_ -match '^summary ' } | Select-Object -First 1
if (-not $summary) { fail "the client printed no summary, exit code $client_status" }
function get_summary_value([string]$name) {
    if ($summary -match " $name=([0-9]+)") { return [int]$Matches[1] }
    return -1
}
$done_count = get_summary_value 'done'
$failed_count = get_summary_value 'failed'
$wrong_count = get_summary_value 'wrong'
$duplicate_count = get_summary_value 'duplicates'
$resubmitted_count = get_summary_value 'resubmitted'
$failover_count = get_summary_value 'failovers'
Write-Output $summary
Write-Output "events: $worker_kills workers killed, $broker_kills brokers killed, $event_index of $($events.Count) events before the end of the batch"

# every job ends once at the client, with a result that matches its payload, and none is lost
$relay_text = if ($RELAY_PROFILE) { $RELAY_PROFILE } else { 'none' }
$detail = "$done_count done of $jobs, $wrong_count wrong, $duplicate_count duplicate answers dropped by the client, $resubmitted_count resubmitted, $failover_count client failovers, $worker_kills workers killed, $broker_kills brokers killed, relay=$relay_text"
$status = 0
if ($client_status -eq 0 -and $done_count -eq $jobs -and $wrong_count -eq 0) {
    Write-Output "invariant,jobq,done once,ok,$detail"
} else {
    Write-Output "invariant,jobq,done once,FAILED,$detail"
    $status = 1
}
if (($done_count + $failed_count) -eq $jobs -and $failed_count -eq 0) {
    Write-Output "invariant,jobq,none lost,ok,$jobs submitted and $done_count done, $failed_count failed"
} else {
    Write-Output "invariant,jobq,none lost,FAILED,$jobs submitted, $done_count done, $failed_count failed"
    $status = 1
}

# the resident memory of every process with enough samples stays within its band over the run
$memory_status = 'ok'
$memory_detail = 'no process with three samples'
$checked_count = 0
foreach ($key in $MEMORY_FIRST.Keys) {
    if ($MEMORY_SAMPLES[$key] -lt 3) { continue }
    $checked_count += 1
    $allowed = [long]($MEMORY_FIRST[$key] * (100 + $MEMORY_BAND_PERCENT) / 100 + $MEMORY_SLACK_KIB)
    if ($MEMORY_LAST[$key] -gt $allowed) {
        $memory_status = 'FAILED'
        $memory_detail = "process $key grew from $($MEMORY_FIRST[$key]) KiB to $($MEMORY_LAST[$key]) KiB, allowed $allowed KiB"
        break
    }
    $memory_detail = "$checked_count processes within $MEMORY_BAND_PERCENT percent and $MEMORY_SLACK_KIB KiB of their second sample"
}
Write-Output "invariant,jobq,memory flat,$memory_status,$memory_detail"
if ($memory_status -ne 'ok') { $status = 1 }
clean_up
exit $status
