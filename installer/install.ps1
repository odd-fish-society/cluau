# cluau's installer for Windows: downloads a release, checks it against the
# release's SHA256SUMS (and that file's signature), installs `cluau` for the
# current user and puts it on the user's PATH. No administrator rights are
# needed.
#
#   irm https://github.com/odd-fish-society/cluau/releases/latest/download/install.ps1 | iex
#   & ([scriptblock]::Create((irm https://github.com/odd-fish-society/cluau/releases/latest/download/install.ps1))) -Uninstall
#   powershell -ExecutionPolicy Bypass -File .\install.ps1 [-Version vX.Y.Z] [-InstallDir <dir>] [-NoModifyPath] [-AssociateFiles] [-AddToPathExt] [-Uninstall]
#
# (Windows runs a downloaded script file only when the execution policy
# allows it: -ExecutionPolicy Bypass, or the scriptblock form, which takes
# the options too.) The command goes to <InstallDir>\bin (InstallDir is
# %LOCALAPPDATA%\Programs\cluau unless -InstallDir names another), the guides
# and the licences to <InstallDir>\doc. -AddToPathExt (which implies -AssociateFiles) adds
# .CLUAU to the user's PATHEXT, so a script on PATH runs by its name alone
# (`deploy` for deploy.cluau) in cmd.exe and PowerShell; -Uninstall takes it
# out again. -AssociateFiles also opens .cluau files with cluau
# (double-click, or `script.cluau` typed in cmd.exe), for the current user.
#
# The environment can stand in for the options when the script is piped to
# iex: CLUAU_VERSION, CLUAU_INSTALL_DIR. CLUAU_REPOSITORY is the repository
# the releases come from (its web address: https://github.com/odd-fish-society/cluau
# unless it names another, such as a Forgejo or Gitea server's), whose API
# gives the latest release. CLUAU_DOWNLOAD_URL replaces a release's
# download address (a URL or a local directory holding the release's
# files), for mirrors and for testing a release before it is published.
#
# Releases from 0.34.0 on are signed: SHA256SUMS.minisig is a minisign
# signature of SHA256SUMS by one of the release keys below, checked with
# minisign when it is installed (Windows has no Ed25519 of its own to
# check it with); without minisign, the installer says so and goes by the
# checksum alone. CLUAU_RELEASE_KEYS (minisign public keys, separated by
# spaces) are trusted in place of these. A release from before 0.34.0 has
# no signature: it is installed (on its checksum alone, with a warning) only
# when it is named with -Version, never as the latest.

param(
    [string]$Version = $(if ($env:CLUAU_VERSION) { $env:CLUAU_VERSION } else { 'latest' }),
    [string]$InstallDir = $(if ($env:CLUAU_INSTALL_DIR) { $env:CLUAU_INSTALL_DIR } else { Join-Path $env:LOCALAPPDATA 'Programs\cluau' }),
    [switch]$NoModifyPath,
    [switch]$AssociateFiles,
    [switch]$AddToPathExt,
    [switch]$Uninstall
)

