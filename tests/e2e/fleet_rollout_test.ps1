#
# fleet_rollout_test.ps1
#
# End-to-end test of the firmware rollout of the fleet case study with real processes on 127.0.0.1.
#
# The PowerShell twin of tests/e2e/fleet_rollout_test.sh for Windows, it builds nothing either.
# It writes the same 4 MB test image, runs the same two rollouts through tools/hostile_relay.py and enrols and revokes
# a device the same way.
# It prints the same "invariant,fleet,NAME,ok|FAILED,DETAIL" lines as the shell script.
# It needs PowerShell 7 (pwsh), the Windows PowerShell 5.1 of the system is too old.
# Start-Process drops an empty argument, so an empty option value is passed as "".
#
# usage: tests/e2e/fleet_rollout_test.ps1 [build directory] [--devices N] [--seed N]
#

#Requires -Version 7.0

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# settings with overridable defaults
$SOURCE_DIRECTORY = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$BUILD_DIRECTORY = if ($env:BUILD_DIRECTORY) { $env:BUILD_DIRECTORY } else { Join-Path $SOURCE_DIRECTORY 'build' }
$TIMEOUT_SECONDS = if ($env:TIMEOUT_SECONDS) { [int]$env:TIMEOUT_SECONDS } else { 300 }
$DEVICE_COUNT = '20'
$SEED = '1'

# print the usage text
function print_usage {
    Write-Output 'usage: tests/e2e/fleet_rollout_test.ps1 [build directory] [--devices N] [--seed N]'
    Write-Output "  build directory  CMake build directory with the netcom_fleet programs (default $BUILD_DIRECTORY)"
    Write-Output "  --devices N      simulated devices of the rollout, at least 2 (default $DEVICE_COUNT)"
    Write-Output "  --seed N         seed of the image, the devices and the relay (default $SEED)"
    Write-Output "  TIMEOUT_SECONDS  stops the whole run after that time (default $TIMEOUT_SECONDS)"
}

# read the arguments
$index = 0
while ($index -lt $args.Count) {
    $argument = [string]$args[$index]
    switch ($argument) {
        '--help' { print_usage; exit 0 }
        '--devices' { $DEVICE_COUNT = [string]$args[$index + 1]; $index += 2; continue }
        '--seed' { $SEED = [string]$args[$index + 1]; $index += 2; continue }
        default {
            if ($argument.StartsWith('-')) {
                [Console]::Error.WriteLine("unexpected argument: $argument")
                print_usage
                exit 64
            }
            $BUILD_DIRECTORY = $argument
            $index += 1
        }
    }
}

# the numbers are whole numbers, two waves need a device in each
if ($DEVICE_COUNT -notmatch '^[0-9]+$' -or $SEED -notmatch '^[0-9]+$' -or [int]$DEVICE_COUNT -lt 2) {
    [Console]::Error.WriteLine('the device count is a whole number of at least 2 and the seed a whole number')
    print_usage
    exit 64
}
$DEVICES_TOTAL = [int]$DEVICE_COUNT

