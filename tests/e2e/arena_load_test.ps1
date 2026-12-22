#
# arena_load_test.ps1
#
# Load day of the arena with real processes on 127.0.0.1: a lobby, two room nodes and processes of bots.
#
# The PowerShell twin of tests/e2e/arena_load_test.sh for Windows, it builds nothing either, runs the same programs
# with the same keys and checks the same invariants: the tick p99 of the surviving node within --budget-ms, every
# player of the killed room node 2 re-placed by the lobby, no bot given up, kicked or refused, the memory of node 1
# flat after the re-placed players settled in, no seat left on node 1 after the bots ended and node 1 and the lobby
# ending with 0 after their stop.
# The lobby writes the ticket key of the lobby and both nodes, netcom_cli keygen the arena_room CURVE key pair of the
# nodes; the lobby runs without a key pair, because a room node reports to it over a plain DEALER.
# Windows has no ulimit and pwsh can not raise the limit of its own process elsewhere, so the script prints the limit
# that it finds; Windows runs 50 bots at most at every size, a larger --bots is cut to 50 with a line that says so.
# The lobby and the nodes end by themselves TIMEOUT_SECONDS after the run, every wait is bounded by TIMEOUT_SECONDS.
# With --relay PROFILE a quarter of the bots talks to the lobby through tools/hostile_relay.py with that profile (the room
# nodes check tickets, so the relay sits in front of the lobby, where the bots ask for their room).
# The script is the load driver of tools/run_load_test.ps1 arena as well, with the sizes smoke, full and soak of the
# shell script; an explicit option overrides the value of the size.
# The programs run inside the work directory. A run that fails keeps the work directory with the output of every
# program and the memory samples of node 1, KEEP_WORK_DIRECTORY keeps it after a run that passed as well.
# Every case runs before the exit code is set, 0 means that every invariant held.
# It needs PowerShell 7 (pwsh), the Windows PowerShell 5.1 of the system is too old.
#
# usage: tests/e2e/arena_load_test.ps1 [build directory] [--size SIZE] [--bots N] [--rooms N] [--seconds N]
#        [--budget-ms N] [--seed N] [--processes N] [--relay PROFILE]
#

#Requires -Version 7.0

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# settings with overridable defaults
$SOURCE_DIRECTORY = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$BUILD_DIRECTORY = if ($env:BUILD_DIRECTORY) { $env:BUILD_DIRECTORY } else { Join-Path $SOURCE_DIRECTORY 'build' }
$TIMEOUT_SECONDS = if ($env:TIMEOUT_SECONDS) { [int]$env:TIMEOUT_SECONDS } else { 120 }
$EXECUTABLE_SUFFIX = if ($IsWindows) { '.exe' } else { '' }
$WINDOWS_BOT_LIMIT = 50
$SIZES = @{
    'smoke' = @{ '--bots' = '32'; '--rooms' = '4'; '--seconds' = '36'; '--processes' = '2' }
    'full' = @{ '--bots' = '100'; '--rooms' = '4'; '--seconds' = '60'; '--processes' = '2' }
    'soak' = @{ '--bots' = '200'; '--rooms' = '4'; '--seconds' = '1800'; '--processes' = '2' }
}
$values = @{
    '--bots' = ''
    '--rooms' = ''
    '--seconds' = ''
    '--budget-ms' = '8'
    '--seed' = '1'
    '--processes' = ''
}
$SIZE = 'smoke'
$RELAY_PROFILE = ''

# print the usage text
function print_usage {
    Write-Output 'usage: tests/e2e/arena_load_test.ps1 [build directory] [--size SIZE] [--bots N] [--rooms N] [--seconds N]'
    Write-Output '       [--budget-ms N] [--seed N] [--processes N] [--relay PROFILE]'
    Write-Output "  build directory  CMake build directory with the arena programs (default $BUILD_DIRECTORY)"
    Write-Output "  --size SIZE      smoke (32 bots, 4 rooms, 36 s), full (100, 4, 60 s) or soak (200, 4, 1800 s) (default $SIZE)"
    Write-Output "  --bots N         bots of the run, at most $WINDOWS_BOT_LIMIT on Windows (default of the size)"
    Write-Output '  --rooms N        rooms that the lobby fills with the bots (default of the size)'
    Write-Output '  --seconds N      length of the run, room node 2 is killed halfway (default of the size)'
    Write-Output "  --budget-ms N    tick budget, a tick p99 above it fails the run (default $($values['--budget-ms']))"
    Write-Output "  --seed N         seed of the rooms and the bots (default $($values['--seed']))"
    Write-Output '  --processes N    netcom_arena_bots processes that share the bots (default of the size, 250 bots each at most)'
    Write-Output '  --relay PROFILE  profile of tools/hostile_relay.py for a quarter of the bots, such as wan (default none)'
    Write-Output "  TIMEOUT_SECONDS bounds every wait and ends the programs that long after the run (default $TIMEOUT_SECONDS)"
    Write-Output '  KEEP_WORK_DIRECTORY keeps the work directory with the logs after a run that passed, a failed run keeps it always'
}

