#
# ledger_day_test.ps1
#
# Fault day of the ledger: clients, transfers, hard kills, backup, restore and replay (L070).
#
# The PowerShell twin of tests/e2e/ledger_day_test.sh for Windows, it prints the same invariant lines.
# Two shards, the clearing service and the audit follower run; the clients open accounts and send transfers,
# cross-shard ones among them. The kill schedule of the seed kills servers and the clearing service with
# kill -9 (Stop-Process on Windows) and starts them again; a backup is taken while the transfers run.
# At the end the backup is restored to a second file with --replay of the audit store, as on a new host.
# The four invariant lines are identical in the .ps1 twin: "money conserved", "no transfer applied twice",
# "audit chain valid" and "no saga left open".
# Every program binds tcp://127.0.0.1:* at its first start and the script reads the bound endpoint from its "Started"
# line; a program that is started again after a kill binds the endpoint of its first start.
# It needs PowerShell 7 (pwsh), the Windows PowerShell 5.1 of the system is too old.
#
# usage: tests/e2e/ledger_day_test.ps1 [build directory] [--clients COUNT] [--transfers COUNT] [--kills COUNT] [--seed SEED] [--relay PROFILE]
#

#Requires -Version 7.0

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# settings with overridable defaults
$SOURCE_DIRECTORY = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$BUILD_DIRECTORY = if ($env:BUILD_DIRECTORY) { $env:BUILD_DIRECTORY } else { Join-Path $SOURCE_DIRECTORY 'build' }
$TIMEOUT_SECONDS = if ($env:TIMEOUT_SECONDS) { [int]$env:TIMEOUT_SECONDS } else { 120 }
$CLIENT_COUNT = if ($env:CLIENT_COUNT) { $env:CLIENT_COUNT } else { '4' }
$TRANSFER_COUNT = if ($env:TRANSFER_COUNT) { $env:TRANSFER_COUNT } else { '200' }
$KILL_COUNT = if ($env:KILL_COUNT) { $env:KILL_COUNT } else { '2' }
$SEED = if ($env:SEED) { $env:SEED } else { '42' }
$RELAY_PROFILE = if ($env:RELAY_PROFILE) { $env:RELAY_PROFILE } else { 'clean' }

# print the usage text
function print_usage {
    Write-Output 'usage: tests/e2e/ledger_day_test.ps1 [build directory] [--clients COUNT] [--transfers COUNT] [--kills COUNT] [--seed SEED] [--relay PROFILE]'
    Write-Output "  build directory  CMake build directory with the ledger programs (default $BUILD_DIRECTORY)"
    Write-Output "  --clients COUNT  client processes (default $CLIENT_COUNT)"
    Write-Output "  --transfers COUNT transfers of all clients together (default $TRANSFER_COUNT)"
    Write-Output "  --kills COUNT    hard kills of the schedule (default $KILL_COUNT)"
    Write-Output "  --seed SEED      seed of the accounts, amounts and kill schedule (default $SEED)"
    Write-Output "  --relay PROFILE  profile of tools/hostile_relay.py between clients and servers (default $RELAY_PROFILE)"
    Write-Output "  TIMEOUT_SECONDS stops a program after that time (default $TIMEOUT_SECONDS)"
}

# check the arguments
$index = 0
while ($index -lt $args.Count) {
    $argument = $args[$index]
    if ($argument -eq '--help') {
        print_usage
        exit 0
    }
    if ($argument -eq '--clients' -and $index + 1 -lt $args.Count) {
        $CLIENT_COUNT = $args[$index + 1]
        $index += 2
        continue
    }
    if ($argument -eq '--transfers' -and $index + 1 -lt $args.Count) {
        $TRANSFER_COUNT = $args[$index + 1]
        $index += 2
        continue
    }
    if ($argument -eq '--kills' -and $index + 1 -lt $args.Count) {
        $KILL_COUNT = $args[$index + 1]
        $index += 2
        continue
    }
    if ($argument -eq '--seed' -and $index + 1 -lt $args.Count) {
        $SEED = $args[$index + 1]
        $index += 2
        continue
    }
    if ($argument -eq '--relay' -and $index + 1 -lt $args.Count) {
        $RELAY_PROFILE = $args[$index + 1]
        $index += 2
        continue
    }
    if ($argument.StartsWith('-')) {
        [Console]::Error.WriteLine("unexpected argument: $argument")
        print_usage
        exit 64
    }
    $BUILD_DIRECTORY = $argument
    $index += 1
}
$BUILD_DIRECTORY = (Resolve-Path $BUILD_DIRECTORY).Path

