#
# jobq_load_test.ps1
#
# Load driver of the job broker for tools/run_load_test.sh, with real processes on 127.0.0.1.
#
# The PowerShell twin of tests/e2e/jobq_load_test.sh for Windows, with the same options and the same output lines.
# It runs a broker, workers and clients at the size and prints the lines that tools/load_report.py reads:
# "measured,jobq,strategy=S;workers=W;skew=K[;capacity=C],throughput|wait_p50|wait_p99,VALUE,UNIT" per case, the invariant
# "invariant,jobq,jobs done,ok|FAILED,DETAIL", and with --large-result the resident memory of the client and the worker,
# sampled by the script from the working set of the process ("measured,jobq,process=client,rss_peak,VALUE,KiB").
# The soak size also prints "invariant,jobq,memory flat,ok|FAILED,DETAIL" from those samples.
# tools/run_load_test.sh jobq runs this script in place of a load program and passes its options on.
# Every wait has a deadline, the processes are stopped with Stop-Process -Force and the script ends them on exit.
# It needs PowerShell 7 (pwsh), the Windows PowerShell 5.1 of the system is too old.
#
# usage: tests/e2e/jobq_load_test.ps1 [build directory] [--size SIZE] [--seed N] [--strategy STRATEGY] [--workers LIST] [--skew N] [--capacity N] [--large-result SIZE]
#

#Requires -Version 7.0

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# settings with overridable defaults
$SOURCE_DIRECTORY = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$BUILD_DIRECTORY = if ($env:BUILD_DIRECTORY) { $env:BUILD_DIRECTORY } else { Join-Path $SOURCE_DIRECTORY 'build' }
$SIZE = 'smoke'
$SEED = '1'
$STRATEGY = 'LEAST_RECENTLY_USED'
$WORKER_COUNTS = '4'
$SKEW = '1'
$CAPACITY = '1'
$LARGE_RESULT = ''

# print the usage text
function print_usage {
    Write-Output 'tests/e2e/jobq_load_test.ps1 [build directory] [--size SIZE] [--seed N] [--strategy STRATEGY] [--workers LIST] [--skew N] [--capacity N] [--large-result SIZE]'
    Write-Output "  build directory  CMake build directory with the jobq programs (default $BUILD_DIRECTORY)"
    Write-Output '  --size SIZE      size of the run: smoke, full or soak (default smoke)'
    Write-Output '  --seed N         seed of the clients and the selection (default 1)'
    Write-Output '  --strategy STRATEGY worker selection, or all for every strategy (default LEAST_RECENTLY_USED)'
    Write-Output '  --workers LIST   worker counts, comma-separated (default 4)'
    Write-Output '  --skew N         busy time of a slow job as a multiple of a normal one (default 1)'
    Write-Output '  --capacity N     jobs that every worker runs at once, its credit (1 to 64, default 1)'
    Write-Output '  --large-result SIZE size of a render result with K, M or G, none by default'
}

