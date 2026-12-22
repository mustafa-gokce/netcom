#
# hostile_peer_test.ps1
#
# Hostile peers against every server port of the four studies (L069, L082, L091 and L105).
#
# The PowerShell twin of tests/e2e/hostile_peer_test.sh for Windows, it prints the same invariant lines.
# Garbage bytes, a truncated ZMTP greeting and a frame that announces a huge size go into the request port of the
# ledger server, the port of the clearing service, the audit feed and the control port of both programs.
# Ledger requests with a malformed MessagePack body in a valid envelope follow, one for every request type, and
# message types that no request uses.
# The same bytes then go into every port of the job broker, the fleetscope proxy with its legacy gateway, the arena
# lobby and a room node.
# After each attack the script checks that the server still answers the next valid client and that every control
# endpoint answers STATISTICS. The malformed counter of a shard (its worker's) does not count bytes that break the
# handshake, which end the connection, nor the ZMTP 1.0 frames: a lab-mode shard has no ZAP domain and takes such a
# peer, and its front end refuses a frame that is no envelope. The other servers take such a peer too and every one of
# them counts its frames as malformed; a shard counts every malformed body, the legacy gateway the bytes it skipped.
# It needs PowerShell 7 (pwsh), the Windows PowerShell 5.1 of the system is too old.
#
# usage: tests/e2e/hostile_peer_test.ps1 [build directory]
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
    Write-Output 'usage: tests/e2e/hostile_peer_test.ps1 [build directory]'
    Write-Output "  build directory  CMake build directory with the programs of the studies (default $BUILD_DIRECTORY)"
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

$EXECUTABLE_SUFFIX = if ($IsWindows) { '.exe' } else { '' }
$SERVER = Join-Path $BUILD_DIRECTORY "netcom_ledger_server$EXECUTABLE_SUFFIX"
$CLIENT = Join-Path $BUILD_DIRECTORY "netcom_ledger_client$EXECUTABLE_SUFFIX"
$CLEARING = Join-Path $BUILD_DIRECTORY "netcom_ledger_clearing$EXECUTABLE_SUFFIX"
$CLI = Join-Path $BUILD_DIRECTORY "netcom_cli$EXECUTABLE_SUFFIX"
$BROKER = Join-Path $BUILD_DIRECTORY "netcom_jobq_broker$EXECUTABLE_SUFFIX"
$WORKER = Join-Path $BUILD_DIRECTORY "netcom_jobq_worker$EXECUTABLE_SUFFIX"
$JOB_CLIENT = Join-Path $BUILD_DIRECTORY "netcom_jobq_client$EXECUTABLE_SUFFIX"
$PROXY = Join-Path $BUILD_DIRECTORY "netcom_fleet_proxy$EXECUTABLE_SUFFIX"
$DEVICES = Join-Path $BUILD_DIRECTORY "netcom_fleet_devices$EXECUTABLE_SUFFIX"
$LOBBY = Join-Path $BUILD_DIRECTORY "netcom_arena_lobby$EXECUTABLE_SUFFIX"
$ROOM = Join-Path $BUILD_DIRECTORY "netcom_arena_room$EXECUTABLE_SUFFIX"
$BOTS = Join-Path $BUILD_DIRECTORY "netcom_arena_bots$EXECUTABLE_SUFFIX"
$WILDCARD = 'tcp://127.0.0.1:*'
$ACCOUNT = 'hostile-main'
foreach ($program in @($SERVER, $CLIENT, $CLEARING, $CLI, $BROKER, $WORKER, $JOB_CLIENT, $PROXY, $DEVICES, $LOBBY, $ROOM, $BOTS)) {
    if (-not (Test-Path $program)) {
        [Console]::Error.WriteLine("$program is not built")
        exit 1
    }
}
$WORK_DIRECTORY = Join-Path ([System.IO.Path]::GetTempPath()) "hostile-peer-test-$PID"
New-Item -ItemType Directory -Path $WORK_DIRECTORY | Out-Null