# parse the arguments
$buildGiven = $false
$index = 0
while ($index -lt $args.Count) {
    $argument = [string]$args[$index]
    if ($argument -eq '--help') {
        print_usage
        exit 0
    }
    if ($values.ContainsKey($argument) -or $argument -eq '--relay' -or $argument -eq '--size') {
        if ($index + 1 -ge $args.Count) {
            [Console]::Error.WriteLine("$argument needs a value")
            print_usage
            exit 64
        }
        $value = [string]$args[$index + 1]
        if ($argument -eq '--relay') {
            $RELAY_PROFILE = $value
        } elseif ($argument -eq '--size') {
            $SIZE = $value
        } elseif ($value -notmatch '^[0-9]+$') {
            [Console]::Error.WriteLine("$argument needs a number, got: $value")
            exit 64
        } else {
            $values[$argument] = $value
        }
        $index += 2
        continue
    }
    if ($argument.StartsWith('-') -or $buildGiven) {
        [Console]::Error.WriteLine("unexpected argument: $argument")
        print_usage
        exit 64
    }
    $BUILD_DIRECTORY = $argument
    $buildGiven = $true
    $index += 1
}

if (-not $SIZES.ContainsKey($SIZE)) {
    [Console]::Error.WriteLine("unknown size: '$SIZE', expected smoke, full or soak")
    print_usage
    exit 64
}
$processGiven = $values['--processes'] -ne ''
foreach ($name in @($SIZES[$SIZE].Keys)) {
    if ($values[$name] -eq '') {
        $values[$name] = $SIZES[$SIZE][$name]
    }
}

$BOT_COUNT = [int]$values['--bots']
$ROOM_COUNT = [int]$values['--rooms']
$SECONDS_OF_RUN = [int]$values['--seconds']
$BUDGET_MSEC = [int]$values['--budget-ms']
$SEED = [int]$values['--seed']
$PROCESS_COUNT = [int]$values['--processes']
if ($IsWindows -and $BOT_COUNT -gt $WINDOWS_BOT_LIMIT) {
    Write-Output "windows runs at most $WINDOWS_BOT_LIMIT bots, --bots $BOT_COUNT is cut to $WINDOWS_BOT_LIMIT"
    $BOT_COUNT = $WINDOWS_BOT_LIMIT
}

# without --processes a process runs 250 bots at most, so 1000 bots run in 4 processes
$BOTS_PER_DEFAULT_PROCESS = 250
if (-not $processGiven) {
    $PROCESS_COUNT = [math]::Max($PROCESS_COUNT, [int][math]::Ceiling($BOT_COUNT / $BOTS_PER_DEFAULT_PROCESS))
}
if ($BOT_COUNT -lt $ROOM_COUNT -or $PROCESS_COUNT -lt 1 -or $PROCESS_COUNT -gt $BOT_COUNT) {
    [Console]::Error.WriteLine('--bots must be at least --rooms and --processes between 1 and --bots')
    exit 64
}
if ([math]::Ceiling($BOT_COUNT / $PROCESS_COUNT) -gt 500) {
    [Console]::Error.WriteLine('at most 500 bots fit into one process, raise --processes')
    exit 64
}
$BUILD_DIRECTORY = (Resolve-Path $BUILD_DIRECTORY).Path
$LOBBY = Join-Path $BUILD_DIRECTORY "netcom_arena_lobby$EXECUTABLE_SUFFIX"
$ROOM = Join-Path $BUILD_DIRECTORY "netcom_arena_room$EXECUTABLE_SUFFIX"
$BOTS = Join-Path $BUILD_DIRECTORY "netcom_arena_bots$EXECUTABLE_SUFFIX"
$CLI = Join-Path $BUILD_DIRECTORY "netcom_cli$EXECUTABLE_SUFFIX"
foreach ($program in @($LOBBY, $ROOM, $BOTS, $CLI)) {
    if (-not (Test-Path $program)) {
        [Console]::Error.WriteLine("$program is not built")
        exit 1
    }
}
$WORK_DIRECTORY = Join-Path ([System.IO.Path]::GetTempPath()) "netcom-arena-load-$PID"
New-Item -ItemType Directory -Path $WORK_DIRECTORY | Out-Null
$script:started = @()
$script:failedCount = 0
$script:runPassed = $false