$clientCount = [int]$CLIENT_COUNT
$transferCount = [int]$TRANSFER_COUNT
$killCount = [int]$KILL_COUNT
$seedNumber = [int]$SEED
$EXECUTABLE_SUFFIX = if ($IsWindows) { '.exe' } else { '' }
$SERVER = Join-Path $BUILD_DIRECTORY "netcom_ledger_server$EXECUTABLE_SUFFIX"
$CLIENT = Join-Path $BUILD_DIRECTORY "netcom_ledger_client$EXECUTABLE_SUFFIX"
$CLEARING = Join-Path $BUILD_DIRECTORY "netcom_ledger_clearing$EXECUTABLE_SUFFIX"
$AUDIT = Join-Path $BUILD_DIRECTORY "netcom_ledger_audit$EXECUTABLE_SUFFIX"
$ADMIN = Join-Path $BUILD_DIRECTORY "netcom_ledger_admin$EXECUTABLE_SUFFIX"
$CLI = Join-Path $BUILD_DIRECTORY "netcom_cli$EXECUTABLE_SUFFIX"
$RELAY = Join-Path $SOURCE_DIRECTORY 'tools/hostile_relay.py'
$ACCOUNT_COUNT = 8
$ACCOUNT_CANDIDATE_COUNT = 64
$OPENING_AMOUNT = 1000000
$HAND_RETRY_COUNT = 6
$FOLLOWER_WAIT_SECONDS = 60
$START_ATTEMPT_COUNT = 3
$STOP_WAIT_SECONDS = 10
foreach ($program in @($SERVER, $CLIENT, $CLEARING, $AUDIT, $ADMIN, $CLI)) {
    if (-not (Test-Path $program)) {
        [Console]::Error.WriteLine("$program is not built")
        exit 1
    }
}
$PYTHON = if (Get-Command python3 -ErrorAction SilentlyContinue) { 'python3' } elseif (Get-Command python -ErrorAction SilentlyContinue) { 'python' } else { $null }
if ($RELAY_PROFILE -ne 'clean' -and -not $PYTHON) {
    [Console]::Error.WriteLine('python3 is needed for tools/hostile_relay.py')
    exit 1
}
$WORK_DIRECTORY = Join-Path ([System.IO.Path]::GetTempPath()) "ledger-day-test-$PID"
New-Item -ItemType Directory -Path $WORK_DIRECTORY | Out-Null
$SAGA_LOG = Join-Path $WORK_DIRECTORY 'saga.journal'
$STORE = Join-Path $WORK_DIRECTORY 'audit.journal'

# count the cases
$passedCount = 0
$failedCount = 0
$startedProcesses = @()
$programNumber = 0
$startNumber = 0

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
    $script:startedProcesses += $process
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

# wait until the output file of a program holds a line that matches the pattern and expose the endpoint of that line
function wait_for_endpoint([string] $name, [string] $pattern) {
    $file = Join-Path $WORK_DIRECTORY "$name.out"
    for ($attempt = 0; $attempt -lt 200; $attempt += 1) {
        $matchedLine = Get-Content $file -ErrorAction SilentlyContinue | Where-Object { $_ -match $pattern } | Select-Object -First 1
        if ($matchedLine) {
            return ($matchedLine -replace '^Started [A-Za-z]+ on ', '')
        }
        Start-Sleep -Milliseconds 100
    }
    return $null
}