$BUILD_DIRECTORY = (Resolve-Path $BUILD_DIRECTORY).Path
$EXECUTABLE_SUFFIX = if ($IsWindows) { '.exe' } else { '' }
$DEVICES = Join-Path $BUILD_DIRECTORY "netcom_fleet_devices$EXECUTABLE_SUFFIX"
$PROXY = Join-Path $BUILD_DIRECTORY "netcom_fleet_proxy$EXECUTABLE_SUFFIX"
$ADMIN = Join-Path $BUILD_DIRECTORY "netcom_fleet_admin$EXECUTABLE_SUFFIX"
$ALERTER = Join-Path $BUILD_DIRECTORY "netcom_fleet_alerter$EXECUTABLE_SUFFIX"
$CDEVICE = Join-Path $BUILD_DIRECTORY "netcom_fleet_cdevice$EXECUTABLE_SUFFIX"
$CLI = Join-Path $BUILD_DIRECTORY "netcom_cli$EXECUTABLE_SUFFIX"
$RELAY = Join-Path $SOURCE_DIRECTORY 'tools/hostile_relay.py'
foreach ($program in @($DEVICES, $PROXY, $ADMIN, $ALERTER, $CDEVICE, $CLI)) {
    if (-not (Test-Path $program)) {
        [Console]::Error.WriteLine("$program is not built")
        exit 1
    }
}
$PYTHON = if (Get-Command python3 -ErrorAction SilentlyContinue) { 'python3' } elseif (Get-Command python -ErrorAction SilentlyContinue) { 'python' } else { $null }
if (-not $PYTHON) {
    [Console]::Error.WriteLine('python3 is needed')
    exit 1
}
$WORK_DIRECTORY = Join-Path ([System.IO.Path]::GetTempPath()) "fleet-rollout-test-$PID"
New-Item -ItemType Directory -Path $WORK_DIRECTORY | Out-Null
$IMAGE = Join-Path $BUILD_DIRECTORY 'firmware-2.1.bin'
$IMAGE_SIZE = 4 * 1024 * 1024
$PLAN = 'canary:site1,waves:site2..site2'
$SITE_COUNT = 2
$HALT_WAVE_TIMEOUT_SECONDS = 15
$CDEVICE_SAMPLE_COUNT = 20
$CDEVICE_SENSOR_COUNT = 4
$LOOPBACK = '127.0.0.1'
$EMPTY = '""'
$WAVE_PATTERN = '^(canary|wave [0-9]+): devices ([0-9]+), updated ([0-9]+), resumed ([0-9]+), failed ([0-9]+), bytes ([0-9]+), time ([0-9.]+) s(, timed out)?(, halted)?$'
$failedCount = 0
$startedProcesses = @()
$stopwatch = [System.Diagnostics.Stopwatch]::StartNew()

# report an invariant as the line that the shell script prints too
function invariant([string] $name, [bool] $passed, [string] $detail) {
    if ($passed) {
        Write-Output "invariant,fleet,$name,ok,$detail"
    } else {
        Write-Output "invariant,fleet,$name,FAILED,$detail"
        $script:failedCount += 1
    }
}

# get the text yes or no of a truth value, as the shell script prints it
function yes_no([bool] $value) {
    if ($value) { return 'yes' }
    return 'no'
}

