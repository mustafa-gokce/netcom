#
# deploy_keys.ps1
#
# Install the key files of a netcom service from a source directory into its key directory with owner-only permissions.
#
# The PowerShell twin of tools/deploy_keys.sh. On Windows icacls removes the inherited rights of the key directory and of
# every secret key and ticket key file and grants full control to the user that runs the script only; on Linux and
# macOS it sets 700 and 600 like the shell script. Public key files (NAME.key) get 644 on Linux and macOS and inherit
# the owner-only rights of the key directory on Windows, enough for a service of the same user. An existing file is
# replaced only with --replace, the old secret key is kept as NAME.key_secret.previous until the rotation is over.
# The script prints one line per installed file and never prints a key.
# Every check runs before the first file is written, so a refusal leaves the key directory as it was. A target that
# already holds the same bytes is only tightened, so a second run changes nothing and keeps the previous secret.
# It needs PowerShell 7 (pwsh), the Windows PowerShell 5.1 of the system is too old.
#
# exit codes: 0 done, 1 the file system ignores the permissions, 64 wrong usage, 66 source or key file missing,
#             73 target differs without --replace or is not a plain file, 77 secret key of the source open to others
#
# usage: tools/deploy_keys.ps1 SOURCE_DIRECTORY KEY_DIRECTORY [--name NAME ...] [--ticket-key FILE] [--replace]
#

#Requires -Version 7.0

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# print the usage text
function print_usage {
    Write-Output 'usage: tools/deploy_keys.ps1 SOURCE_DIRECTORY KEY_DIRECTORY [--name NAME ...] [--ticket-key FILE] [--replace]'
    Write-Output '  SOURCE_DIRECTORY  directory with the generated key files, such as the output of netcom_cli keygen'
    Write-Output '  KEY_DIRECTORY     key directory of the service, created owner-only when it does not exist'
    Write-Output '  --name NAME       key pair to install, such as arena_room, repeatable (default every pair of the source)'
    Write-Output '  --ticket-key FILE ticket key file to install owner-only as well'
    Write-Output '  --replace         replace existing files and keep the old secret key as NAME.key_secret.previous'
}

# parse the arguments
$sourceKeyDirectory = ''
$targetKeyDirectory = ''
$names = @()
$ticketKeyFile = ''
$replace = $false
$index = 0
while ($index -lt $args.Count) {
    $argument = [string]$args[$index]
    if ($argument -eq '--help') {
        print_usage
        exit 0
    }
    if ($argument -eq '--name' -or $argument -eq '--ticket-key') {
        if ($index + 1 -ge $args.Count) {
            [Console]::Error.WriteLine("$argument needs a value")
            print_usage
            exit 64
        }
        if ($argument -eq '--name') { $names += [string]$args[$index + 1] } else { $ticketKeyFile = [string]$args[$index + 1] }
        $index += 2
        continue
    }
    if ($argument -eq '--replace') {
        $replace = $true
        $index += 1
        continue
    }
    if ($argument.StartsWith('-')) {
        [Console]::Error.WriteLine("unknown option: $argument")
        print_usage
        exit 64
    }
    if ($sourceKeyDirectory -eq '') {
        $sourceKeyDirectory = $argument
    } elseif ($targetKeyDirectory -eq '') {
        $targetKeyDirectory = $argument
    } else {
        [Console]::Error.WriteLine("unexpected argument: $argument")
        print_usage
        exit 64
    }
    $index += 1
}
if ($sourceKeyDirectory -eq '' -or $targetKeyDirectory -eq '') {
    [Console]::Error.WriteLine('SOURCE_DIRECTORY and KEY_DIRECTORY are needed')
    print_usage
    exit 64
}

# settings
$directoryMode = '700'
$secretMode = '600'
$publicMode = '644'
$secretSuffix = '.key_secret'
$publicSuffix = '.key'
$previousSuffix = '.previous'
$groupAndOtherMask = [Convert]::ToInt32('077', 8)
$onWindows = $IsWindows

# print an error line to the standard error and stop with the code
function fail {
    param([int]$code, [string]$text)
    [Console]::Error.WriteLine("deploy_keys: $text")
    exit $code
}

# get the user that runs the script as the account name that icacls takes
function get_account {
    return [System.Security.Principal.WindowsIdentity]::GetCurrent().Name
}