# run a program to its end, keep its output in the variable out and expose its exit code
function run_program([string] $program, [string[]] $arguments) {
    $script:programNumber += 1
    $process = start_program $program $arguments "run-$($script:programNumber)"
    $exitCode = wait_for_program $process
    $script:out = (Get-Content (Join-Path $WORK_DIRECTORY "run-$($script:programNumber).out") -Raw -ErrorAction SilentlyContinue)
    if ($null -eq $script:out) { $script:out = '' }
    return $exitCode
}

# stop a program the hard way and wait a bounded time for it
function kill_program($process) {
    if ($null -eq $process) {
        return
    }
    Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
    $null = $process.WaitForExit($STOP_WAIT_SECONDS * 1000)
}

# stop a program through its control endpoint, then by force after a bounded wait
function stop_program($process, [string] $control) {
    if ($null -eq $process) {
        return
    }
    if ($control) {
        $null = run_program $CLI @('control', $control, 'stop')
    }
    if (-not $process.WaitForExit($STOP_WAIT_SECONDS * 1000)) {
        kill_program $process
    }
}

# the endpoints of the programs, the first start binds a free port and every restart binds the same one again
$shardEndpoints = @('tcp://127.0.0.1:*', 'tcp://127.0.0.1:*')
$auditEndpoints = @('tcp://127.0.0.1:*', 'tcp://127.0.0.1:*')
$shardControls = @('', '')
$clearingEndpoint = 'tcp://127.0.0.1:*'
$clearingControl = ''
$shardList = ''

# start a shard on its database, a few attempts with a growing pause, expose its process or null
function start_shard([int] $shard) {
    for ($attempt = 1; $attempt -le $START_ATTEMPT_COUNT; $attempt += 1) {
        $script:startNumber += 1
        $name = "shard-$shard-$($script:startNumber)"
        $process = start_program $SERVER @('--insecure', '--shard', "$shard", '--shards', '2', '--workers', '2', '--seed', $SEED,
                                           '--database', (Join-Path $WORK_DIRECTORY "shard-$shard.db"),
                                           '--endpoint', $script:shardEndpoints[$shard], '--audit-endpoint', $script:auditEndpoints[$shard],
                                           '--control', 'tcp://127.0.0.1:*') $name
        $serverEndpoint = wait_for_endpoint $name '^Started LedgerServer on tcp://127\.0\.0\.1:[0-9]+$'
        $auditEndpoint = if ($serverEndpoint) { wait_for_endpoint $name '^Started AuditPublisher on tcp://127\.0\.0\.1:[0-9]+$' } else { $null }
        if ($serverEndpoint -and $auditEndpoint) {
            $script:shardEndpoints[$shard] = $serverEndpoint
            $script:auditEndpoints[$shard] = $auditEndpoint
            $script:shardControls[$shard] = "$(wait_for_endpoint $name '^Started ControlServer on tcp://127\.0\.0\.1:[0-9]+$')"
            return $process
        }
        [Console]::Error.WriteLine("info     shard $shard did not start, attempt $attempt of $START_ATTEMPT_COUNT")
        kill_program $process
        Start-Sleep -Seconds $attempt
    }
    return $null
}

# start the clearing service on its saga log, a restart resumes the open sagas, expose its process or null
function start_clearing {
    for ($attempt = 1; $attempt -le $START_ATTEMPT_COUNT; $attempt += 1) {
        $script:startNumber += 1
        $name = "clearing-$($script:startNumber)"
        $process = start_program $CLEARING @('--insecure', '--shards', '2', '--seed', $SEED, '--server', $script:shardList,
                                             '--endpoint', $script:clearingEndpoint, '--control', 'tcp://127.0.0.1:*', '--journal', $SAGA_LOG) $name
        $endpoint = wait_for_endpoint $name '^Started ClearingService on tcp://127\.0\.0\.1:[0-9]+$'
        if ($endpoint) {
            $script:clearingEndpoint = $endpoint
            $script:clearingControl = "$(wait_for_endpoint $name '^Started ControlServer on tcp://127\.0\.0\.1:[0-9]+$')"
            return $process
        }
        [Console]::Error.WriteLine("info     the clearing service did not start, attempt $attempt of $START_ATTEMPT_COUNT")
        kill_program $process
        Start-Sleep -Seconds $attempt
    }
    return $null
}

