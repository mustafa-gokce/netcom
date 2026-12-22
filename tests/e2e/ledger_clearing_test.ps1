#
# ledger_clearing_test.ps1
#
# End-to-end test of the cross-shard transfers through the clearing service (L068).
#
# The PowerShell twin of tests/e2e/ledger_clearing_test.sh for Windows, it runs the same cases with the same names.
# Two shards and the clearing service run in the lab mode; alice lands on shard 0 and carol on shard 1.
# A transfer from alice to carol goes through hold, credit and settle; a transfer to an unknown account is reversed.
# The clearing service is killed during a saga and started again: it prints "resumed saga <id>: held", ends the
# saga with "resumed saga <id>: settled", and the client gets the outcome of its transfer once.
# netcom_ledger_admin check over both databases and the saga log prints the invariant lines, the clearing
# accounts sum to zero and "no saga left open".
# The shards and the clearing service get free ports of their own, because a restarted program needs the endpoint
# of its first run; the control endpoints bind tcp://127.0.0.1:*, and the script waits for every "Started" line.
# It needs PowerShell 7 (pwsh), the Windows PowerShell 5.1 of the system is too old.
#
# usage: tests/e2e/ledger_clearing_test.ps1 [build directory]
#

#Requires -Version 7.0

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# settings with overridable defaults
$SOURCE_DIRECTORY = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$BUILD_DIRECTORY = if ($env:BUILD_DIRECTORY) { $env:BUILD_DIRECTORY } else { Join-Path $SOURCE_DIRECTORY 'build' }
$TIMEOUT_SECONDS = if ($env:TIMEOUT_SECONDS) { [int]$env:TIMEOUT_SECONDS } else { 120 }

# print the usage text
function print_usage {
    Write-Output 'usage: tests/e2e/ledger_clearing_test.ps1 [build directory]'
    Write-Output "  build directory  CMake build directory with the ledger programs (default $BUILD_DIRECTORY)"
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
    if ($argument.StartsWith('-')) {
        [Console]::Error.WriteLine("unexpected argument: $argument")
        print_usage
        exit 64
    }
    $BUILD_DIRECTORY = $argument
    $index += 1
}
$BUILD_DIRECTORY = (Resolve-Path $BUILD_DIRECTORY).Path