# get a free port, the port is free when the script asks and the program binds it right after
function pick_port() {
    $listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
    $listener.Start()
    $port = $listener.LocalEndpoint.Port
    $listener.Stop()
    return $port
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

# wait until the output of a program holds the Started line of a class and expose its endpoint
function started_endpoint([string] $name, [string] $class) {
    $file = Join-Path $WORK_DIRECTORY "$name.out"
    $pattern = "^Started $class on tcp://127\.0\.0\.1:[0-9]+$"
    for ($attempt = 0; $attempt -lt 200; $attempt += 1) {
        $matchedLine = Get-Content $file -ErrorAction SilentlyContinue | Where-Object { $_ -match $pattern } | Select-Object -First 1
        if ($matchedLine) {
            return ($matchedLine -replace '^Started [A-Za-z]+ on ', '')
        }
        Start-Sleep -Milliseconds 100
    }
    return $null
}

# stop a program through its control endpoint and wait for it
function stop_program([string] $endpoint, $process) {
    & $CLI control $endpoint stop *> $null
    if (-not $process.WaitForExit(10000)) {
        Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
    }
}

# get the wave lines of a run
function wave_lines([string] $name) {
    return @(Get-Content (Join-Path $WORK_DIRECTORY "$name-admin.out") -ErrorAction SilentlyContinue | Where-Object { $_ -match $WAVE_PATTERN })
}

# get the sum of a field of the wave lines of a run, the fields are 2 devices, 3 updated, 4 resumed, 5 failed, 6 bytes
function wave_sum([string] $name, [int] $field) {
    $sum = [int64]0
    foreach ($line in (wave_lines $name)) {
        $sum += [int64]([regex]::Match($line, $WAVE_PATTERN).Groups[$field].Value)
    }
    return $sum
}

# run a rollout: admin, relay on the rollout path and fresh devices, get the exit code of the admin
function run_rollout([string] $name, [string] $relayProfile, [string] $rolloutId, [string] $version, [string] $haltAt, [string] $waveTimeout) {
    $rolloutPort = pick_port
    $commandPort = pick_port

    # the admin binds the ROUTER and announces through the proxy
    $adminProcess = start_program $ADMIN @('rollout', '--image', $IMAGE, '--firmware', $version, '--plan', $PLAN, '--halt-at', $haltAt,
                                   '--rollout-id', $rolloutId, '--rollout', "tcp://${LOOPBACK}:$rolloutPort",
                                   '--announce', "tcp://${LOOPBACK}:$script:proxyIngest", '--wave-timeout', $waveTimeout,
                                   '--control', "tcp://${LOOPBACK}:*") "$name-admin"
    if (-not (started_endpoint "$name-admin" 'RolloutServer')) { throw "the $name admin did not start" }

    # the devices fetch through the hostile relay, the samples and the announcements take the proxy
    $relayProcess = start_program $PYTHON @('-u', $RELAY, '--target', "${LOOPBACK}:$rolloutPort", '--listen', "${LOOPBACK}:0",
                                     '--profile', $relayProfile, '--seed', $SEED, '--log', (Join-Path $WORK_DIRECTORY "$name-relay.log")) "$name-relay"
    $relayEndpoint = started_endpoint "$name-relay" 'HostileRelay'
    if (-not $relayEndpoint) { throw "the $name relay did not start" }
    $devicesProcess = start_program $DEVICES @('--devices', $DEVICE_COUNT, '--sensors', '1', '--sites', "$SITE_COUNT", '--rate', '1',
                                       '--seed', $SEED, '--dropout-chance', '0', '--firmware', '1.0.0',
                                       '--live', "tcp://${LOOPBACK}:$script:proxyIngest", '--bind', $EMPTY, '--durable', $EMPTY,
                                       '--presence', $EMPTY, '--command', "tcp://${LOOPBACK}:$commandPort", '--rollout', $relayEndpoint,
                                       '--announce', "tcp://${LOOPBACK}:$script:proxyPublic", '--control', "tcp://${LOOPBACK}:*") "$name-devices"
    $devicesControl = started_endpoint "$name-devices" 'ControlServer'
    if (-not $devicesControl) { throw "the $name devices did not start" }

    # the admin ends the rollout on its own, complete or halted, within the time that is left
    $leftMilliseconds = [math]::Max(0, $TIMEOUT_SECONDS * 1000 - [int64]$stopwatch.ElapsedMilliseconds)
    $exitCode = -1
    if ($adminProcess.WaitForExit([int]$leftMilliseconds)) {
        $exitCode = $adminProcess.ExitCode
    } else {
        [Console]::Error.WriteLine("fleet_rollout_test: timeout after $TIMEOUT_SECONDS s")
        Stop-Process -Id $adminProcess.Id -Force -ErrorAction SilentlyContinue
    }
    stop_program $devicesControl $devicesProcess
    Stop-Process -Id $relayProcess.Id -Force -ErrorAction SilentlyContinue
    return $exitCode
}

try {
    # the image of the rollout, the same bytes for a seed, and its hash as the devices compute it
    & $PYTHON -c 'import random, sys; size = int(sys.argv[2]); open(sys.argv[3], "wb").write(random.Random(int(sys.argv[1])).getrandbits(8 * size).to_bytes(size, "little"))' `
        $SEED "$IMAGE_SIZE" $IMAGE
    $imageHash = (& $PYTHON -c 'import hashlib, sys; print(hashlib.blake2b(open(sys.argv[1], "rb").read(), digest_size=32).hexdigest())' $IMAGE | Out-String).Trim()

    # enrol a device, its line holds its public key and the record never holds its secret key, then revoke it
    $keyDirectory = Join-Path $WORK_DIRECTORY 'keys'
    $allowList = Join-Path $keyDirectory 'allow-list.txt'
    New-Item -ItemType Directory -Path $keyDirectory | Out-Null
    & $CLI keygen --directory $keyDirectory --name fleet-proxy *> $null
    $keygenExit = $LASTEXITCODE
    & $ADMIN enrol site1.dev0042 --keys $keyDirectory --allow-list $allowList > (Join-Path $WORK_DIRECTORY 'enrol.out') 2> (Join-Path $WORK_DIRECTORY 'enrol.err')
    $enrolExit = $LASTEXITCODE
    $devicePublicKey = Get-Content (Join-Path $keyDirectory 'site1_dev0042.key') -TotalCount 1 -ErrorAction SilentlyContinue
    $deviceSecretKey = @(Get-Content (Join-Path $keyDirectory 'site1_dev0042.key_secret') -TotalCount 2 -ErrorAction SilentlyContinue) | Select-Object -Skip 1
    $allowLines = @(Get-Content $allowList -ErrorAction SilentlyContinue)
    $enrolled = [bool]$devicePublicKey -and ($allowLines -ccontains "device site1.dev0042 $devicePublicKey")
    $enrolText = Get-Content (Join-Path $WORK_DIRECTORY 'enrol.out') -Raw -ErrorAction SilentlyContinue
    $secretPrinted = -not $deviceSecretKey -or ($null -ne $enrolText -and $enrolText.Contains([string]$deviceSecretKey))
    & $ADMIN revoke site1.dev0042 --keys $keyDirectory --allow-list $allowList *> $null
    $revokeExit = $LASTEXITCODE
    $revoked = -not (@(Get-Content $allowList -ErrorAction SilentlyContinue) | Where-Object { $_.Contains('site1.dev0042') })
    & $ADMIN revoke site1.dev0042 --keys $keyDirectory --allow-list $allowList *> $null
    $secondRevokeExit = $LASTEXITCODE

    # the device in C with its enrolled key, a proxy with keys and an alerter whose limits every value is above
    & $CLI keygen --directory $keyDirectory --name alerter *> $null
    $alerterKey = Get-Content (Join-Path $keyDirectory 'alerter.key') -TotalCount 1
    Add-Content -Path $allowList -Value "consumer alerter alerter $alerterKey `"`""
    & $ADMIN enrol site9.dev0001 --keys $keyDirectory --allow-list $allowList *> $null
    $rulesFile = Join-Path $WORK_DIRECTORY 'cdevice-rules.txt'
    Set-Content -Path $rulesFile -Value @('temp', 'hum', 'pres', 'volt' | ForEach-Object { "threshold site9 $_ above -20 -10" })
    $secureIngest = pick_port
    $secureAlerter = pick_port
    $secureProxyProcess = start_program $PROXY @('--mode', 'metrics', '--ingest', "tcp://${LOOPBACK}:$secureIngest", '--public', "tcp://${LOOPBACK}:*",
                                                 '--alerter', "tcp://${LOOPBACK}:$secureAlerter", '--capture', $EMPTY, '--durable-input', $EMPTY,
                                                 '--durable-output', $EMPTY, '--keys', $keyDirectory, '--allow-list', $allowList,
                                                 '--control', "tcp://${LOOPBACK}:*") 'secure-proxy'
    $secureProxyControl = started_endpoint 'secure-proxy' 'ControlServer'
    if (-not $secureProxyControl) { throw 'the secured proxy did not start' }
    $alerterProcess = start_program $ALERTER @('--rules', $rulesFile, '--feed', "tcp://${LOOPBACK}:$secureAlerter", '--keys', $keyDirectory,
                                               '--control', "tcp://${LOOPBACK}:*") 'cdevice-alerter'
    $alerterControl = started_endpoint 'cdevice-alerter' 'ControlServer'
    if (-not $alerterControl) { throw 'the alerter did not start' }
    $cdeviceProcess = start_program $CDEVICE @('--name', 'site9.dev0001', '--live', "tcp://${LOOPBACK}:$secureIngest", '--keys', $keyDirectory,
                                               '--rate', '10', '--count', "$CDEVICE_SAMPLE_COUNT") 'cdevice'
    $cdeviceExit = if ($cdeviceProcess.WaitForExit(60000)) { $cdeviceProcess.ExitCode } else { -1 }
    & $CDEVICE --name c-device-1 *> $null
    $wrongNameExit = $LASTEXITCODE
    Start-Sleep -Milliseconds 500
    stop_program $alerterControl $alerterProcess
    stop_program $secureProxyControl $secureProxyProcess
    $cdeviceSummary = Get-Content (Join-Path $WORK_DIRECTORY 'cdevice.out') -ErrorAction SilentlyContinue | Where-Object { $_.StartsWith('summary ') } | Select-Object -First 1
    $alerterLines = @(Get-Content (Join-Path $WORK_DIRECTORY 'cdevice-alerter.out') -ErrorAction SilentlyContinue)
    $cdeviceTopics = @($alerterLines | Where-Object { $_ -match '^ALERT site9\.dev0001\.(temp|hum|pres|volt) ' } | ForEach-Object { $_.Split(' ')[1] } | Sort-Object -Unique).Count
    $cdeviceGaps = ($alerterLines | Where-Object { $_ -match '^gaps: [0-9]+$' } | Select-Object -First 1) -replace '^gaps: ', ''

    # the proxy carries the samples of the devices and the announcements of the rollouts
    $proxyIngest = pick_port
    $proxyPublic = pick_port
    $proxyProcess = start_program $PROXY @('--mode', 'metrics', '--ingest', "tcp://${LOOPBACK}:$proxyIngest", '--public', "tcp://${LOOPBACK}:$proxyPublic",
                                    '--alerter', $EMPTY, '--capture', $EMPTY, '--durable-input', $EMPTY, '--durable-output', $EMPTY,
                                    '--control', "tcp://${LOOPBACK}:*") 'proxy'
    $proxyControl = started_endpoint 'proxy' 'ControlServer'
    if (-not $proxyControl) { throw 'the proxy did not start' }

    # the rollout through the flaky link may lose any number of devices, so it never halts
    $flakyExit = run_rollout 'flaky' 'flaky' '1' '2.1.0' '100%' '600'

    # the forced halt: the slow link starves the canary, its devices count as failed at the short wave timeout
    $haltExit = run_rollout 'halt' 'slow' '2' '2.1.0' '5%' "$HALT_WAVE_TIMEOUT_SECONDS"
    stop_program $proxyControl $proxyProcess

    # the numbers of the runs
    $flakyLines = @(Get-Content (Join-Path $WORK_DIRECTORY 'flaky-admin.out') -ErrorAction SilentlyContinue)
    $manifestLine = $flakyLines | Where-Object { $_ -match '^manifest: ' } | Select-Object -First 1
    $manifestHash = if ($manifestLine -and $manifestLine -match ' hash ([0-9A-Fa-f]+)$') { $Matches[1].ToLowerInvariant() } else { '' }
    $manifestSize = if ($manifestLine -and $manifestLine -match ', ([0-9]+) bytes, ') { $Matches[1] } else { '' }
    $flakyWaves = @(wave_lines 'flaky').Count
    $flakyDevices = wave_sum 'flaky' 2
    $flakyUpdated = wave_sum 'flaky' 3
    $flakyResumed = wave_sum 'flaky' 4
    $flakyFailed = wave_sum 'flaky' 5
    $flakyBytes = wave_sum 'flaky' 6
    $flakyResets = @(Get-Content (Join-Path $WORK_DIRECTORY 'flaky-relay.log') -ErrorAction SilentlyContinue | Where-Object { $_.Contains('"event": "reset"') }).Count
    $haltLines = @(wave_lines 'halt')
    $haltAdminLines = @(Get-Content (Join-Path $WORK_DIRECTORY 'halt-admin.out') -ErrorAction SilentlyContinue)
    $haltWaves = $haltLines.Count
    $haltFailed = wave_sum 'halt' 5
    $canaryDevices = [math]::Floor(($DEVICES_TOTAL + $SITE_COUNT - 1) / $SITE_COUNT)
    $hashMatches = $manifestHash -eq $imageHash

    # the invariant lines, the same as the shell script prints
    $passed = $keygenExit -eq 0 -and $enrolExit -eq 0 -and $enrolled -and -not $secretPrinted -and $revokeExit -eq 0 -and $revoked -and $secondRevokeExit -eq 1
    invariant 'enrol and revoke' $passed "enrol_exit=$enrolExit enrolled=$(yes_no $enrolled) secret_printed=$(yes_no $secretPrinted) revoke_exit=$revokeExit revoked=$(yes_no $revoked) second_revoke_exit=$secondRevokeExit"

    $passed = $cdeviceExit -eq 0 -and $cdeviceTopics -eq $CDEVICE_SENSOR_COUNT -and $cdeviceGaps -eq '0' -and $wrongNameExit -eq 64 `
        -and $cdeviceSummary -ceq "summary device=site9.dev0001 sent=$($CDEVICE_SAMPLE_COUNT * $CDEVICE_SENSOR_COUNT) refused=0"
    invariant 'device in C with keys' $passed "exit=$cdeviceExit topics=$cdeviceTopics gaps=$cdeviceGaps wrong_name_exit=$wrongNameExit $cdeviceSummary"

    $passed = $flakyExit -eq 0 -and $flakyWaves -eq 2 -and ($flakyLines -ccontains 'rollout complete')
    invariant 'rollout completed both waves' $passed "exit=$flakyExit waves=$flakyWaves"

    $passed = $flakyDevices -eq $DEVICES_TOTAL -and ($flakyUpdated + $flakyFailed) -eq $DEVICES_TOTAL
    invariant 'every device updated or failed' $passed "devices=$flakyDevices updated=$flakyUpdated failed=$flakyFailed resumed=$flakyResumed"

    $passed = $hashMatches -and $manifestSize -eq "$IMAGE_SIZE" -and $flakyUpdated -gt 0 -and $flakyBytes -ge ($flakyUpdated * $IMAGE_SIZE)
    invariant 'hash verified' $passed "size=$manifestSize hash_matches=$(yes_no $hashMatches) updated=$flakyUpdated bytes=$flakyBytes"

    $passed = $flakyResets -gt 0
    invariant 'flaky link reset' $passed "resets=$flakyResets"

    $passed = $haltExit -eq 1 -and $haltWaves -eq 1 -and $haltLines[0].StartsWith('canary:') -and $haltLines[0].EndsWith(', timed out, halted') `
        -and ($haltAdminLines -ccontains 'halted at canary') -and (wave_sum 'halt' 2) -le $canaryDevices -and $haltFailed -gt 0
    invariant 'forced halt' $passed "exit=$haltExit waves=$haltWaves failed=$haltFailed"
} finally {
    # stop the programs that are still running and remove the work directory
    foreach ($process in $startedProcesses) {
        if (-not $process.HasExited) {
            Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
        }
    }
    Remove-Item -Recurse -Force $WORK_DIRECTORY -ErrorAction SilentlyContinue
}
if ($failedCount -gt 0) {
    [Console]::Error.WriteLine("$failedCount invariants failed")
    exit 1
}
exit 0