# the endpoints that the clients use, the relays of a profile stand in front of them
$clientShardList = ''
$clientClearingEndpoint = ''

# get the amount in cents of a transfer, it depends on the seed and the number
function get_amount([int] $number) {
    return (($seedNumber + $number * 13) % 90 + 10)
}

# get the index of the account that pays in a transfer and the one that is paid
function get_from_account([int] $number) {
    return (($seedNumber + $number * 5) % $ACCOUNT_COUNT)
}
function get_to_account([int] $number) {
    $from = get_from_account $number
    return (($from + 1 + ($seedNumber + $number * 3) % ($ACCOUNT_COUNT - 1)) % $ACCOUNT_COUNT)
}

# get the 32 hexadecimal digits of the request key of a transfer
function get_request_key([int] $number) {
    return ('{0:x32}' -f $number)
}

# the arguments of a client process
function get_client_arguments([string[]] $arguments) {
    return @('--insecure', '--shards', '2', '--server', $clientShardList, '--clearing', $clientClearingEndpoint, '--seed', $SEED) + $arguments
}

# run a client command until it is ACCEPTED, with a bounded number of attempts that wait longer each time
function run_until_accepted([string[]] $arguments) {
    for ($attempt = 0; $attempt -le $HAND_RETRY_COUNT; $attempt += 1) {
        $exitCode = run_program $CLIENT (get_client_arguments $arguments)
        if ($exitCode -eq 0 -and $out -match '(?m)^status: ACCEPTED') {
            return $true
        }
        Start-Sleep -Seconds ($attempt + 1)
    }
    return $false
}

# get the number of records of a chain from a "chain valid: N records" line, empty when it is not valid
function get_chain_count([string[]] $arguments) {
    $exitCode = run_program $ADMIN (@('verify-audit') + $arguments)
    $matched = [regex]::Match($script:out, '(?m)^chain valid: ([0-9]+) records')
    if ($exitCode -eq 0 -and $matched.Success) { return [int]$matched.Groups[1].Value }
    return -1
}