$EXE = if ($IsWindows) { '.exe' } else { '' }
$CLIENT = Join-Path $BUILD_DIRECTORY "netcom_ledger_client$EXE"
$SERVER = Join-Path $BUILD_DIRECTORY "netcom_ledger_server$EXE"
$CLEARING = Join-Path $BUILD_DIRECTORY "netcom_ledger_clearing$EXE"
$ADMIN = Join-Path $BUILD_DIRECTORY "netcom_ledger_admin$EXE"
foreach ($program in @($CLIENT, $SERVER, $CLEARING, $ADMIN)) {
    if (-not (Test-Path $program)) {
        [Console]::Error.WriteLine("$program is not built")
        exit 1
    }
}
$WORK_DIRECTORY = Join-Path ([System.IO.Path]::GetTempPath()) ("netcom-clearing-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $WORK_DIRECTORY | Out-Null

# count the cases
$script:passed_count = 0
$script:failed_count = 0
$script:processes = @()

# report a case
function report([string]$name, [bool]$passed) {
    if ($passed) {
        Write-Output "passed   $name"
        $script:passed_count += 1
    } else {
        [Console]::Error.WriteLine("failed   $name")
        $script:failed_count += 1
    }
}

# get a port that nothing listens on, the restartable programs need an endpoint that stays
function get_free_port {
    $listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
    $listener.Start()
    $port = $listener.LocalEndpoint.Port
    $listener.Stop()
    return $port
}

# wait until a file holds a line that matches the pattern
function wait_for_line([string]$file, [string]$pattern) {
    for ($attempt = 0; $attempt -lt 200; $attempt += 1) {
        if ((Test-Path $file) -and (Select-String -Path $file -Pattern $pattern -Quiet)) {
            return $true
        }
        Start-Sleep -Milliseconds 100
    }
    return $false
}

$SHARD_PORT_0 = get_free_port
$SHARD_PORT_1 = get_free_port
$CLEARING_PORT = get_free_port
$SHARD_LIST = "0=tcp://127.0.0.1:$SHARD_PORT_0,1=tcp://127.0.0.1:$SHARD_PORT_1"
$CLEARING_ENDPOINT = "tcp://127.0.0.1:$CLEARING_PORT"

# start a program with its output in a file of its own that a restart appends to
function start_program([string]$program, [string[]]$arguments, [string]$log) {
    $outputPath = Join-Path $WORK_DIRECTORY "$log.out"
    $errorPath = Join-Path $WORK_DIRECTORY "$log.err"
    $process = Start-Process -FilePath $program -ArgumentList $arguments -PassThru -NoNewWindow `
        -RedirectStandardOutput $outputPath -RedirectStandardError $errorPath
    $script:processes += $process
    return $process
}

# start a shard in the lab mode
function start_shard([int]$shard, [int]$port) {
    $log = "shard-$shard-$([guid]::NewGuid().ToString('N'))"
    $process = start_program $SERVER @('--insecure', '--shard', $shard, '--shards', 2, '--workers', 1,
        '--database', (Join-Path $WORK_DIRECTORY "shard-$shard.db"), '--endpoint', "tcp://127.0.0.1:$port",
        '--control', 'tcp://127.0.0.1:*') $log
    $null = wait_for_line (Join-Path $WORK_DIRECTORY "$log.out") '^Started LedgerServer on '
    return $process
}

# start the clearing service
function start_clearing {
    $log = "clearing-$([guid]::NewGuid().ToString('N'))"
    $process = start_program $CLEARING @('--insecure', '--shards', 2, '--server', $SHARD_LIST,
        '--endpoint', $CLEARING_ENDPOINT, '--control', 'tcp://127.0.0.1:*',
        '--journal', (Join-Path $WORK_DIRECTORY 'saga.journal')) $log
    $null = wait_for_line (Join-Path $WORK_DIRECTORY "$log.out") '^Started ClearingService on '
    return @{ Process = $process; Log = (Join-Path $WORK_DIRECTORY "$log.out") }
}

# run the client against the two shards and the clearing service, expose its exit code and its lines
function run_client([string[]]$arguments) {
    $all = @('--insecure', '--shards', 2, '--server', $SHARD_LIST, '--clearing', $CLEARING_ENDPOINT) + $arguments
    $output = & $CLIENT @all 2>$null
    return @{ Code = $LASTEXITCODE; Lines = @($output) }
}

# find account names on the two shards by the line "shard: shard-N" of the balance command
function find_account([int]$wanted, [int]$skip) {
    for ($number = 1; $number -le 200; $number += 1) {
        $result = run_client @('balance', "acct-$number")
        if ($result.Lines -contains "shard: shard-$wanted") {
            if ($skip -eq 0) {
                return "acct-$number"
            }
            $skip -= 1
        }
    }
    return ''
}

try {
    # start the whole service
    $shard0 = start_shard 0 $SHARD_PORT_0
    $shard1 = start_shard 1 $SHARD_PORT_1
    $clearingRun = start_clearing
    $alice = find_account 0 0
    $carol = find_account 1 0
    $ghost = find_account 1 1
    if ($alice -eq '' -or $carol -eq '' -or $ghost -eq '') {
        [Console]::Error.WriteLine('no account name found for both shards')
        exit 1
    }

    # the accounts of the two shards open with their money
    $result = run_client @('open', $alice, 100000)
    report 'open on shard 0' (($result.Code -eq 0) -and ($result.Lines -contains 'status: ACCEPTED') -and
        ($result.Lines -contains 'shard: shard-0') -and (@($result.Lines | Where-Object { $_ -match '^request key: [0-9a-f]{32}$' }).Count -eq 1))
    $result = run_client @('open', $carol, 5000)
    report 'open on shard 1' (($result.Code -eq 0) -and ($result.Lines -contains 'shard: shard-1'))

    # a transfer across the shards settles, the answer comes from the clearing service
    $result = run_client @('transfer', $alice, $carol, 30000)
    report 'settled transfer' (($result.Code -eq 0) -and ($result.Lines -contains 'status: ACCEPTED') -and ($result.Lines -contains 'shard: clearing'))
    $aliceResult = run_client @('balance', $alice)
    $carolResult = run_client @('balance', $carol)
    report 'balances after the settled transfer' (($aliceResult.Lines -contains 'balance: 700.00 EUR') -and ($carolResult.Lines -contains 'balance: 350.00 EUR'))

    # a transfer to an account that does not exist is reversed and the money comes back
    $result = run_client @('transfer', $alice, $ghost, 10000)
    report 'reversed transfer' (($result.Code -eq 1) -and ($result.Lines -contains 'status: UNKNOWN_ACCOUNT'))
    $aliceResult = run_client @('balance', $alice)
    report 'balance after the reversed transfer' (($aliceResult.Lines -contains 'balance: 700.00 EUR') -and ($aliceResult.Lines -contains 'held: 0.00 EUR'))

    # a transfer without enough money fails at the hold
    $result = run_client @('transfer', $alice, $carol, 9999999)
    report 'transfer without funds' (($result.Code -eq 1) -and ($result.Lines -contains 'status: INSUFFICIENT_FUNDS'))

    # a wrong command line ends with the exit code 64 and prints no status
    foreach ($arguments in @(@(), @('bogus'), @('transfer', $alice, $carol), @('deposit', $alice, 'abc'), @('send-bytes', '0', 'zz', '00'))) {
        $result = run_client $arguments
        $caseName = if ($arguments.Count -eq 0) { 'no arguments' } else { $arguments -join ' ' }
        report ("misuse: " + $caseName) (($result.Code -eq 64) -and ($result.Lines.Count -eq 0))
    }

    # the shard of the target dies, the transfer holds the money and the client gets no answer
    Stop-Process -Id $shard1.Id -Force
    $requestKey = '0123456789abcdef0123456789abcdef'
    $result = run_client @('--request-key', $requestKey, 'transfer', $alice, $carol, 20000)
    report 'transfer without an answer is unknown' (($result.Code -eq 1) -and ($result.Lines -contains 'status: OUTCOME_UNKNOWN') -and
        ($result.Lines -contains "request key: $requestKey") -and (@($result.Lines | Where-Object { $_ -like 'report: *' }).Count -eq 1))
    $aliceResult = run_client @('balance', $alice)
    report 'money is held while the saga waits' ($aliceResult.Lines -contains 'held: 200.00 EUR')

    # the clearing service is killed in the middle of the saga and started again with the same saga log
    Stop-Process -Id $clearingRun.Process.Id -Force
    $shard1 = start_shard 1 $SHARD_PORT_1
    $clearingRun = start_clearing
    report 'saga resumed from the log' (wait_for_line $clearingRun.Log '^resumed saga [0-9]+: held$')
    report 'resumed saga settled' (wait_for_line $clearingRun.Log '^resumed saga [0-9]+: settled$')

    # the retry with the same request key gets the outcome, and a second retry gets the same one
    $first = run_client @('--request-key', $requestKey, 'transfer', $alice, $carol, 20000)
    $firstEntry = @($first.Lines | Where-Object { $_ -match '^entry id: [0-9]+$' })
    report 'outcome of the resumed saga' (($first.Code -eq 0) -and ($firstEntry.Count -eq 1) -and ($first.Lines -contains 'status: ACCEPTED'))
    $second = run_client @('--request-key', $requestKey, 'transfer', $alice, $carol, 20000)
    $secondEntry = @($second.Lines | Where-Object { $_ -match '^entry id: [0-9]+$' })
    report 'outcome delivered once' (($second.Code -eq 0) -and ($secondEntry.Count -eq 1) -and ($secondEntry[0] -eq $firstEntry[0]))
    $aliceResult = run_client @('balance', $alice)
    $carolResult = run_client @('balance', $carol)
    report 'balances after the resumed transfer' (($aliceResult.Lines -contains 'balance: 500.00 EUR') -and ($carolResult.Lines -contains 'balance: 550.00 EUR'))

    # the programs end, so the databases and the saga log are closed for the check
    foreach ($process in @($shard0, $shard1, $clearingRun.Process)) {
        Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
        $null = $process.WaitForExit(10000)
    }

    # the invariants of both databases and the saga log
    $checkOutput = & $ADMIN check --database "$(Join-Path $WORK_DIRECTORY 'shard-0.db'),$(Join-Path $WORK_DIRECTORY 'shard-1.db')" `
        --journal (Join-Path $WORK_DIRECTORY 'saga.journal') 2>$null
    $checkCode = $LASTEXITCODE
    $checkLines = @($checkOutput)
    $invariants = @('money conserved', 'no transfer applied twice', 'audit chain valid', 'no saga left open')
    $allOk = ($checkCode -eq 0)
    foreach ($invariant in $invariants) {
        if (@($checkLines | Where-Object { $_ -like "invariant,ledger,$invariant,ok,*" }).Count -ne 1) {
            $allOk = $false
        }
    }
    report 'invariants of the ledger' $allOk
    if (-not $allOk) {
        $checkLines | ForEach-Object { [Console]::Error.WriteLine($_) }
    }
} finally {
    # stop the programs that are still running and remove the work directory
    foreach ($process in $script:processes) {
        Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
    }
    Remove-Item -Recurse -Force $WORK_DIRECTORY -ErrorAction SilentlyContinue
}

# summary and exit code
Write-Output "$($script:passed_count) passed, $($script:failed_count) failed"
if ($script:failed_count -gt 0) {
    exit 1
}
exit 0