# windows has no ulimit, elsewhere pwsh can not raise the soft limit of its own process and the programs inherit it
if ($IsWindows) {
    Write-Output 'ulimit -n: not applicable on Windows, the handle limit of a process is not a soft limit'
} else {
    $softLimit = (& sh -c 'ulimit -n') -join ''
    $hardLimit = (& sh -c 'ulimit -H -n') -join ''
    Write-Output "ulimit -n: soft limit $softLimit kept, hard limit $hardLimit, tests/e2e/arena_load_test.sh raises it"
}

# print an invariant line, the detail may contain commas
function invariant([string] $name, [bool] $passed, [string] $detail) {
    if ($passed) {
        Write-Output "invariant,arena,$name,ok,$detail"
    } else {
        Write-Output "invariant,arena,$name,FAILED,$detail"
        $script:failedCount += 1
    }
}

# start a program in the background with its output in files of the work directory
function start_program([string] $program, [string[]] $arguments, [string] $name) {
    $startArguments = @{
        FilePath = $program
        PassThru = $true
        NoNewWindow = $true
        WorkingDirectory = $WORK_DIRECTORY
        RedirectStandardOutput = Join-Path $WORK_DIRECTORY "$name.out"
        RedirectStandardError = Join-Path $WORK_DIRECTORY "$name.err"
    }
    if ($arguments.Count -gt 0) {
        $startArguments.ArgumentList = $arguments
    }
    $process = Start-Process @startArguments
    $null = $process.Handle
    $script:started += $process
    return $process
}

# wait until the output file of a program holds a line that matches the pattern and give the endpoint of that line
function wait_for_endpoint([string] $name, [string] $pattern) {
    $file = Join-Path $WORK_DIRECTORY "$name.out"
    for ($attempt = 0; $attempt -lt 150; $attempt += 1) {
        $matchedLine = Get-Content $file -ErrorAction SilentlyContinue | Where-Object { $_ -match $pattern } | Select-Object -First 1
        if ($matchedLine) {
            return ($matchedLine -replace '^Started [A-Za-z]+ on ', '')
        }
        Start-Sleep -Milliseconds 100
    }
    return $null
}

# run netcom_cli to its end and give its standard output
function run_cli([string[]] $arguments) {
    $output = & $CLI @arguments 2>$null
    return ($output -join "`n")
}

# stop a program through its control endpoint and wait for its end, a program that does not end in time is killed;
# give the exit code of the program, an abort before the stop included
function stop_program([System.Diagnostics.Process] $process, [string] $controlEndpoint, [string] $name) {
    $null = run_cli @('control', $controlEndpoint, 'stop')
    if (-not $process.WaitForExit($TIMEOUT_SECONDS * 1000)) {
        [Console]::Error.WriteLine("$name did not stop within $TIMEOUT_SECONDS s and is killed")
        Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
        $null = $process.WaitForExit($TIMEOUT_SECONDS * 1000)
    }
    if (-not $process.HasExited) {
        return -1
    }
    return $process.ExitCode
}

# get the value of a counter from the control statistics of a program, 0 when the program does not answer
function get_statistic([string] $controlEndpoint, [string] $counter) {
    $text = run_cli @('control', $controlEndpoint, 'statistics', '--timeout', '1000')
    $line = $text -split "`n" | Where-Object { $_ -match "^$counter\s+[0-9]+" } | Select-Object -First 1
    if ($line) {
        return [int64](($line -split '\s+')[1])
    }
    return [int64]0
}