# count the cases
$passedCount = 0
$failedCount = 0
$startedProcesses = @()
$programNumber = 0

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

# wait until a program printed its control endpoint, then expose the endpoint of its Started line with the given class
# and number, $null when there is none
function get_started([string] $name, [string] $class, [int] $number) {
    $null = wait_for_endpoint $name '^Started ControlServer on '
    $pattern = "^Started $class on tcp://127\.0\.0\.1:[0-9]+$"
    $null = wait_for_endpoint $name $pattern
    $file = Join-Path $WORK_DIRECTORY "$name.out"
    $lines = @(Get-Content $file -ErrorAction SilentlyContinue | Where-Object { $_ -match $pattern })
    if ($lines.Count -lt $number) { return $null }
    return ($lines[$number - 1] -replace '^Started [A-Za-z]+ on ', '')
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

# run the client against the two shards and the clearing service
function run_client([string[]] $arguments) {
    $clientArguments = @('--insecure', '--shards', '2', '--server', $script:SHARD_LIST, '--clearing', $script:CLEARING_ENDPOINT) + $arguments
    return run_program $CLIENT $clientArguments
}

# get the value of a counter of the STATISTICS answer of a control endpoint, -1 without an answer
function get_statistic([string] $control, [string] $name) {
    $null = run_program $CLI @('control', $control, 'statistics')
    $matched = [regex]::Match($script:out, "(?m)^$([regex]::Escape($name))\s+([0-9]+)")
    if ($matched.Success) { return [int]$matched.Groups[1].Value }
    return -1
}

# wait until a counter of a control endpoint reaches a value, the program publishes its counters once a period
function wait_for_statistic([string] $control, [string] $name, [int] $value) {
    for ($attempt = 0; $attempt -lt 100; $attempt += 1) {
        if ((get_statistic $control $name) -eq $value) { return $true }
        Start-Sleep -Milliseconds 100
    }
    return $false
}

# get the port of an endpoint tcp://127.0.0.1:PORT
function get_port([string] $endpoint) {
    return [int]($endpoint -replace '^.*:', '')
}

# send bytes to a port and close the connection, a refused or reset connection is no failure
function send_bytes([int] $port, [byte[]] $bytes) {
    $tcpClient = New-Object System.Net.Sockets.TcpClient
    try {
        $tcpClient.SendTimeout = 5000
        $tcpClient.Connect('127.0.0.1', $port)
        $stream = $tcpClient.GetStream()
        if ($bytes.Length -gt 0) {
            $stream.Write($bytes, 0, $bytes.Length)
            $stream.Flush()
        }
        Start-Sleep -Milliseconds 200
    } catch {
        # a peer that drops the connection is the expected answer
        $null = $_
    } finally {
        $tcpClient.Close()
    }
}

# start a shard in the lab mode and expose its three endpoints
function start_shard([int] $shard) {
    $name = "shard-$shard"
    $arguments = @('--insecure', '--shard', "$shard", '--shards', '2', '--workers', '2',
                   '--database', (Join-Path $WORK_DIRECTORY "$name.db"),
                   '--endpoint', 'tcp://127.0.0.1:*', '--audit-endpoint', 'tcp://127.0.0.1:*', '--control', 'tcp://127.0.0.1:*')
    $null = start_program $SERVER $arguments $name
    $endpoint = wait_for_endpoint $name '^Started LedgerServer on tcp://127\.0\.0\.1:[0-9]+$'
    $audit = wait_for_endpoint $name '^Started AuditPublisher on tcp://127\.0\.0\.1:[0-9]+$'
    $control = wait_for_endpoint $name '^Started ControlServer on tcp://127\.0\.0\.1:[0-9]+$'
    if ((-not $endpoint) -or (-not $audit) -or (-not $control)) {
        [Console]::Error.WriteLine("shard $shard did not start")
        exit 1
    }
    return @{ Endpoint = $endpoint; Audit = $audit; Control = $control }
}

# check that the next valid client is served and that the balance did not move
function check_served {
    $exitCode = run_client @('balance', $ACCOUNT)
    return ($exitCode -eq 0 -and $script:out -match '(?m)^status: ACCEPTED' -and $script:out -match '(?m)^balance: 1000\.00 EUR')
}

# check that a control endpoint still answers STATISTICS
function check_control([string] $control) {
    $null = run_program $CLI @('control', $control, 'statistics')
    return ($script:out -match '(?m)^STATISTICS: running')
}

# turn a text of hexadecimal digits into bytes
function get_bytes([string] $hex) {
    $bytes = New-Object byte[] ($hex.Length / 2)
    for ($position = 0; $position -lt $bytes.Length; $position += 1) {
        $bytes[$position] = [Convert]::ToByte($hex.Substring($position * 2, 2), 16)
    }
    return , $bytes
}

try {
    # the service: two shards, each with an audit feed and a control endpoint, and the clearing service
    $shard0 = start_shard 0
    $shard1 = start_shard 1
    $SHARD_LIST = "0=$($shard0.Endpoint),1=$($shard1.Endpoint)"
    $null = start_program $CLEARING @('--insecure', '--shards', '2', '--server', $SHARD_LIST,
                                      '--endpoint', 'tcp://127.0.0.1:*', '--control', 'tcp://127.0.0.1:*',
                                      '--journal', (Join-Path $WORK_DIRECTORY 'saga.journal')) 'clearing'
    $CLEARING_ENDPOINT = wait_for_endpoint 'clearing' '^Started ClearingService on tcp://127\.0\.0\.1:[0-9]+$'
    $CLEARING_CONTROL = wait_for_endpoint 'clearing' '^Started ControlServer on tcp://127\.0\.0\.1:[0-9]+$'
    if ((-not $CLEARING_ENDPOINT) -or (-not $CLEARING_CONTROL)) {
        [Console]::Error.WriteLine('the clearing service did not start')
        exit 1
    }

    # a valid client opens an account on a shard and reads its balance, used after every attack
    $exitCode = run_client @('open', $ACCOUNT, '100000')
    report 'valid client opens an account' ($exitCode -eq 0 -and $out -match '(?m)^status: ACCEPTED')

    # the bytes of the attacks
    $random = New-Object System.Random 4242
    $garbage = New-Object byte[] 4096
    $random.NextBytes($garbage)
    $signature = get_bytes 'ff00000000000000017f'
    $attacks = [ordered]@{
        'garbage' = $garbage
        'letters' = [byte[]] (, 65 * 300)
        'http' = [System.Text.Encoding]::ASCII.GetBytes("GET / HTTP/1.1`r`nHost: x`r`n`r`n")
        'greeting-cut' = $signature
        'greeting-short' = (get_bytes 'ff00000000000000017f03')
        'greeting-version' = (get_bytes 'ff00000000000000017f0909')
        'frame-huge' = (get_bytes ('ff00000000000000017f0301' + '4e554c4c' + ('00' * 16) + '00' + ('00' * 31) + '02ffffffffffffff7f'))
        'zmtp1' = (get_bytes ('01000800' + '67617262616765'))
    }

    # every port gets every attack, then the program must still serve
    $targets = [ordered]@{
        'request port of shard 0' = $shard0.Endpoint
        'request port of shard 1' = $shard1.Endpoint
        'audit feed of shard 0' = $shard0.Audit
        'audit feed of shard 1' = $shard1.Audit
        'control port of shard 0' = $shard0.Control
        'control port of the clearing service' = $CLEARING_CONTROL
        'port of the clearing service' = $CLEARING_ENDPOINT
    }
    foreach ($targetName in $targets.Keys) {
        foreach ($attackName in $attacks.Keys) {
            send_bytes (get_port $targets[$targetName]) ([byte[]] $attacks[$attackName])
        }
        $served = (check_served) -and (check_control $shard0.Control) -and (check_control $shard1.Control) -and (check_control $CLEARING_CONTROL)
        report "hostile bytes into the $targetName" $served
    }

    # bytes that break the ZMTP handshake never reach a decoder, the malformed counters of the shards stay at zero
    Start-Sleep -Seconds 1
    $malformedCounts = @((get_statistic $shard0.Control 'malformed'), (get_statistic $shard1.Control 'malformed'))
    report 'hostile bytes are not counted as malformed' (($malformedCounts[0] -eq 0) -and ($malformedCounts[1] -eq 0))

    # many connections that send nothing and close at once do not stop a server
    for ($connection = 0; $connection -lt 100; $connection += 1) {
        send_bytes (get_port $shard0.Endpoint) ([byte[]] @())
    }
    report 'connections that close at once' (check_served)

    # malformed MessagePack in a valid envelope, one body shape after the other for every request type
    $requestTypes = @(257, 259, 261, 263, 265, 267, 269, 271, 273, 275, 277, 279)
    $bodies = @('c0', '90', 'c1', '91c0', '92c0c0', 'dcffff', 'ddffffffff', 'dfffffffff', '92dbffffffff61', '92c600011170')
    $sentCount = 0
    $errorAnswers = 0
    Start-Sleep -Seconds 1
    $malformedBefore = get_statistic $shard0.Control 'malformed'
    foreach ($messageType in $requestTypes) {
        foreach ($body in $bodies) {
            $null = run_client @('send-bytes', '0', "$messageType", $body)
            $sentCount += 1
            if ($out -match '(?m)^answer type: 0002') { $errorAnswers += 1 }
        }
    }
    report 'malformed bodies are answered with an error response' ($errorAnswers -eq $sentCount)
    report 'malformed bodies are counted' (($malformedBefore -ge 0) -and (wait_for_statistic $shard0.Control 'malformed' ($malformedBefore + $sentCount)))
    report 'valid client after the malformed bodies' (check_served)

    # message types that no request uses are unsupported and are not counted as malformed
    Start-Sleep -Seconds 1
    $malformedBefore = get_statistic $shard0.Control 'malformed'
    $unsupportedTypes = @(1, 3, 256, 258, 260, 266, 280, 281, 282, 400, 511, 512, 65535)
    $unsupportedAnswers = 0
    foreach ($messageType in $unsupportedTypes) {
        $null = run_client @('send-bytes', '0', "$messageType", 'c0')
        if ($out -match '(?m)^answer type: 0002') { $unsupportedAnswers += 1 }
    }
    Start-Sleep -Seconds 1
    $malformedAfter = get_statistic $shard0.Control 'malformed'
    report 'unsupported message types' (($unsupportedAnswers -eq $unsupportedTypes.Count) -and ($malformedAfter -eq $malformedBefore) -and (check_served))

    # a large body of valid MessagePack that is no message is refused too
    $bigBody = 'dd0000ffff' + ('c0' * 2000)
    $null = run_client @('send-bytes', '0', '267', $bigBody)
    report 'a large array with nil elements' (($out -match '(?m)^answer type: 0002') -and (check_served))

    # send every attack into every port of a table name = endpoint and run a check after each port
    function attack_ports([scriptblock] $check, $ports) {
        foreach ($portName in $ports.Keys) {
            foreach ($attackName in $attacks.Keys) {
                send_bytes (get_port $ports[$portName]) ([byte[]] $attacks[$attackName])
            }
            report "hostile bytes into the $portName" (& $check)
        }
    }

    # the job broker with one echo worker (L082), a valid client gets the result of one job
    $null = start_program $BROKER @('--name', 'hostile', '--clients', $WILDCARD, '--workers', $WILDCARD,
                                    '--statistics', $WILDCARD, '--control', $WILDCARD) 'broker'
    $brokerClients = get_started 'broker' 'Broker' 1
    $brokerWorkers = get_started 'broker' 'BrokerWorkers' 1
    $brokerStatistics = get_started 'broker' 'BrokerStatistics' 1
    $brokerControl = get_started 'broker' 'ControlServer' 1
    if ((-not $brokerClients) -or (-not $brokerWorkers) -or (-not $brokerStatistics) -or (-not $brokerControl)) {
        [Console]::Error.WriteLine('the job broker did not start')
        exit 1
    }
    $null = start_program $WORKER @('--service', 'echo', '--name', 'hostile-worker', '--brokers', $brokerWorkers,
                                    '--control', $WILDCARD) 'worker'
    $workerControl = get_started 'worker' 'ControlServer' 1
    if (-not $workerControl) {
        [Console]::Error.WriteLine('the job worker did not start')
        exit 1
    }
    $jobFile = Join-Path $WORK_DIRECTORY 'job.txt'
    Set-Content -Path $jobFile -Value 'a job of the hostile peer test'

    # check that the broker runs the next job of a valid client and that both control endpoints answer
    $checkJobq = {
        $exitCode = run_program $JOB_CLIENT @('--name', 'hostile-client', '--brokers', $brokerClients, '--timeout', '20000',
                                              'submit', 'echo', $jobFile)
        return ($exitCode -eq 0 -and $script:out -match '(?m)^result of job ' -and (check_control $brokerControl) -and
                (check_control $workerControl))
    }
    report 'valid client of the job broker' (& $checkJobq)
    attack_ports $checkJobq ([ordered]@{
        'client port of the job broker' = $brokerClients
        'worker port of the job broker' = $brokerWorkers
        'statistics feed of the job broker' = $brokerStatistics
        'control port of the job broker' = $brokerControl
        'control port of the job worker' = $workerControl
    })
    Start-Sleep -Seconds 1
    report 'the job broker counts the frames of a ZMTP 1.0 peer as malformed' ((get_statistic $brokerControl 'malformed') -ge 1)

    # the fleetscope proxy with its live, alerter and durable sockets and the legacy gateway (L091), a valid device
    # publishes through it to a valid subscriber
    $null = start_program $PROXY @('--mode', 'metrics', '--ingest', $WILDCARD, '--public', $WILDCARD, '--alerter', $WILDCARD,
                                   '--durable-input', $WILDCARD, '--durable-output', $WILDCARD, '--legacy', $WILDCARD,
                                   '--interval', '3600', '--control', $WILDCARD) 'proxy'
    $proxyPorts = [ordered]@{
        'ingest port of the fleetscope proxy' = (get_started 'proxy' 'IngestProxy' 1)
        'public port of the fleetscope proxy' = (get_started 'proxy' 'IngestProxy' 2)
        'alerter port of the fleetscope proxy' = (get_started 'proxy' 'IngestProxy' 3)
        'durable input of the fleetscope proxy' = (get_started 'proxy' 'DurableIngest' 1)
        'durable output of the fleetscope proxy' = (get_started 'proxy' 'DurableIngest' 2)
        'legacy gateway of the fleetscope proxy' = (get_started 'proxy' 'LegacyGateway' 1)
        'control port of the fleetscope proxy' = (get_started 'proxy' 'ControlServer' 1)
    }
    if (@($proxyPorts.Values | Where-Object { -not $_ }).Count -gt 0) {
        [Console]::Error.WriteLine('the fleetscope proxy did not start')
        exit 1
    }
    $proxyIngest = $proxyPorts['ingest port of the fleetscope proxy']
    $proxyPublic = $proxyPorts['public port of the fleetscope proxy']
    $proxyControl = $proxyPorts['control port of the fleetscope proxy']

    # check that a subscriber of the public side receives the samples of two devices and that the control endpoint answers
    $checkFleet = {
        $script:programNumber += 1
        $listenName = "listen-$($script:programNumber)"
        $listener = start_program $CLI @('listen', 'sub', $proxyPublic, '--limit', '1', '--seconds', '20') $listenName
        $null = wait_for_endpoint $listenName '^Started Subscriber on '
        $null = run_program $DEVICES @('--devices', '2', '--sensors', '1', '--sites', '1', '--rate', '10', '--live', $proxyIngest,
                                       '--bind', '""', '--durable', '""', '--presence', '""', '--command', '""', '--rollout', '""',
                                       '--announce', '""', '--duration', '2', '--control', '""')
        $null = wait_for_program $listener
        $listened = (Get-Content (Join-Path $WORK_DIRECTORY "$listenName.out") -Raw -ErrorAction SilentlyContinue)
        if ($null -eq $listened) { $listened = '' }
        return (($listened -match '(?m)^received [1-9][0-9]*, ') -and (check_control $proxyControl))
    }
    report 'valid device and subscriber of the fleetscope proxy' (& $checkFleet)
    attack_ports $checkFleet $proxyPorts
    Start-Sleep -Seconds 1
    report 'the fleetscope proxy counts the frames of a ZMTP 1.0 peer as malformed' (((get_statistic $proxyControl 'malformed') -ge 1) -and
                                                                                     ((get_statistic $proxyControl 'durable_malformed') -ge 1))
    report 'the legacy gateway counts the bytes that it skipped' (((get_statistic $proxyControl 'legacy_skipped_bytes') -gt 0) -and
                                                                  ((get_statistic $proxyControl 'legacy_accepted') -ge 8))

    # the arena lobby with its spectator proxy and one room node (L105), two valid bots get placed and play
    $null = start_program $LOBBY @('--endpoint', $WILDCARD, '--spectator-endpoint', $WILDCARD, '--control', $WILDCARD) 'lobby'
    $lobbyEndpoint = get_started 'lobby' 'Lobby' 1
    $lobbySpectators = get_started 'lobby' 'SpectatorProxy' 1
    $lobbyControl = get_started 'lobby' 'ControlServer' 1
    if ((-not $lobbyEndpoint) -or (-not $lobbySpectators) -or (-not $lobbyControl)) {
        [Console]::Error.WriteLine('the arena lobby did not start')
        exit 1
    }
    $null = start_program $ROOM @('--lobby', $lobbyEndpoint, '--endpoint', $WILDCARD, '--snapshot-endpoint', $WILDCARD,
                                  '--spectator-endpoint', $WILDCARD, '--control', $WILDCARD) 'room'
    $roomPorts = [ordered]@{
        'player port of the arena lobby' = $lobbyEndpoint
        'spectator port of the arena lobby' = $lobbySpectators
        'control port of the arena lobby' = $lobbyControl
        'player port of the arena room node' = (get_started 'room' 'RoomServer' 1)
        'snapshot feed of the arena room node' = (get_started 'room' 'RoomSimulation' 1)
        'spectator port of the arena room node' = (get_started 'room' 'RoomSpectators' 1)
        'control port of the arena room node' = (get_started 'room' 'ControlServer' 1)
    }
    if (@($roomPorts.Values | Where-Object { -not $_ }).Count -gt 0) {
        [Console]::Error.WriteLine('the arena room node did not start')
        exit 1
    }
    $roomControl = $roomPorts['control port of the arena room node']

    # check that two bots get a room through the lobby and play, and that both control endpoints answer
    $checkArena = {
        $exitCode = run_program $BOTS @('--lobby', $lobbyEndpoint, '--count', '2', '--seconds', '2', '--control', '""')
        return ($exitCode -eq 0 -and $script:out -match '(?m)^bots: 2 playing 2 gave-up 0 kicked 0 refused 0 ' -and
                (check_control $lobbyControl) -and (check_control $roomControl))
    }
    $null = wait_for_statistic $lobbyControl 'nodes' 1
    report 'valid bots of the arena' (& $checkArena)
    attack_ports $checkArena $roomPorts
    Start-Sleep -Seconds 1
    report 'the arena lobby and room node count the frames of a ZMTP 1.0 peer as malformed' (((get_statistic $lobbyControl 'malformed') -ge 1) -and
                                                                                             ((get_statistic $roomControl 'malformed') -ge 1))

    # the servers of every study still run after all attacks: two shards, the clearing service, the broker, its worker,
    # the proxy, the lobby and the room node
    $running = @($startedProcesses | Where-Object { -not $_.HasExited -and $_.Id -ne 0 })
    report 'the programs run after all attacks' ($running.Count -ge 8)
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