try {
    # the two shards, the clearing service and the follower, the clients reach them straight or through the relays
    $shardProcesses = @((start_shard 0), (start_shard 1))
    $started = $null -ne $shardProcesses[0] -and $null -ne $shardProcesses[1]
    $shardList = "0=$($shardEndpoints[0]),1=$($shardEndpoints[1])"
    $clearingProcess = $null
    $follower = $null
    $followerControl = ''
    if ($started) {
        $clearingProcess = start_clearing
        $started = $null -ne $clearingProcess
    }
    if ($started) {
        $startNumber += 1
        $followerName = "follower-$startNumber"
        $follower = start_program $AUDIT @('--insecure', '--shards', '2', '--seed', $SEED, '--follow', "$($auditEndpoints[0]),$($auditEndpoints[1])",
                                           '--server', $shardList, '--store', $STORE, '--control', 'tcp://127.0.0.1:*') $followerName
        $started = $null -ne (wait_for_endpoint $followerName '^Started AuditFollower on ')
        $followerControl = "$(wait_for_endpoint $followerName '^Started ControlServer on tcp://127\.0\.0\.1:[0-9]+$')"
    }
    $clientShardList = $shardList
    $clientClearingEndpoint = $clearingEndpoint
    if ($started -and $RELAY_PROFILE -ne 'clean') {
        $relayEndpoints = @()
        $relayNumber = 0
        foreach ($target in @($shardEndpoints[0], $shardEndpoints[1], $clearingEndpoint)) {
            $relayNumber += 1
            $null = start_program $PYTHON @('-u', $RELAY, '--target', ($target -replace '^tcp://', ''), '--listen', '127.0.0.1:0', '--profile', $RELAY_PROFILE,
                                            '--seed', $SEED, '--log', (Join-Path $WORK_DIRECTORY "relay-$relayNumber.log")) "relay-$relayNumber"
            $relayEndpoint = wait_for_endpoint "relay-$relayNumber" '^Started HostileRelay on tcp://127\.0\.0\.1:[0-9]+$'
            if (-not $relayEndpoint) {
                $started = $false
            }
            $relayEndpoints += "$relayEndpoint"
        }
        if ($started) {
            $clientShardList = "0=$($relayEndpoints[0]),1=$($relayEndpoints[1])"
            $clientClearingEndpoint = $relayEndpoints[2]
        }
    }
    report 'two shards, the clearing service and the audit follower started' $started
    if (-not $started) {
        Write-Output "result   passed=$passedCount failed=$failedCount"
        exit 1
    }

    # the accounts are opened with retries, the shard of an account comes from its name, so names are tried until each shard has half
    $accountsZero = @()
    $accountsOne = @()
    $half = [int]($ACCOUNT_COUNT / 2)
    for ($candidate = 1; $candidate -le $ACCOUNT_CANDIDATE_COUNT; $candidate += 1) {
        if ($accountsZero.Count -ge $half -and $accountsOne.Count -ge $half) {
            break
        }
        if (run_until_accepted @('open', "day-$candidate", "$OPENING_AMOUNT")) {
            if ($out -match '(?m)^shard: shard-0') {
                $accountsZero += "day-$candidate"
            } else {
                $accountsOne += "day-$candidate"
            }
        }
    }
    $accounts = @()
    for ($index = 0; $index -lt $half; $index += 1) {
        $accounts += $(if ($index -lt $accountsZero.Count) { $accountsZero[$index] } else { 'missing' })
        $accounts += $(if ($index -lt $accountsOne.Count) { $accountsOne[$index] } else { 'missing' })
    }
    if ($accountsZero.Count -ge $half -and $accountsOne.Count -ge $half) {
        report "accounts opened, $($accounts.Count) of them on both shards ($($accountsZero[0..($half - 1)] -join ' ') | $($accountsOne[0..($half - 1)] -join ' '))" $true
    } else {
        report "accounts opened on both shards ($($accountsZero.Count) on shard 0, $($accountsOne.Count) on shard 1)" $false
    }

    # the schedule of the day: the kills of the seed and one backup, ordered by the number of transfers that ended
    $events = @()
    if ($killCount -gt 0) {
        for ($killNumber = 0; $killNumber -lt $killCount; $killNumber += 1) {
            $events += [pscustomobject]@{ Threshold = [int][math]::Floor($transferCount * ($killNumber + 1) / ($killCount + 1)); Kind = 'kill'; Target = (($seedNumber + $killNumber * 2) % 3) }
        }
    }
    $events += [pscustomobject]@{ Threshold = [int][math]::Floor($transferCount / 2); Kind = 'backup'; Target = 0 }
    $events = @($events | Sort-Object -Property Threshold -Stable)

    # the clients: every slot runs one client process, a transfer is repeated with its request key until it is ACCEPTED
    $slots = @()
    for ($slot = 0; $slot -lt $clientCount; $slot += 1) {
        $slots += [pscustomobject]@{ Process = $null; Number = 0; Attempt = 0; RetryAt = [datetime]::MinValue; Next = $slot + 1 }
    }
    $acceptedTransfers = 0
    $endedTransfers = 0
    $clientRun = 0
    $eventIndex = 0
    $killsDone = 0
    $backupOk = $true
    $deadline = [datetime]::UtcNow.AddSeconds($TIMEOUT_SECONDS * 10)
    while (($endedTransfers -lt $transferCount -or $eventIndex -lt $events.Count) -and [datetime]::UtcNow -lt $deadline) {
        foreach ($slotState in $slots) {
            if ($null -ne $slotState.Process -and $slotState.Process.HasExited) {
                $slotOutput = Get-Content (Join-Path $WORK_DIRECTORY "client-$($slotState.Run).out") -Raw -ErrorAction SilentlyContinue
                if ($slotState.Process.ExitCode -eq 0 -and "$slotOutput" -match '(?m)^status: ACCEPTED') {
                    $acceptedTransfers += 1
                    $endedTransfers += 1
                    $slotState.Number = 0
                } else {
                    $slotState.Attempt += 1
                    if ($slotState.Attempt -gt $HAND_RETRY_COUNT) {
                        $endedTransfers += 1
                        $slotState.Number = 0
                    } else {
                        $slotState.RetryAt = [datetime]::UtcNow.AddSeconds($slotState.Attempt)
                    }
                }
                $slotState.Process = $null
            }
            if ($null -eq $slotState.Process -and $slotState.Number -eq 0 -and $slotState.Next -le $transferCount) {
                $slotState.Number = $slotState.Next
                $slotState.Next += $clientCount
                $slotState.Attempt = 0
                $slotState.RetryAt = [datetime]::MinValue
            }
            if ($null -eq $slotState.Process -and $slotState.Number -ne 0 -and [datetime]::UtcNow -ge $slotState.RetryAt) {
                $number = $slotState.Number
                $clientRun += 1
                $slotState | Add-Member -NotePropertyName Run -NotePropertyValue $clientRun -Force
                $slotState.Process = start_program $CLIENT (get_client_arguments @('transfer', $accounts[(get_from_account $number)], $accounts[(get_to_account $number)],
                                                                                   "$(get_amount $number)", '--request-key', (get_request_key $number))) "client-$clientRun"
            }
        }

        # the kills and the backup happen while the transfers run
        if ($eventIndex -lt $events.Count -and $endedTransfers -ge $events[$eventIndex].Threshold) {
            $dayEvent = $events[$eventIndex]
            $eventIndex += 1
            if ($dayEvent.Kind -eq 'kill') {
                if ($dayEvent.Target -eq 0) { kill_program $shardProcesses[0]; $shardProcesses[0] = start_shard 0; $restarted = $null -ne $shardProcesses[0]; $targetName = 'shard 0' }
                elseif ($dayEvent.Target -eq 1) { kill_program $shardProcesses[1]; $shardProcesses[1] = start_shard 1; $restarted = $null -ne $shardProcesses[1]; $targetName = 'shard 1' }
                else { kill_program $clearingProcess; $clearingProcess = start_clearing; $restarted = $null -ne $clearingProcess; $targetName = 'the clearing service' }
                if ($restarted) {
                    $killsDone += 1
                    Write-Output "info     kill $killsDone of ${killCount}: $targetName after $($dayEvent.Threshold) transfers, started again"
                } else {
                    [Console]::Error.WriteLine("info     $targetName did not start again after its kill")
                }
            } else {
                foreach ($shard in 0, 1) {
                    $backupExitCode = run_program $ADMIN @('backup', '--database', (Join-Path $WORK_DIRECTORY "shard-$shard.db"), '--to', (Join-Path $WORK_DIRECTORY "backup-$shard.db"))
                    if ($backupExitCode -ne 0) { $backupOk = $false }
                }
                Write-Output "info     backup of both shards after $($dayEvent.Threshold) transfers"
            }
        }
        Start-Sleep -Milliseconds 50
    }
    report "kill schedule of the seed $SEED ran ($killsDone of $killCount kills, every program started again)" ($killsDone -eq $killCount)
    report 'backup of both shards taken during the transfers' $backupOk
    report "every transfer ended ACCEPTED ($acceptedTransfers of $transferCount)" ($acceptedTransfers -eq $transferCount)

    # the follower holds every record of both shards in spite of the kills
    $databaseCount = 0
    foreach ($shard in 0, 1) {
        $count = get_chain_count @('--database', (Join-Path $WORK_DIRECTORY "shard-$shard.db"))
        if ($count -gt 0) { $databaseCount += $count }
    }
    $storeCount = -1
    for ($attempt = 0; $attempt -lt $FOLLOWER_WAIT_SECONDS * 2; $attempt += 1) {
        $storeCount = get_chain_count @('--journal', $STORE)
        if ($storeCount -eq $databaseCount) {
            break
        }
        Start-Sleep -Milliseconds 500
    }
    if ($databaseCount -gt 0 -and $storeCount -eq $databaseCount) {
        report 'the store of the follower holds every record of both shards' $true
    } else {
        report "the store of the follower holds every record of both shards ($storeCount of $databaseCount)" $false
    }
    stop_program $follower $followerControl

    # everything stops, so the databases are read at rest
    stop_program $clearingProcess $clearingControl
    stop_program $shardProcesses[0] $shardControls[0]
    stop_program $shardProcesses[1] $shardControls[1]

    # the four invariant lines of the databases and the saga log
    $liveExitCode = run_program $ADMIN @('check', '--database', "$(Join-Path $WORK_DIRECTORY 'shard-0.db'),$(Join-Path $WORK_DIRECTORY 'shard-1.db')", '--journal', $SAGA_LOG)
    $liveLines = @([regex]::Matches($out, '(?m)^invariant,ledger,.*$') | ForEach-Object { $_.Value.TrimEnd() })
    $liveLines | ForEach-Object { Write-Output $_ }
    report 'invariants of the databases and the saga log' ($liveExitCode -eq 0 -and $liveLines.Count -eq 4)

    # the backup is restored to new files with the audit store replayed after it, as on a new host
    $restoreOk = $true
    foreach ($shard in 0, 1) {
        $restoreExitCode = run_program $ADMIN @('restore', '--from', (Join-Path $WORK_DIRECTORY "backup-$shard.db"), '--to', (Join-Path $WORK_DIRECTORY "restored-$shard.db"), '--replay', $STORE)
        $restoreText = $out
        $liveChain = get_chain_count @('--database', (Join-Path $WORK_DIRECTORY "shard-$shard.db"))
        $restoredChain = get_chain_count @('--database', (Join-Path $WORK_DIRECTORY "restored-$shard.db"))
        if ($restoreExitCode -ne 0 -or $restoreText -notmatch '(?m)^records replayed: [0-9]+' -or $restoreText -notmatch '(?m)^money conserved: yes' `
            -or $liveChain -lt 0 -or $restoredChain -ne $liveChain) {
            $restoreOk = $false
        }
    }
    report 'restore of the backup with --replay gives the chain of the live shards' $restoreOk
    $restoredExitCode = run_program $ADMIN @('check', '--database', "$(Join-Path $WORK_DIRECTORY 'restored-0.db'),$(Join-Path $WORK_DIRECTORY 'restored-1.db')")
    $restoredLines = @([regex]::Matches($out, '(?m)^invariant,ledger,.*$') | ForEach-Object { $_.Value.TrimEnd() })
    report 'the restored databases show the same invariant lines' ($restoredExitCode -eq 0 -and ($restoredLines -join "`n") -eq ($liveLines -join "`n"))
} finally {
    $startedProcesses | ForEach-Object { if (-not $_.HasExited) { Stop-Process -Id $_.Id -Force -ErrorAction SilentlyContinue } }
    Remove-Item -Recurse -Force $WORK_DIRECTORY -ErrorAction SilentlyContinue
}

# every case ran, the exit code tells whether all of them passed
Write-Output "result   passed=$passedCount failed=$failedCount"
if ($failedCount -gt 0) {
    exit 1
}
exit 0