# The installer runs in a scope of its own: piped to iex, a script runs in
# the caller's, and its variables and $ErrorActionPreference would stay in
# the user's session. Its parameters, which are variables there, go when it
# ends.
try {
& {
    $ErrorActionPreference = 'Stop'
    $ProgressPreference = 'SilentlyContinue' # Invoke-WebRequest is far slower drawing its progress bar
    $Repository = if ($env:CLUAU_REPOSITORY) { $env:CLUAU_REPOSITORY.TrimEnd('/') } else { 'https://github.com/odd-fish-society/cluau' }
    # owner/name are the address's last two parts; the server is what comes
    # before them (a Forgejo or Gitea server may live under a path of its own).
    $NameAt = $Repository.LastIndexOf('/')
    $OwnerAt = if ($NameAt -gt 0) { $Repository.LastIndexOf('/', $NameAt - 1) } else { -1 }
    if ($OwnerAt -lt 0) { throw "cluau: CLUAU_REPOSITORY is not a repository's address (https://host/owner/name): $Repository" }
    $Repo = $Repository.Substring($OwnerAt + 1) # owner/name
    $Server = $Repository.Substring(0, $OwnerAt) # https://host, or https://host/path
    $BinDir = Join-Path $InstallDir 'bin'
    $DocDir = Join-Path $InstallDir 'doc'
    # The documents a release holds, installed in $DocDir.
    $Docs = 'README.md', 'LICENSE', 'THIRD_PARTY_NOTICES.md', 'syntax.md', 'scripting.md'
    # The file association, under HKEY_CURRENT_USER.
    $FileTypeKey = 'Software\Classes\.cluau'
    $ProgIdKey = 'Software\Classes\cluau.script'
    $ProgId = 'cluau.script'
    # The release keys, as installer/release-keys.pub has them (a test checks
    # that they match).
    $ReleaseKeys = if ($null -ne $env:CLUAU_RELEASE_KEYS) { $env:CLUAU_RELEASE_KEYS } else { @'
RWQBr3xfCb8A/i1eiFedWHHCz4NetYI9ok4cXDXXqyN9ZOLeo1eq30cD
RWSSR+4apzKIzwmg3BteW5k39DoO6uD65LamUlAngfyEXS1irNt1zVJZ
'@ }
    # The first release that is signed: an earlier one installs on its checksum
    # alone.
    $SignedSince = [version]'0.34.0'

    function Say([string]$Message) { Write-Host "cluau: $Message" }
    function Fail([string]$Message) { throw "cluau: $Message" }

    # The user's PATH entries, without empty ones, read from the registry as
    # written: an entry such as %USERPROFILE%\bin keeps its variable.
    function Get-UserPath {
        $key = Get-Item 'HKCU:\Environment'
        $value = $key.GetValue('Path', '', 'DoNotExpandEnvironmentNames')
        if (-not $value) { return @() }
        return @($value -split ';' | Where-Object { $_ -ne '' })
    }

    function Set-UserPath([string[]]$Entries) {
        Set-ItemProperty -Path 'HKCU:\Environment' -Name 'Path' -Value ($Entries -join ';') -Type ExpandString
        # Setting (then clearing) a variable through .NET tells running programs,
        # Explorer among them, that the environment changed.
        [Environment]::SetEnvironmentVariable('CLUAU_INSTALLER', '1', 'User')
        [Environment]::SetEnvironmentVariable('CLUAU_INSTALLER', $null, 'User')
    }

    function Test-InPath([string]$Entry, [string]$Dir) {
        return (Test-SameDir $Entry $Dir) -or (Test-SameDir ([Environment]::ExpandEnvironmentVariables($Entry)) $Dir)
    }

    function Test-SameDir([string]$A, [string]$B) {
        return $A.TrimEnd('\') -ieq $B.TrimEnd('\')
    }

    # A free name to rename a command aside to (a running cluau.exe cannot be
    # removed or overwritten, but it can be renamed): one left from an earlier
    # update while it ran keeps its name.
    function Get-OldName([string]$Path) {
        $old = "$Path.old"
        for ($n = 1; (Test-Path $old); $n++) { $old = "$Path.$n.old" }
        return $old
    }

    # Earlier commands renamed aside (cluau.exe.old, cluau.exe.<n>.old), removed
    # when they are no longer running.
    function Remove-OldCommands {
        Get-ChildItem -Force -Path $BinDir -Filter 'cluau.exe*.old' -ErrorAction SilentlyContinue |
            ForEach-Object { Remove-Item -Force $_.FullName -ErrorAction SilentlyContinue }
        # And a new command an interrupted `cluau upgrade` left beside it.
        Get-ChildItem -Force -Path $BinDir -Filter 'cluau.new*.exe' -ErrorAction SilentlyContinue |
            ForEach-Object { Remove-Item -Force $_.FullName -ErrorAction SilentlyContinue }
    }

    # What `cluau --version` prints, or $null with the reason in $RunError.Text
    # when the program does not run here.
    $RunError = @{ Text = '' }
    function Get-CommandVersion([string]$Path) {
        $RunError.Text = ''
        # Its error output is collected, not raised (in this function only).
        $ErrorActionPreference = 'Continue'
        try {
            $output = & $Path --version 2>&1
            $code = $LASTEXITCODE
        } catch {
            $RunError.Text = $_.Exception.Message
            return $null
        }
        if ($code -ne 0) {
            $text = (@($output) | ForEach-Object { "$_" }) -join "`n"
            # A program Windows cannot start ends with an NTSTATUS (0xC0000135:
            # a DLL it needs is missing), clearer in hexadecimal.
            $status = if ($code -lt 0) { '0x{0:X8}' -f $code } else { "$code" }
            $RunError.Text = "exit status $status$(if ($text) { ": $text" })"
            return $null
        }
        return "$output".Trim()
    }

    # PATHEXT: a user's value replaces the machine's (it is not added to it), so
    # the user's is the machine's with .CLUAU after it.
    function Add-PathExt {
        $current = [Environment]::GetEnvironmentVariable('PATHEXT', 'User')
        if (-not $current) { $current = [Environment]::GetEnvironmentVariable('PATHEXT', 'Machine') }
        $entries = @($current -split ';' | Where-Object { $_ -ne '' })
        if ($entries -inotcontains '.CLUAU') {
            [Environment]::SetEnvironmentVariable('PATHEXT', (($entries + '.CLUAU') -join ';'), 'User')
            $env:PATHEXT = "$env:PATHEXT;.CLUAU"
            Say 'added .CLUAU to your PATHEXT: a script on PATH runs by its name (in a new terminal)'
        }
    }

    function Remove-PathExt {
        $current = [Environment]::GetEnvironmentVariable('PATHEXT', 'User')
        if (-not $current) { return }
        $entries = @($current -split ';' | Where-Object { $_ -ne '' -and $_ -ine '.CLUAU' })
        $machine = [Environment]::GetEnvironmentVariable('PATHEXT', 'Machine')
        # What is left is the machine's own: the user's value goes.
        $value = if (($entries -join ';') -ieq $machine) { $null } else { $entries -join ';' }
        if ($value -ne $current) {
            [Environment]::SetEnvironmentVariable('PATHEXT', $value, 'User')
            Say 'removed .CLUAU from your PATHEXT'
        }
    }

    if ($Uninstall) {
        # Only what the installer put there goes; the directories go too once
        # they are empty (the install directory may hold other things).
        $removed = $false
        $Command = Join-Path $BinDir 'cluau.exe'
        if (Test-Path $Command) {
            try { Remove-Item -Force $Command } catch { Move-Item $Command (Get-OldName $Command) }
            $removed = $true
        }
        Remove-OldCommands
        if (Get-ChildItem -Force -Path $BinDir -Filter 'cluau.exe*.old' -ErrorAction SilentlyContinue) {
            Say "a cluau.exe that is still running stays in $BinDir until it ends: remove it then"
        }
        foreach ($doc in $Docs) {
            $path = Join-Path $DocDir $doc
            if (Test-Path $path) {
                Remove-Item -Force $path
                $removed = $true
            }
        }
        foreach ($dir in $BinDir, $DocDir, $InstallDir) {
            if ((Test-Path $dir) -and -not (Get-ChildItem -Force $dir | Select-Object -First 1)) {
                Remove-Item -Force $dir
            }
        }
        $entries = Get-UserPath
        $kept = @($entries | Where-Object { -not (Test-InPath $_ $BinDir) })
        if ($kept.Count -ne $entries.Count) {
            Set-UserPath $kept
            Say "removed $BinDir from your PATH"
        }
        # .cluau's default value, only when it is cluau's (the key may hold other
        # programs' entries, such as OpenWithProgids), and the key itself once
        # it holds nothing else; cluau.script is cluau's own.
        $classes = [Microsoft.Win32.Registry]::CurrentUser
        $fileType = $classes.OpenSubKey($FileTypeKey, $true)
        if ($fileType) {
            try {
                if ($fileType.GetValue('') -eq $ProgId) { $fileType.DeleteValue('', $false) }
                $empty = $fileType.ValueCount -eq 0 -and $fileType.SubKeyCount -eq 0
            } finally {
                $fileType.Close()
            }
            if ($empty) { $classes.DeleteSubKey($FileTypeKey, $false) }
        }
        $progIdEntry = $classes.OpenSubKey($ProgIdKey)
        if ($progIdEntry) {
            $progIdEntry.Close()
            $classes.DeleteSubKeyTree($ProgIdKey, $false)
        }
        Remove-PathExt
        if ($removed) { Say "removed cluau from $InstallDir" } else { Say "cluau is not installed in $InstallDir" }
        return
    }

    # The release for this system (x64 Windows; Windows on Arm runs the x64 build).
    $arch = $env:PROCESSOR_ARCHITECTURE
    if ($arch -ne 'AMD64' -and $arch -ne 'ARM64') {
        Fail "there is no release build for $arch Windows: build cluau from source ($Repository#building)"
    }
    $Platform = 'windows-x86_64'

    # Older Windows PowerShell may not offer TLS 1.2 by default.
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12

    # Named (-Version, CLUAU_VERSION), or the latest the server gives.
    $Named = $Version -ne 'latest'
    if (-not $Named) {
        if ($env:CLUAU_DOWNLOAD_URL) { Fail 'CLUAU_DOWNLOAD_URL needs a version (-Version vX.Y.Z)' }
        # GitHub's API, or a Forgejo or Gitea server's (both answer tag_name).
        $Api = if ($Server -eq 'https://github.com') { "https://api.github.com/repos/$Repo/releases/latest" } else { "$Server/api/v1/repos/$Repo/releases/latest" }
        try {
            $Version = (Invoke-RestMethod -UseBasicParsing $Api).tag_name
        } catch {
            Fail "cannot find the latest release ($Api did not answer): $($_.Exception.Message)"
        }
        if (-not ($Version -is [string]) -or -not $Version) { Fail "cannot find the latest release ($Api named none)" }
    }
    if (-not $Version.StartsWith('v')) { $Version = "v$Version" }
    if ($Version -cnotmatch '^v\d{1,9}\.\d{1,9}\.\d{1,9}$') { Fail "'$Version' is not a release's version (vX.Y.Z): not installing it" }
    $Base = if ($env:CLUAU_DOWNLOAD_URL) { $env:CLUAU_DOWNLOAD_URL } else { "$Repository/releases/download/$Version" }
    # A file:// address is the local directory it names (as install.sh takes it).
    if ($Base -match '^file://') {
        try { $Base = ([Uri]$Base).LocalPath } catch { Fail "CLUAU_DOWNLOAD_URL is not a file:// address this can read: $Base" }
    }
    $Archive = "cluau-$Version-$Platform.zip"

    # A file of the release: from the download address, or a local directory.
    function Get-ReleaseFile([string]$Name, [string]$To) {
        if ($Base -match '^https?://') {
            try { Invoke-WebRequest -UseBasicParsing "$Base/$Name" -OutFile $To }
            catch { Fail "cannot download $Base/$Name`: $($_.Exception.Message)" }
        } else {
            $from = Join-Path $Base $Name
            if (-not (Test-Path $from)) { Fail "no $Name in $Base" }
            Copy-Item $from $To
        }
    }

    # The same, for a file a release may not have: false when it has not.
    function Get-ReleaseFileIfThere([string]$Name, [string]$To) {
        if ($Base -match '^https?://') {
            try { Invoke-WebRequest -UseBasicParsing "$Base/$Name" -OutFile $To; return $true }
            catch { return $false }
        }
        $from = Join-Path $Base $Name
        if (-not (Test-Path $from)) { return $false }
        Copy-Item $from $To
        return $true
    }

    # Checks the release's SHA256SUMS against its SHA256SUMS.minisig, or says
    # why it cannot (and stops when the release should be signed and is not).
    function Test-Signature {
        $sums = Join-Path $Work 'SHA256SUMS'
        $signature = Join-Path $Work 'SHA256SUMS.minisig'
        # Signed from $SignedSince on: only a release named with -Version may be
        # an earlier one (the latest must be signed).
        $old = $Named -and $Version -match '^v(\d+)\.(\d+)\.(\d+)$' -and [version]"$($Matches[1]).$($Matches[2]).$($Matches[3])" -lt $SignedSince
        if (-not (Get-ReleaseFileIfThere 'SHA256SUMS.minisig' $signature)) {
            if ($old) {
                Write-Warning "cluau: cluau $Version is from before releases were signed ($SignedSince): it is installed on its checksum alone, which does not show who made it"
                return
            }
            Fail "cluau $Version has no SHA256SUMS.minisig, its signature: not installing it"
        }
        $keys = @($ReleaseKeys -split '\s+' | Where-Object { $_ })
        if ($keys.Count -eq 0) {
            if ($old) {
                Write-Warning "cluau: this installer has no release key to check the signature with: cluau $Version is installed on its checksum alone"
                return
            }
            Fail "this installer carries no release key, so it cannot check cluau $Version's signature: use the installer from a release"
        }
        # Releases are signed over SHA256SUMS' BLAKE2b-512 hash ("ED", which is
        # "RU" in base64). minisign's legacy kind, over the file itself ("Ed"),
        # is refused: its signature does not cover which kind it is.
        $signatureLine = @(Get-Content -LiteralPath $signature)[1]
        if ($null -eq $signatureLine -or $signatureLine -cnotmatch '^RU[QRST]') {
            Fail "SHA256SUMS.minisig is not a signature of the kind releases are made with: not installing cluau $Version"
        }
        $minisign = Get-Command minisign -ErrorAction SilentlyContinue
        if (-not $minisign) {
            Say 'the signature was not checked (that needs minisign): going by the checksum alone'
            return
        }
        $comment = $null
        foreach ($key in $keys) {
            $ErrorActionPreference = 'Continue'
            $output = & $minisign.Source -V -Q -m $sums -x $signature -P $key 2>$null
            $code = $LASTEXITCODE
            $ErrorActionPreference = 'Stop'
            if ($code -eq 0) { $comment = (@($output) -join "`n").Trim(); break }
        }
        if ($null -eq $comment) { Fail "SHA256SUMS is not signed by a release key (minisign): not installing cluau $Version" }
        if ($comment -cne "cluau $Version") { Fail "SHA256SUMS is signed as `"$comment`", not `"cluau $Version`": not installing it" }
        Say "the release's signature checks out (minisign)"
    }

    $Work = Join-Path ([IO.Path]::GetTempPath()) ("cluau-install-" + [Guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory $Work | Out-Null
    try {
        Say "downloading cluau $Version ($Platform)"
        Get-ReleaseFile $Archive (Join-Path $Work $Archive)
        Get-ReleaseFile 'SHA256SUMS' (Join-Path $Work 'SHA256SUMS')
        Test-Signature

        $line = Get-Content (Join-Path $Work 'SHA256SUMS') | Where-Object { $_ -match "^([0-9a-fA-F]{64})\s+\*?$([regex]::Escape($Archive))$" } | Select-Object -First 1
        if (-not $line) { Fail "SHA256SUMS has no line for $Archive" }
        $expected = ($line -split '\s+')[0].ToLowerInvariant()
        $actual = (Get-FileHash -Algorithm SHA256 (Join-Path $Work $Archive)).Hash.ToLowerInvariant()
        if ($expected -ne $actual) { Fail "$Archive does not match its checksum (expected $expected, got $actual): not installing it" }

        Expand-Archive -Path (Join-Path $Work $Archive) -DestinationPath $Work
        $Unpacked = Join-Path $Work "cluau-$Version-$Platform"
        $Exe = Join-Path $Unpacked 'cluau.exe'
        if (-not (Test-Path $Exe)) { Fail "$Archive holds no cluau.exe" }

        # The new command runs here before anything is replaced.
        if (-not (Get-CommandVersion $Exe)) { Fail "cluau $Version does not run on this system ($($RunError.Text)): nothing was changed" }

        New-Item -ItemType Directory -Force $BinDir, $DocDir | Out-Null
        $Target = Join-Path $BinDir 'cluau.exe'
        Remove-OldCommands
        # The earlier command is renamed aside (it may be running) and comes back
        # if the new one does not run once in place.
        $Old = $null
        if (Test-Path $Target) {
            $Old = Get-OldName $Target
            Move-Item $Target $Old
        }
        try {
            Copy-Item $Exe $Target
            $installed = Get-CommandVersion $Target
            if (-not $installed) { Fail "the installed $Target does not run ($($RunError.Text))" }
        } catch {
            # The earlier command goes back in place.
            Remove-Item -Force $Target -ErrorAction SilentlyContinue
            if ($Old) { Move-Item $Old $Target }
            throw
        }
        if ($Old) { Remove-Item -Force $Old -ErrorAction SilentlyContinue }
        foreach ($doc in $Docs) {
            $from = Join-Path $Unpacked $doc
            if (Test-Path $from) { Copy-Item $from $DocDir }
        }
    } finally {
        Remove-Item -Recurse -Force $Work -ErrorAction SilentlyContinue
    }
    Say "installed $installed to $Target"

    if ($AssociateFiles -or $AddToPathExt) {
        # Opened or created, never replaced: the .cluau key may hold other
        # programs' entries.
        $classes = [Microsoft.Win32.Registry]::CurrentUser
        $fileType = $classes.CreateSubKey($FileTypeKey)
        $fileType.SetValue('', $ProgId)
        $fileType.Close()
        $progIdEntry = $classes.CreateSubKey($ProgIdKey)
        $progIdEntry.SetValue('', 'cluau script')
        $progIdEntry.Close()
        $command = $classes.CreateSubKey("$ProgIdKey\shell\open\command")
        $command.SetValue('', "`"$Target`" `"%1`" %*")
        $command.Close()
        Say '.cluau files now open with cluau'
    }
    if ($AddToPathExt) { Add-PathExt }

    if (@(Get-UserPath | Where-Object { Test-InPath $_ $BinDir }).Count -gt 0) {
        Say "$BinDir is on your PATH: run ``cluau`` to start (in a new terminal)"
    } elseif ($NoModifyPath) {
        Say "$BinDir is not on your PATH: add it to use ``cluau`` by name"
    } else {
        Set-UserPath (@(Get-UserPath) + $BinDir)
        $env:Path = "$env:Path;$BinDir"
        Say "added $BinDir to your PATH: open a new terminal to use ``cluau``"
    }
}
} finally {
    Remove-Variable -Scope Local -Force -ErrorAction SilentlyContinue -Name Version, InstallDir, NoModifyPath, AssociateFiles, AddToPathExt, Uninstall
}