# parse the arguments
$index = 0
while ($index -lt $args.Count) {
    $argument = [string]$args[$index]
    switch -CaseSensitive ($argument) {
        '--size' {
            if ($index + 1 -ge $args.Count) {
                [Console]::Error.WriteLine('--size needs a value')
                print_usage
                exit 64
            }
            $SIZE = [string]$args[$index + 1]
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
        '--strategy' {
            if ($index + 1 -ge $args.Count) {
                [Console]::Error.WriteLine('--strategy needs a value')
                print_usage
                exit 64
            }
            $STRATEGY = [string]$args[$index + 1]
            $index += 2
        }
        '--workers' {
            if ($index + 1 -ge $args.Count) {
                [Console]::Error.WriteLine('--workers needs a value')
                print_usage
                exit 64
            }
            $WORKER_COUNTS = [string]$args[$index + 1]
            $index += 2
        }
        '--skew' {
            if ($index + 1 -ge $args.Count) {
                [Console]::Error.WriteLine('--skew needs a value')
                print_usage
                exit 64
            }
            $SKEW = [string]$args[$index + 1]
            $index += 2
        }
        '--capacity' {
            if ($index + 1 -ge $args.Count) {
                [Console]::Error.WriteLine('--capacity needs a value')
                print_usage
                exit 64
            }
            $CAPACITY = [string]$args[$index + 1]
            $index += 2
        }
        '--large-result' {
            if ($index + 1 -ge $args.Count) {
                [Console]::Error.WriteLine('--large-result needs a value')
                print_usage
                exit 64
            }
            $LARGE_RESULT = [string]$args[$index + 1]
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
if ($SIZE -cnotin @('smoke', 'full', 'soak')) {
    [Console]::Error.WriteLine("--size must be one of smoke, full, soak, got: $SIZE")
    exit 64
}
if ($SEED -notmatch '^[0-9]+$') {
    [Console]::Error.WriteLine("--seed needs a number, got: $SEED")
    exit 64
}
if ($STRATEGY -cnotin @('ROUND_ROBIN', 'LEAST_RECENTLY_USED', 'LEAST_LOADED', 'POWER_OF_TWO_CHOICES', 'STICKY_KEY', 'all')) {
    [Console]::Error.WriteLine("--strategy must be one of ROUND_ROBIN, LEAST_RECENTLY_USED, LEAST_LOADED, POWER_OF_TWO_CHOICES, STICKY_KEY, all, got: $STRATEGY")
    exit 64
}
if ($WORKER_COUNTS -notmatch '^[0-9]+(,[0-9]+)*$') {
    [Console]::Error.WriteLine("--workers needs numbers separated by commas, got: $WORKER_COUNTS")
    exit 64
}
if ($SKEW -notmatch '^[0-9]+$') {
    [Console]::Error.WriteLine("--skew needs a number, got: $SKEW")
    exit 64
}
if ($CAPACITY -notmatch '^[0-9]+$' -or [int]$CAPACITY -lt 1 -or [int]$CAPACITY -gt 64) {
    [Console]::Error.WriteLine("--capacity needs a number from 1 to 64, got: $CAPACITY")
    exit 64
}
if ($LARGE_RESULT -ne '' -and $LARGE_RESULT -cnotmatch '^[0-9]+[KMG]?$') {
    [Console]::Error.WriteLine("--large-result needs a size such as 200M, got: $LARGE_RESULT")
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
foreach ($program in @($BROKER, $WORKER, $CLIENT)) {
    if (-not (Test-Path -PathType Leaf $program)) {
        [Console]::Error.WriteLine("$program is not built")
        exit 66
    }
}
$BURN_MILLISECONDS = 20
$CLIENT_COUNT = 4
$STEP_SECONDS = if ($env:STEP_SECONDS) { [int]$env:STEP_SECONDS } else { 60 }
$SOAK_SECONDS = if ($env:SOAK_SECONDS) { [int]$env:SOAK_SECONDS } else { 600 }
$SOAK_BAND_PERCENT = if ($env:SOAK_BAND_PERCENT) { [int]$env:SOAK_BAND_PERCENT } else { 25 }
$JOBS_PER_CASE = switch ($SIZE) { 'smoke' { 400 } 'full' { 4000 } default { 1000 } }

# a client waits for a job as long as the slow worker would need for every job of a case, and a case for its clients,
# so that a strategy that queues jobs behind the slow worker shows in the wait and not in failed jobs
$CLIENT_TIMEOUT_MSEC = [Math]::Max(240000, [long]$JOBS_PER_CASE * $BURN_MILLISECONDS * [int]$SKEW + 60000)
$CASE_SECONDS = if ($env:CASE_SECONDS) { [int]$env:CASE_SECONDS } else { 600 }
$CASE_SECONDS = [Math]::Max($CASE_SECONDS, [int]($CLIENT_TIMEOUT_MSEC / 1000) + 60)
$WORK_DIRECTORY = Join-Path ([System.IO.Path]::GetTempPath()) ("jobq_load_" + [System.Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $WORK_DIRECTORY | Out-Null
$PROCESSES = [System.Collections.Generic.List[System.Diagnostics.Process]]::new()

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

# get the resident memory or its peak of a process in KiB, zero when it is gone
function get_memory($process, [bool]$peak) {
    if ($process.HasExited) { return 0 }
    $process.Refresh()
    if ($peak) { return [long]($process.PeakWorkingSet64 / 1024) }
    return [long]($process.WorkingSet64 / 1024)
}

# get the number after "name=" in a summary line
function get_summary_value([string]$summary, [string]$name) {
    if ($summary -match " $name=([0-9]+)") { return [int]$Matches[1] }
    return 0
}

# the totals of the whole run for the invariant
$total_submitted = 0
$total_done = 0
$total_failed = 0
$total_wrong = 0
$problems = ''

# start a broker with a strategy and the workers of a case, the endpoint of the clients and the processes are in $STACK
function start_stack([string]$strategy, [int]$worker_count, [int]$skew_factor, [string]$service, [string[]]$extra_options, [string]$label) {
    $broker_process = start_program $BROKER "$label-broker" @('--seed', $SEED, '--strategy', $strategy, '--clients', 'tcp://127.0.0.1:*', '--workers', 'tcp://127.0.0.1:*', '--statistics', 'tcp://127.0.0.1:*', '--control', 'tcp://127.0.0.1:*')
    $line = wait_for_line (Join-Path $WORK_DIRECTORY "$label-broker.txt") '^Started Broker on tcp://127\.0\.0\.1:[0-9]+$'
    if (-not $line) { return $null }
    $client_endpoint = $line.Substring($line.LastIndexOf(' on ') + 4).Trim()
    $line = wait_for_line (Join-Path $WORK_DIRECTORY "$label-broker.txt") '^Started BrokerWorkers on tcp://127\.0\.0\.1:[0-9]+$'
    if (-not $line) { return $null }
    $worker_endpoint = $line.Substring($line.LastIndexOf(' on ') + 4).Trim()
    $workers = @()
    for ($index = 1; $index -le $worker_count; $index++) {
        $busy = $BURN_MILLISECONDS
        if ($index -eq $worker_count -and $worker_count -gt 1) { $busy = $BURN_MILLISECONDS * $skew_factor }
        $arguments = @('--service', $service, '--ms', "$busy", '--seed', "$([int]$SEED * 100 + $index)", '--name', "load-$index", '--capacity', $CAPACITY, '--brokers', $worker_endpoint, '--control', 'tcp://127.0.0.1:*') + $extra_options
        $workers += start_program $WORKER "$label-worker-$index" $arguments
    }
    return [pscustomobject]@{ broker = $broker_process; workers = $workers; endpoint = $client_endpoint }
}

# stop the programs of a case
function stop_stack($stack) {
    foreach ($process in @($stack.broker) + @($stack.workers)) {
        if (-not $process.HasExited) { Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue }
    }
}

# run the clients of a case in parallel, each with its own seed so that the job ids differ, and add up their summaries
function run_clients($stack, [string]$label, [int]$job_count, [int]$round) {
    $per_client = [int][Math]::Floor($job_count / $CLIENT_COUNT)
    $clock = [System.Diagnostics.Stopwatch]::StartNew()
    $clients = @()
    for ($index = 1; $index -le $CLIENT_COUNT; $index++) {
        $clients += start_program $CLIENT "$label-client-$index" @('--brokers', $stack.endpoint, '--name', "load-$index", '--seed', "$([long]$SEED * 100000 + $round * 100 + $index)", '--timeout', "$CLIENT_TIMEOUT_MSEC", 'submit-batch', 'burn', "$per_client")
    }
    $deadline = [DateTime]::UtcNow.AddSeconds($CASE_SECONDS)
    foreach ($client_process in $clients) {
        while (-not $client_process.HasExited) {
            if ([DateTime]::UtcNow -ge $deadline) { Stop-Process -Id $client_process.Id -Force -ErrorAction SilentlyContinue }
            Start-Sleep -Milliseconds 50
        }
    }
    $result = @{ elapsed = $clock.ElapsedMilliseconds; done = 0; failed = 0; wrong = 0; p50 = 0; p99 = 0; submitted = $per_client * $CLIENT_COUNT }
    for ($index = 1; $index -le $CLIENT_COUNT; $index++) {
        $summary = Get-Content (Join-Path $WORK_DIRECTORY "$label-client-$index.txt") | Where-Object { $_ -match '^summary ' } | Select-Object -First 1
        if (-not $summary) {
            $result.failed += $per_client
            continue
        }
        $result.done += get_summary_value $summary 'done'
        $result.failed += get_summary_value $summary 'failed'
        $result.wrong += get_summary_value $summary 'wrong'
        $result.p50 = [Math]::Max($result.p50, (get_summary_value $summary 'p50_ms'))
        $result.p99 = [Math]::Max($result.p99, (get_summary_value $summary 'p99_ms'))
    }
    $script:total_submitted += $result.submitted
    $script:total_done += $result.done
    $script:total_failed += $result.failed
    $script:total_wrong += $result.wrong
    return $result
}

# one case: a broker with a strategy and workers, the clients and the three measured lines
function run_case([string]$strategy, [int]$worker_count) {
    $label = "$strategy-$worker_count"
    $stack = start_stack $strategy $worker_count ([int]$SKEW) 'burn' @() $label
    if (-not $stack) {
        $script:problems += "the stack of $label did not start; "
        return
    }
    $result = run_clients $stack $label $JOBS_PER_CASE 0
    stop_stack $stack
    $case_text = "strategy=$strategy;workers=$worker_count;skew=$SKEW"
    if ([int]$CAPACITY -ne 1) { $case_text += ";capacity=$CAPACITY" }
    $throughput = if ($result.elapsed -gt 0) { [Math]::Round($result.done * 1000 / $result.elapsed, 1).ToString([System.Globalization.CultureInfo]::InvariantCulture) } else { '0' }
    Write-Output "measured,jobq,$case_text,throughput,$throughput,jobs/s"
    Write-Output "measured,jobq,$case_text,wait_p50,$($result.p50),ms"
    Write-Output "measured,jobq,$case_text,wait_p99,$($result.p99),ms"
    if ($result.done -ne $result.submitted -or $result.failed -ne 0 -or $result.wrong -ne 0) {
        $script:problems += "${label}: $($result.done) of $($result.submitted) done, $($result.failed) failed, $($result.wrong) wrong; "
    }
}

# large results: the client streams a rendered result to a file, the resident memory of the client and the worker is the measure
function run_large_result {
    $unit = $LARGE_RESULT.Substring($LARGE_RESULT.Length - 1)
    $digits = if ($unit -match '[KMG]') { $LARGE_RESULT.Substring(0, $LARGE_RESULT.Length - 1) } else { $LARGE_RESULT }
    $bytes = [long]$digits * $(switch ($unit) { 'K' { 1KB } 'M' { 1MB } 'G' { 1GB } default { 1 } })
    $stack = start_stack 'LEAST_RECENTLY_USED' 1 1 'render' @('--result-size', "$bytes") 'large'
    if (-not $stack) {
        $script:problems += 'the stack of the large result did not start; '
        return
    }
    $input_path = Join-Path $WORK_DIRECTORY 'render-input.txt'
    $output_path = Join-Path $WORK_DIRECTORY 'render-output.bin'
    Set-Content -Path $input_path -Value 'payload'
    $client_process = start_program $CLIENT 'large-client' @('--brokers', $stack.endpoint, '--name', 'large', '--seed', "$([long]$SEED * 100000 + 99999)", '--timeout', '240000', '--output', $output_path, 'submit', 'render', $input_path)
    $client_peak = 0
    $worker_peak = 0
    $deadline = [DateTime]::UtcNow.AddSeconds($CASE_SECONDS)
    while (-not $client_process.HasExited) {
        if ([DateTime]::UtcNow -ge $deadline) { Stop-Process -Id $client_process.Id -Force -ErrorAction SilentlyContinue }
        $client_peak = [Math]::Max($client_peak, (get_memory $client_process $true))
        $worker_peak = [Math]::Max($worker_peak, (get_memory $stack.workers[0] $true))
        Start-Sleep -Milliseconds 50
    }
    $client_process.WaitForExit()
    stop_stack $stack
    $written = if (Test-Path $output_path) { (Get-Item $output_path).Length } else { 0 }
    $script:total_submitted += 1
    if ($client_process.ExitCode -eq 0 -and $written -eq $bytes) {
        $script:total_done += 1
    } else {
        $script:total_failed += 1
        $script:problems += "the result of $bytes bytes arrived as $written bytes, exit code $($client_process.ExitCode); "
    }
    Write-Output "measured,jobq,process=client,rss_peak,$client_peak,KiB"
    Write-Output "measured,jobq,process=worker,rss_peak,$worker_peak,KiB"
}

# soak: one broker and workers for SOAK_SECONDS, batches of clients one after another, the memory of the broker and
# the workers is sampled after every round and must stay within its band after the warm-up
function run_soak {
    $strategy = if ($STRATEGY -eq 'all') { 'LEAST_RECENTLY_USED' } else { $STRATEGY }
    $worker_count = [int]($WORKER_COUNTS -split ',')[0]
    $stack = start_stack $strategy $worker_count ([int]$SKEW) 'burn' @() 'soak'
    if (-not $stack) {
        $script:problems += 'the stack of the soak did not start; '
        return
    }

    # the broker keeps the last 10000 finished jobs against duplicates, so its memory grows until that many are done
    # and is flat after it: the warm-up ends then or after half of the soak time
    $warmup_jobs = 12000
    $warmup_seconds = [int][Math]::Floor($SOAK_SECONDS / 2)
    $clock = [System.Diagnostics.Stopwatch]::StartNew()
    $processes = @($stack.broker) + @($stack.workers)
    $names = @('broker') + @(1..$worker_count)
    $first_memory = @{}
    $last_memory = @{}
    $round = 0
    while ($clock.Elapsed.TotalSeconds -lt $SOAK_SECONDS) {
        $round += 1
        $result = run_clients $stack 'soak' $JOBS_PER_CASE $round
        if ($result.done -ne $result.submitted -or $result.failed -ne 0 -or $result.wrong -ne 0) {
            $script:problems += "soak round ${round}: $($result.done) of $($result.submitted) done, $($result.failed) failed, $($result.wrong) wrong; "
            break
        }
        for ($index = 0; $index -lt $processes.Count; $index++) {
            $value = get_memory $processes[$index] $false
            if ($value -eq 0) { continue }
            if (-not $first_memory.ContainsKey($index) -and ($total_done -ge $warmup_jobs -or $clock.Elapsed.TotalSeconds -ge $warmup_seconds)) { $first_memory[$index] = $value }
            $last_memory[$index] = $value
        }
    }
    $peak_broker = get_memory $stack.broker $true
    stop_stack $stack
    Write-Output "measured,jobq,size=soak,rounds,$round,rounds"
    Write-Output "measured,jobq,process=broker,rss_peak,$peak_broker,KiB"
    $memory_status = 'ok'
    $memory_detail = "no sample after the warm-up of $warmup_jobs jobs or $warmup_seconds s"
    foreach ($index in ($first_memory.Keys | Sort-Object)) {
        $allowed = [long]($first_memory[$index] * (100 + $SOAK_BAND_PERCENT) / 100)
        $memory_detail = $(if ($index -eq 0) { '' } else { "$memory_detail; " }) + "$($names[$index]) $($first_memory[$index]) KiB after the warm-up and $($last_memory[$index]) KiB at the end of $round rounds, allowed $allowed KiB"
        if ($last_memory[$index] -gt $allowed) {
            $memory_status = 'FAILED'
            $script:problems += "the memory of $($names[$index]) grew; "
            break
        }
    }
    Write-Output "invariant,jobq,memory flat,$memory_status,$memory_detail"
}

# run the cases of the size
if ($SIZE -eq 'soak') {
    run_soak
} else {
    $strategies = if ($STRATEGY -eq 'all') { @('ROUND_ROBIN', 'LEAST_RECENTLY_USED', 'LEAST_LOADED', 'POWER_OF_TWO_CHOICES', 'STICKY_KEY') } else { @($STRATEGY) }
    foreach ($strategy in $strategies) {
        foreach ($worker_count in ($WORKER_COUNTS -split ',')) {
            if ([int]$worker_count -lt 1) { continue }
            run_case $strategy ([int]$worker_count)
        }
    }
}
if ($LARGE_RESULT) { run_large_result }

# every job of the run ended once with the right result
$detail = "$total_done of $total_submitted jobs done, $total_failed failed, $total_wrong wrong"
$status = 1
if (-not $problems -and $total_done -eq $total_submitted -and $total_submitted -gt 0) {
    Write-Output "invariant,jobq,jobs done,ok,$detail"
    $status = 0
} else {
    Write-Output "invariant,jobq,jobs done,FAILED,$detail; $problems"
}
clean_up
exit $status