# set the owner-only permissions of a file or a directory: icacls on Windows, a Unix mode elsewhere
function set_owner_only {
    param([string]$path, [bool]$isDirectory)
    if ($onWindows) {
        $grant = if ($isDirectory) { '(OI)(CI)F' } else { '(F)' }
        $null = & icacls.exe $path '/inheritance:r' '/grant:r' ((get_account) + ':' + $grant)
        if ($LASTEXITCODE -ne 0) { fail 1 "icacls failed for $(Split-Path -Leaf $path)" }
    } else {
        $mode = if ($isDirectory) { '700' } else { '600' }
        [System.IO.File]::SetUnixFileMode($path, [System.IO.UnixFileMode]([Convert]::ToInt32($mode, 8)))
    }
}

# set the mode of a public key file: readable by everybody, writable by the owner
function set_public_readable {
    param([string]$path)
    if (-not $onWindows) {
        [System.IO.File]::SetUnixFileMode($path, [System.IO.UnixFileMode]([Convert]::ToInt32($publicMode, 8)))
    }
}

# get whether a file of the source is readable by others than its owner
function get_readable_by_others {
    param([string]$path)
    if ($onWindows) {
        # a rule for an account other than the user, the system and the administrators that allows reading
        $allowed = @((get_account), 'NT AUTHORITY\SYSTEM', 'BUILTIN\Administrators')
        foreach ($rule in (Get-Acl -LiteralPath $path).Access) {
            $reads = ($rule.FileSystemRights -band [System.Security.AccessControl.FileSystemRights]::ReadData) -ne 0
            if ($rule.AccessControlType -eq 'Allow' -and $reads -and ($allowed -notcontains $rule.IdentityReference.Value)) {
                return $true
            }
        }
        return $false
    }
    $mode = [int][System.IO.File]::GetUnixFileMode($path)
    return (($mode -band $groupAndOtherMask) -ne 0)
}

# get whether the target of an install already holds the bytes of its source
function get_same_bytes {
    param([string]$sourcePath, [string]$targetPath)
    if (-not (Test-Path -LiteralPath $targetPath -PathType Leaf)) {
        return $false
    }
    $sourceBytes = [System.IO.File]::ReadAllBytes($sourcePath)
    $targetBytes = [System.IO.File]::ReadAllBytes($targetPath)
    return [System.Linq.Enumerable]::SequenceEqual($sourceBytes, $targetBytes)
}

# get the text of the permissions of an install for the output line
function get_mode_label {
    param([string]$mode)
    if ($onWindows) { return 'owner-only' }
    return $mode
}

# get the permissions of a file or directory as the text that the install promised
function get_mode_text {
    param([string]$path)
    if ($onWindows) { return 'owner-only' }
    return [Convert]::ToString([int][System.IO.File]::GetUnixFileMode($path), 8)
}

# refuse a secret file of the source that is missing, not a plain file or readable by others
function check_secret_source {
    param([string]$path)
    $item = Get-Item -LiteralPath $path -Force -ErrorAction SilentlyContinue
    if ($null -eq $item -or $item.PSIsContainer -or $item.LinkType) {
        fail 66 "secret key file is missing or not a plain file: $path"
    }
    if (get_readable_by_others $path) {
        fail 77 "secret key file is open to others, generate a new pair: $path"
    }
}

# install one file: write a temporary file, restrict it, keep the old secret as previous when asked, rename into place
function install_file {
    param([string]$sourcePath, [string]$targetName, [string]$mode, [bool]$keepPrevious)
    $targetPath = Join-Path $targetKeyDirectory $targetName

    # a target with the same bytes is only tightened, so a second run keeps the previous secret of a rotation
    if (get_same_bytes $sourcePath $targetPath) {
        if ($mode -eq $publicMode) { set_public_readable $targetPath } else { set_owner_only $targetPath $false }
        Write-Output "unchanged $targetName $(get_mode_label $mode)"
        return
    }
    $temporaryPath = Join-Path $targetKeyDirectory ('.deploy.' + [guid]::NewGuid().ToString('N'))
    $script:temporaryFiles += $temporaryPath
    $null = New-Item -ItemType File -Path $temporaryPath
    if ($mode -eq $publicMode) { set_public_readable $temporaryPath } else { set_owner_only $temporaryPath $false }
    [System.IO.File]::WriteAllBytes($temporaryPath, [System.IO.File]::ReadAllBytes($sourcePath))

    # the old secret stays as NAME.key_secret.previous until the rotation is over
    if ((Test-Path -LiteralPath $targetPath) -and $keepPrevious) {
        $previousPath = $targetPath + $previousSuffix
        $previousTemporary = Join-Path $targetKeyDirectory ('.deploy.' + [guid]::NewGuid().ToString('N'))
        $script:temporaryFiles += $previousTemporary
        $null = New-Item -ItemType File -Path $previousTemporary
        set_owner_only $previousTemporary $false
        [System.IO.File]::WriteAllBytes($previousTemporary, [System.IO.File]::ReadAllBytes($targetPath))
        Move-Item -LiteralPath $previousTemporary -Destination $previousPath -Force
        Write-Output "kept $targetName$previousSuffix $(get_mode_label $secretMode)"
    }
    Move-Item -LiteralPath $temporaryPath -Destination $targetPath -Force
    Write-Output "installed $targetName $(get_mode_label $mode)"
}