try {
    # the ticket key that the lobby and the nodes share, written by the lobby and never printed
    $ticketKey = Join-Path $WORK_DIRECTORY 'ticket.key'
    $ticketOutput = & $LOBBY '--generate-ticket-key' $ticketKey 2>&1
    if ($LASTEXITCODE -ne 0) {
        [Console]::Error.WriteLine("the lobby could not write the ticket key: $($ticketOutput -join ' ')")
        exit 1
    }

    # the CURVE key pair of the room nodes, the bots get its public key from the lobby
    $keyDirectory = Join-Path $WORK_DIRECTORY 'keys'
    New-Item -ItemType Directory -Path $keyDirectory | Out-Null
    $keygenOutput = & $CLI 'keygen' '--directory' $keyDirectory '--name' 'arena_room' 2>&1
    if ($LASTEXITCODE -ne 0) {
        [Console]::Error.WriteLine("netcom_cli could not write the key pair of the room nodes: $($keygenOutput -join ' ')")
        exit 1
    }

    # a program that outlives a killed script ends by itself this long after the run
    $programSeconds = $SECONDS_OF_RUN + $TIMEOUT_SECONDS

    # the bots play a few seconds longer than the run, so the numbers at its end are read while every bot still plays
    $botSeconds = $SECONDS_OF_RUN + 5
    $roomSize = [math]::Min(64, [int][math]::Ceiling($BOT_COUNT / $ROOM_COUNT))
    $relayText = if ($RELAY_PROFILE) { $RELAY_PROFILE } else { 'none' }

    # the budget is the budget of an optimised build, the line names the build type of the programs
    $buildType = 'unknown'
    $cacheLine = Get-Content (Join-Path $BUILD_DIRECTORY 'CMakeCache.txt') -ErrorAction SilentlyContinue |
        Where-Object { $_ -match '^CMAKE_BUILD_TYPE:' } | Select-Object -First 1
    if ($cacheLine -and ($cacheLine -split '=', 2)[1]) { $buildType = ($cacheLine -split '=', 2)[1] }
    Write-Output "arena load: $BOT_COUNT bots in $PROCESS_COUNT processes, $ROOM_COUNT rooms of up to $roomSize, $SECONDS_OF_RUN s, seed $SEED, relay $relayText, build type $buildType"

    # the lobby
    $lobby = start_program $LOBBY @('--endpoint', 'tcp://127.0.0.1:*', '--spectator-endpoint', 'tcp://127.0.0.1:*',
        '--control', 'tcp://127.0.0.1:*', '--ticket-key', $ticketKey,
        '--room-size', "$roomSize", '--seed', "$SEED", '--seconds', "$programSeconds") 'lobby'
    $lobbyEndpoint = wait_for_endpoint 'lobby' '^Started Lobby on tcp://'
    $lobbyControl = wait_for_endpoint 'lobby' '^Started ControlServer on tcp://'
    if (-not $lobbyEndpoint -or -not $lobbyControl) {
        [Console]::Error.WriteLine('the lobby did not start')
        exit 1
    }

    # the room nodes
    $nodes = @{}
    $nodeControl = @{}
    foreach ($node in 1, 2) {
        $nodes[$node] = start_program $ROOM @('--node', "$node", '--lobby', $lobbyEndpoint, '--advertise', '127.0.0.1',
            '--ticket-key', $ticketKey, '--keys', $keyDirectory, '--room-size', "$roomSize", '--rooms', "$ROOM_COUNT",
            '--seed', "$($SEED + $node * 1000)", '--endpoint', 'tcp://127.0.0.1:*', '--snapshot-endpoint', 'tcp://127.0.0.1:*',
            '--spectator-endpoint', 'tcp://127.0.0.1:*', '--control', 'tcp://127.0.0.1:*',
            '--seconds', "$programSeconds") "node$node"
        $nodeControl[$node] = wait_for_endpoint "node$node" '^Started ControlServer on tcp://'
        if (-not $nodeControl[$node]) {
            [Console]::Error.WriteLine("room node $node did not start")
            exit 1
        }
    }

    # the lobby sees both nodes after their first reports
    $nodesSeen = $false
    for ($attempt = 0; $attempt -lt 100 -and -not $nodesSeen; $attempt += 1) {
        $nodesSeen = (get_statistic $lobbyControl 'nodes') -eq 2
        if (-not $nodesSeen) { Start-Sleep -Milliseconds 200 }
    }
    if (-not $nodesSeen) {
        [Console]::Error.WriteLine('the lobby did not see both room nodes')
        exit 1
    }

    # a quarter of the bots goes through the relay when a profile is given
    $relayBots = 0
    $relayEndpoint = ''
    if ($RELAY_PROFILE) {
        $python = if (Get-Command python3 -ErrorAction SilentlyContinue) { 'python3' } else { 'python' }
        $null = start_program $python @((Join-Path $SOURCE_DIRECTORY 'tools/hostile_relay.py'), '--target',
            ($lobbyEndpoint -replace '^tcp://', ''), '--listen', '127.0.0.1:0', '--profile', $RELAY_PROFILE,
            '--seed', "$SEED") 'relay'
        $relayEndpoint = wait_for_endpoint 'relay' '^Started HostileRelay on tcp://'
        if (-not $relayEndpoint) {
            [Console]::Error.WriteLine('the relay did not start')
            exit 1
        }
        $relayBots = [int][math]::Floor($BOT_COUNT / 4)
    }

    # split the other bots over the processes, each process names its bots from its own first index
    $directBots = $BOT_COUNT - $relayBots
    $botProcesses = @()
    $firstIndex = 0
    for ($process = 1; $process -le $PROCESS_COUNT; $process += 1) {
        $count = [int][math]::Floor($directBots / $PROCESS_COUNT) + $(if ($process -le $directBots % $PROCESS_COUNT) { 1 } else { 0 })
        $botProcesses += start_program $BOTS @('--lobby', $lobbyEndpoint, '--count', "$count", '--first-index', "$firstIndex",
            '--seed', "$SEED", '--seconds', "$botSeconds") "bots$process"
        $firstIndex += $count
    }
    if ($relayBots -gt 0) {
        $botProcesses += start_program $BOTS @('--lobby', $relayEndpoint, '--count', "$relayBots", '--first-index', "$firstIndex",
            '--seed', "$SEED", '--seconds', "$botSeconds") 'bots-relay'
    }
    $runStart = Get-Date

    # sample the resident memory of node 1 once a second into memory.csv; the reference is the first sample from the
    # node timeout after the kill on that grew at most SETTLE_PERCENT in SETTLE_SECONDS, so it follows the re-placed
    # players into the node however long they take, and it leaves at least CHECK_SECONDS of the run to check against
    # it; a node that did not settle by then, such as a small node on a slow runner that grows in steps of its
    # allocator, takes its sample of that last second
    $SETTLE_SECONDS = 3
    $SETTLE_PERCENT = 2
    $CHECK_SECONDS = 4
    $halfSecond = [int][math]::Floor($SECONDS_OF_RUN / 2)
    $firstReferenceSecond = $halfSecond + 3 + $SETTLE_SECONDS
    $lastReferenceSecond = $SECONDS_OF_RUN - $CHECK_SECONDS
    $memorySamples = @{}
    $memoryReference = 0
    $memoryReferenceSecond = 0
    $memoryLast = 0
    $killedPlayers = 0
    $bytesBefore = 0
    $playersBefore = 0
    $timeBefore = $runStart
    $memoryFile = Join-Path $WORK_DIRECTORY 'memory.csv'
    Set-Content -Path $memoryFile -Value 'second,resident_kib'
    for ($second = 1; $second -le $SECONDS_OF_RUN; $second += 1) {
        # sleep until the second of the run on the wall clock, so the work of the loop never stretches a long run past
        # the end of the bots
        $pause = $runStart.AddSeconds($second) - (Get-Date)
        if ($pause.TotalMilliseconds -gt 0) {
            Start-Sleep -Milliseconds ([int][math]::Ceiling($pause.TotalMilliseconds))
        }
        $nodes[1].Refresh()
        $memoryLast = [int64]($nodes[1].WorkingSet64 / 1024)
        $memorySamples[$second] = $memoryLast
        Add-Content -Path $memoryFile -Value "$second,$memoryLast"
        $earlierSecond = $second - $SETTLE_SECONDS
        if ($memoryReference -eq 0 -and $second -ge $firstReferenceSecond -and $second -le $lastReferenceSecond -and
            $memorySamples.ContainsKey($earlierSecond) -and
            $memoryLast * 100 -le $memorySamples[$earlierSecond] * (100 + $SETTLE_PERCENT)) {
            $memoryReference = $memoryLast
            $memoryReferenceSecond = $second
        }
        if ($second -eq $halfSecond) {
            $killedPlayers = get_statistic $nodeControl[2] 'players'
            $bytesBefore = get_statistic $nodeControl[1] 'snapshot_bytes'
            $playersBefore = get_statistic $nodeControl[1] 'players'
            $timeBefore = Get-Date
            Write-Output "halfway: killing room node 2 with $killedPlayers players"
            Stop-Process -Id $nodes[2].Id -Force -ErrorAction SilentlyContinue
        }
    }
    $timeAfter = Get-Date

    # a node that did not settle takes its sample of the last reference second, so the band still bounds its growth
    $memorySettled = $true
    if ($memoryReference -eq 0 -and $firstReferenceSecond -le $lastReferenceSecond -and
        $memorySamples.ContainsKey($lastReferenceSecond)) {
        $memoryReference = $memorySamples[$lastReferenceSecond]
        $memoryReferenceSecond = $lastReferenceSecond
        $memorySettled = $false
    }

    # the numbers of the surviving node 1 and of the lobby, read before anything is stopped
    $bytesAfter = get_statistic $nodeControl[1] 'snapshot_bytes'
    $playersAfter = get_statistic $nodeControl[1] 'players'
    $tickP50 = get_statistic $nodeControl[1] 'tick_time_p50_us'
    $tickP99 = get_statistic $nodeControl[1] 'tick_time_p99_us'
    $roomsAfter = get_statistic $nodeControl[1] 'rooms'
    $commandsDropped = get_statistic $nodeControl[1] 'commands_dropped'
    $sendsBlocked = get_statistic $nodeControl[1] 'sends_blocked'
    $deadNodes = get_statistic $lobbyControl 'dead_nodes'
    $replacedPlayers = get_statistic $lobbyControl 'replaced_players'

    # let the bots end by themselves, they stop at their --seconds
    foreach ($botProcess in $botProcesses) {
        $null = $botProcess.WaitForExit($TIMEOUT_SECONDS * 1000)
    }
    $playingCount = 0
    $gaveUpCount = 0
    $kickedCount = 0
    $refusedCount = 0
    $summaryCount = 0
    foreach ($file in Get-ChildItem $WORK_DIRECTORY -Filter 'bots*.out') {
        # the last line of a bots process is its summary: bots, playing, gave-up, kicked, refused and inputs
        $summary = Get-Content $file.FullName -ErrorAction SilentlyContinue | Where-Object { $_ -match '^bots: ' } | Select-Object -Last 1
        if ($summary -and $summary -match '^bots: [0-9]+ playing ([0-9]+) gave-up ([0-9]+) kicked ([0-9]+) refused ([0-9]+) ') {
            Write-Output "$($file.Name): $summary"
            $summaryCount += 1
            $playingCount += [int]$Matches[1]
            $gaveUpCount += [int]$Matches[2]
            $kickedCount += [int]$Matches[3]
            $refusedCount += [int]$Matches[4]
        }
    }
    $expectedSummaryCount = $botProcesses.Count

    # every bot left or ended, so node 1 frees every seat, a lost seat within the session expiry of the node
    $SEAT_WAIT_SECONDS = 40
    $seatedAfter = -1
    $seatWaitStart = Get-Date
    while (((Get-Date) - $seatWaitStart).TotalSeconds -lt $SEAT_WAIT_SECONDS) {
        $seatedAfter = get_statistic $nodeControl[1] 'players'
        if ($seatedAfter -eq 0) { break }
        Start-Sleep -Seconds 1
    }
    $seatWaitSeconds = [int]((Get-Date) - $seatWaitStart).TotalSeconds

    # stop node 1 and the lobby through their control endpoints, node 2 is dead already
    $nodeStatus = stop_program $nodes[1] $nodeControl[1] 'room node 1'
    $lobbyStatus = stop_program $lobby $lobbyControl 'the lobby'

    # the lobby logged every re-placed room, the players of the lines add up to the players of the dead node
    $replacedLogged = 0
    $lobbyLog = Get-Content (Join-Path $WORK_DIRECTORY 'lobby.err') -ErrorAction SilentlyContinue
    foreach ($line in $lobbyLog) {
        if ($line -match 're-placed ([0-9]+) players of room [0-9]+ on node [0-9]+ \(match state lost\)') {
            $replacedLogged += [int]$Matches[1]
        }
    }

    # invariants
    $budgetUs = $BUDGET_MSEC * 1000
    invariant 'tick budget' ($tickP99 -le $budgetUs) "p99 $tickP99 us of at most $budgetUs us"
    invariant 'players re-placed' ($replacedLogged -eq $killedPlayers -and $deadNodes -ge 1) `
        "$replacedLogged players in the lobby log, $killedPlayers on node 2, $deadNodes dead nodes, $replacedPlayers counted"
    # a bot that was kicked or refused stopped playing as well as one that gave up
    $botsDetail = "$gaveUpCount gave up, $kickedCount kicked, $refusedCount refused of $BOT_COUNT bots, $playingCount playing at the end, $summaryCount of $expectedSummaryCount summaries"
    invariant 'no bot gave up' ($gaveUpCount + $kickedCount + $refusedCount -eq 0 -and $summaryCount -eq $expectedSummaryCount) $botsDetail
    # the detail names a reference that is not a settled sample
    $allowedMemory = [int64][math]::Floor($memoryReference * 125 / 100)
    $settleDetail = if ($memorySettled) { '' } else { ", node 1 did not settle from second $firstReferenceSecond" }
    if ($firstReferenceSecond -gt $lastReferenceSecond) {
        invariant 'memory flat' $true 'not checked, the run is too short for a settled reference after the kill'
    } elseif ($memoryReference -eq 0) {
        invariant 'memory flat' $false "node 1 did not settle and has no sample at second $lastReferenceSecond, $memoryLast KiB at the end"
    } elseif ($memoryLast -le $allowedMemory) {
        invariant 'memory flat' $true "node 1 $memoryLast KiB of at most $allowedMemory KiB, reference $memoryReference KiB at second $memoryReferenceSecond$settleDetail"
    } else {
        invariant 'memory flat' $false "node 1 $memoryLast KiB, reference $memoryReference KiB at second $memoryReferenceSecond$settleDetail, at most $allowedMemory KiB"
    }
    if ($seatedAfter -eq 0) {
        invariant 'no ghost seat' $true "node 1 freed every seat $seatWaitSeconds s after the bots ended"
    } else {
        invariant 'no ghost seat' $false "node 1 still seats $seatedAfter players $seatWaitSeconds s after the bots ended"
    }
    if ($nodeStatus -eq 0 -and $lobbyStatus -eq 0) {
        invariant 'programs ended' $true 'room node 1 and the lobby ended with 0 after their stop'
    } else {
        invariant 'programs ended' $false "room node 1 ended with $nodeStatus, the lobby with $lobbyStatus"
    }

    # measured values: the case names the bots and the rooms of the run
    $caseName = "bots=$BOT_COUNT;rooms=$ROOM_COUNT"
    Write-Output "measured,arena,$caseName,tick_p50,$tickP50,us"
    Write-Output "measured,arena,$caseName,tick_p99,$tickP99,us"
    $seconds = ($timeAfter - $timeBefore).TotalSeconds
    $players = ($playersBefore + $playersAfter) / 2
    $bytesRate = if ($players -gt 0 -and $seconds -gt 0) { [math]::Round(($bytesAfter - $bytesBefore) / $seconds / $players) } else { 0 }
    Write-Output "measured,arena,$caseName,bytes_per_second_per_player,$bytesRate,bytes/s"
    Write-Output "node 1 at the end of the run: $roomsAfter rooms, $playersAfter players, $commandsDropped commands dropped, $sendsBlocked sends blocked"
    $script:runPassed = $script:failedCount -eq 0
} finally {
    foreach ($process in $script:started) {
        if (-not $process.HasExited) {
            Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
        }
    }

    # a run that passed removes its work directory, a failed one keeps it with the logs
    if ($env:KEEP_WORK_DIRECTORY -or -not $script:runPassed) {
        Write-Output "the logs are in $WORK_DIRECTORY"
    } else {
        Remove-Item -Recurse -Force $WORK_DIRECTORY -ErrorAction SilentlyContinue
    }
}

# every invariant must have held
if ($script:failedCount -ne 0) {
    exit 1
}
exit 0