# remove the temporary files that an interrupted run left behind
$script:temporaryFiles = @()
function cleanup {
    foreach ($temporary in $script:temporaryFiles) {
        Remove-Item -LiteralPath $temporary -Force -ErrorAction SilentlyContinue
    }
}

# the source must be a directory that is not the key directory
if (-not (Test-Path -LiteralPath $sourceKeyDirectory -PathType Container)) {
    fail 66 "source directory does not exist: $sourceKeyDirectory"
}
if ((Test-Path -LiteralPath $targetKeyDirectory -PathType Container) -and
    ((Resolve-Path -LiteralPath $sourceKeyDirectory).Path -eq (Resolve-Path -LiteralPath $targetKeyDirectory).Path)) {
    fail 64 'source directory and key directory are the same directory'
}

# find the key pairs of the source when no name is given: every secret key file is a pair
if ($names.Count -eq 0) {
    foreach ($candidate in (Get-ChildItem -LiteralPath $sourceKeyDirectory -Filter ('*' + $secretSuffix) -File)) {
        $names += $candidate.Name.Substring(0, $candidate.Name.Length - $secretSuffix.Length)
    }
}
if ($names.Count -eq 0 -and $ticketKeyFile -eq '') {
    fail 66 "no key pair found in $sourceKeyDirectory"
}

# check every file before the first one is written
$plan = @()
foreach ($name in $names) {
    if ($name -notmatch '^[A-Za-z0-9_-]+$') {
        fail 64 "name holds a character outside letters, digits, minus and underscore: $name"
    }
    $secretPath = Join-Path $sourceKeyDirectory ($name + $secretSuffix)
    check_secret_source $secretPath
    $plan += , @($secretPath, ($name + $secretSuffix), $secretMode, $true)
    $publicPath = Join-Path $sourceKeyDirectory ($name + $publicSuffix)
    $publicItem = Get-Item -LiteralPath $publicPath -Force -ErrorAction SilentlyContinue
    if ($null -eq $publicItem -or $publicItem.PSIsContainer -or $publicItem.LinkType) {
        fail 66 "public key file is missing or not a plain file: $publicPath"
    }
    $plan += , @($publicPath, ($name + $publicSuffix), $publicMode, $false)
}
if ($ticketKeyFile -ne '') {
    check_secret_source $ticketKeyFile
    $plan += , @($ticketKeyFile, (Split-Path -Leaf $ticketKeyFile), $secretMode, $true)
}
foreach ($entry in $plan) {
    $targetPath = Join-Path $targetKeyDirectory $entry[1]
    $targetItem = Get-Item -LiteralPath $targetPath -Force -ErrorAction SilentlyContinue
    if ($null -ne $targetItem -and ($targetItem.PSIsContainer -or $targetItem.LinkType)) {
        fail 73 "$($entry[1]) in $targetKeyDirectory is not a plain file"
    }
    if ($null -ne $targetItem -and -not $replace -and -not (get_same_bytes $entry[0] $targetPath)) {
        fail 73 "$($entry[1]) exists in $targetKeyDirectory with other bytes, use --replace to rotate it"
    }
}

# create the key directory owner-only, an existing one is tightened
try {
    if (-not (Test-Path -LiteralPath $targetKeyDirectory -PathType Container)) {
        $null = New-Item -ItemType Directory -Path $targetKeyDirectory
    }
    set_owner_only $targetKeyDirectory $true

    # install the files, secret keys first
    foreach ($entry in $plan) {
        install_file $entry[0] $entry[1] $entry[2] $entry[3]
    }

    # check the permissions that the install left, a file system that ignores them is an error
    if (-not $onWindows) {
        if ((get_mode_text $targetKeyDirectory) -ne $directoryMode) {
            fail 1 'the key directory is not 700: the file system ignores the mode'
        }
        foreach ($entry in $plan) {
            $installedMode = get_mode_text (Join-Path $targetKeyDirectory $entry[1])
            if ($installedMode -ne $entry[2]) {
                fail 1 "permissions of $($entry[1]) are $installedMode, expected $($entry[2])"
            }
        }
    }
} finally {
    cleanup
}
