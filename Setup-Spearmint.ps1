[CmdletBinding()]
param(
    [string]$InstallDir = (Join-Path $env:LOCALAPPDATA "Programs\Spearmint"),
    [string]$AssetsDir,
    [switch]$CopyAssets,
    [switch]$NoCopyAssets,
    [switch]$NoLaunch,
    [switch]$NoShortcuts,
    [switch]$Update,
    [int]$WaitForProcessId = 0
)

$InstallDirSpecified = $PSBoundParameters.ContainsKey("InstallDir")
Set-StrictMode -Version 2.0
$ErrorActionPreference = "Stop"
$Repository = "T3chnobone/spearmint"
$ApiUri = "https://api.github.com/repos/$Repository/releases/latest"

function Select-Folder {
    param(
        [string]$Description,
        [string]$InitialPath,
        [switch]$AllowNewFolder
    )

    Add-Type -AssemblyName System.Windows.Forms
    $dialog = New-Object System.Windows.Forms.FolderBrowserDialog
    $dialog.Description = $Description
    $dialog.ShowNewFolderButton = [bool]$AllowNewFolder
    if ($InitialPath) {
        $dialog.SelectedPath = $InitialPath
    }

    try {
        if ($dialog.ShowDialog() -eq [System.Windows.Forms.DialogResult]::OK) {
            return $dialog.SelectedPath
        }
    }
    finally {
        $dialog.Dispose()
    }

    return $null
}

function Show-SetupMessage {
    param(
        [string]$Text,
        [string]$Caption = "Spearmint Setup",
        [string]$Icon = "Information",
        [switch]$Question
    )

    Write-Host $Text
    if ($env:OS -ne "Windows_NT") {
        return "No"
    }

    Add-Type -AssemblyName System.Windows.Forms
    $buttons = [System.Windows.Forms.MessageBoxButtons]::OK
    if ($Question) {
        $buttons = [System.Windows.Forms.MessageBoxButtons]::YesNo
    }

    $result = [System.Windows.Forms.MessageBox]::Show(
        $Text,
        $Caption,
        $buttons,
        [System.Windows.Forms.MessageBoxIcon]::$Icon
    )
    return $result.ToString()
}

function Select-ReleaseAsset {
    param([object]$Release)

    $zipAssets = @($Release.assets | Where-Object {
        ([string]$_.name) -match "(?i)\.zip$"
    })

    if ($zipAssets.Count -eq 0) {
        throw "The latest release has no ZIP downloads. Attach a Windows build ZIP to the GitHub release; source archives cannot be installed by this setup."
    }

    $bestAsset = $null
    $bestScore = [int]::MinValue
    foreach ($asset in $zipAssets) {
        $name = [string]$asset.name
        $score = 0

        if ($name -match "(?i)windows|win32|win64|mingw") { $score += 100 }
        if ($name -match "(?i)x86_64|amd64|x64") { $score += 30 }
        if ($name -match "(?i)(^|[^a-z])x86([^a-z]|$)|win32") { $score += 10 }
        if ($name -match "(?i)debug") { $score -= 100 }
        if ($name -match "(?i)server|dedicated") { $score -= 200 }
        if ($name -match "(?i)source|src") { $score -= 200 }

        if ($score -gt $bestScore) {
            $bestScore = $score
            $bestAsset = $asset
        }
    }

    return $bestAsset
}

function Find-GameExecutable {
    param([string]$ExtractDir)

    $executables = @(Get-ChildItem -LiteralPath $ExtractDir -Recurse -File -Filter "spearmint*.exe" | Where-Object {
        $_.Name -notmatch "(?i)server|dedicated"
    })

    if ($executables.Count -eq 0) {
        throw "The release ZIP does not contain a Spearmint Windows client executable."
    }

    $bestExecutable = $null
    $bestScore = [int]::MinValue
    foreach ($executable in $executables) {
        $path = $executable.FullName
        $score = 0

        if ($path -match "(?i)x86_64|amd64|x64") { $score += 30 }
        if ($path -match "(?i)(^|[\\/])release([\\/]|$)") { $score += 20 }
        if ($path -match "(?i)debug") { $score -= 100 }
        if ($executable.Name -match "(?i)smp") { $score -= 5 }

        if (($score -gt $bestScore) -or
            (($score -eq $bestScore) -and ($path.Length -lt $bestExecutable.FullName.Length))) {
            $bestScore = $score
            $bestExecutable = $executable
        }
    }

    return $bestExecutable
}

function Resolve-BaseQ3 {
    param([string]$Path)

    if ([string]::IsNullOrWhiteSpace($Path)) {
        throw "No asset folder was selected."
    }

    $resolvedPath = (Resolve-Path -LiteralPath $Path).ProviderPath.TrimEnd("\", "/")
    $candidates = @(
        $resolvedPath,
        (Join-Path $resolvedPath "baseq3"),
        (Join-Path $resolvedPath "quake3\baseq3"),
        (Join-Path $resolvedPath "Quake 3 Arena\baseq3"),
        (Join-Path $resolvedPath "Quake III Arena\baseq3")
    )

    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath (Join-Path $candidate "pak0.pk3") -PathType Leaf) {
            return $candidate
        }
    }

    throw "Could not find baseq3\pak0.pk3 in the selected folder. Select either your Quake III Arena installation folder or its baseq3 folder."
}

function Copy-BaseAssets {
    param(
        [string]$SourceBaseQ3,
        [string]$DestinationBaseQ3
    )

    New-Item -ItemType Directory -Path $DestinationBaseQ3 -Force | Out-Null
    $pakFiles = @(Get-ChildItem -LiteralPath $SourceBaseQ3 -File -Filter "pak*.pk3" | Where-Object {
        $_.Name -match "(?i)^pak[0-9]+\.pk3$"
    })

    if ($pakFiles.Count -eq 0) {
        throw "No PK3 asset files were found in $SourceBaseQ3."
    }

    foreach ($pakFile in $pakFiles) {
        Copy-Item -LiteralPath $pakFile.FullName -Destination (Join-Path $DestinationBaseQ3 $pakFile.Name) -Force
    }

    return $pakFiles.Count
}

function Get-GameArguments {
    param([string]$AssetBasePath)

    $arguments = "+set com_basegame baseq3"
    if ($AssetBasePath) {
        $arguments += ' +set fs_assetspath "' + $AssetBasePath + '"'
    }
    return $arguments
}

function Get-ExistingGameArguments {
    param([string]$InstallDir)

    $setupInfoPath = Join-Path $InstallDir "setup-info.txt"
    if (Test-Path -LiteralPath $setupInfoPath -PathType Leaf) {
        foreach ($line in Get-Content -LiteralPath $setupInfoPath) {
            if ($line.StartsWith("Game arguments: ")) {
                return $line.Substring("Game arguments: ".Length)
            }
        }
    }

    $shortcutPath = Join-Path ([Environment]::GetFolderPath("Desktop")) "Spearmint.lnk"
    if (Test-Path -LiteralPath $shortcutPath -PathType Leaf) {
        $shell = New-Object -ComObject WScript.Shell
        $shortcut = $shell.CreateShortcut($shortcutPath)
        if ($shortcut.Arguments) {
            return $shortcut.Arguments
        }
    }

    return Get-GameArguments -AssetBasePath $null
}

function New-GameShortcut {
    param(
        [string]$ShortcutPath,
        [string]$GameExe,
        [string]$WorkingDirectory,
        [string]$Arguments
    )

    $parent = Split-Path -Parent $ShortcutPath
    New-Item -ItemType Directory -Path $parent -Force | Out-Null
    $shell = New-Object -ComObject WScript.Shell
    $shortcut = $shell.CreateShortcut($ShortcutPath)
    $shortcut.TargetPath = $GameExe
    $shortcut.WorkingDirectory = $WorkingDirectory
    $shortcut.Arguments = $Arguments
    $shortcut.Description = "Spearmint with Quake III Arena"
    $shortcut.Save()
}

function Main {
    $tempRoot = $null
    try {
        if ($env:OS -eq "Windows_NT") {
            [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
        }

        if ($Update) {
            if (-not (Test-Path -LiteralPath $InstallDir -PathType Container)) {
                throw "The Spearmint installation folder no longer exists: $InstallDir"
            }
            if ($WaitForProcessId -gt 0) {
                $runningGame = Get-Process -Id $WaitForProcessId -ErrorAction SilentlyContinue
                if ($runningGame) {
                    Write-Host "Waiting for Spearmint to close..."
                    Wait-Process -Id $WaitForProcessId -Timeout 60
                }
            }
        }

        if ($CopyAssets -and $NoCopyAssets) {
            throw "Use either -CopyAssets or -NoCopyAssets, not both."
        }

        if (-not $InstallDirSpecified) {
            $selectedInstallDir = Select-Folder `
                -Description "Choose where to install Spearmint. You can create a new folder." `
                -InitialPath $InstallDir `
                -AllowNewFolder
            if (-not $selectedInstallDir) {
                throw "Setup was cancelled because no installation folder was selected."
            }
            $InstallDir = $selectedInstallDir
        }

        Write-Host "Spearmint Setup" -ForegroundColor Cyan
        Write-Host "Repository: https://github.com/$Repository"
        Write-Host "Checking the latest GitHub release..."

        $headers = @{
            "Accept" = "application/vnd.github+json"
            "User-Agent" = "Spearmint-Setup"
            "X-GitHub-Api-Version" = "2022-11-28"
        }

        try {
            $release = Invoke-RestMethod -Uri $ApiUri -Headers $headers -Method Get
        }
        catch {
            throw "Could not get the latest release from https://github.com/$Repository/releases. Publish a release with a Windows ZIP, then run setup again. GitHub returned: $($_.Exception.Message)"
        }

        $asset = Select-ReleaseAsset -Release $release
        if ($null -eq $asset) {
            throw "No suitable release download was found."
        }

        Write-Host "Release: $($release.tag_name)"
        Write-Host "Download: $($asset.name)"

        $tempRoot = Join-Path ([IO.Path]::GetTempPath()) ("SpearmintSetup-" + [Guid]::NewGuid().ToString("N"))
        $extractDir = Join-Path $tempRoot "extracted"
        $zipPath = Join-Path $tempRoot ([IO.Path]::GetFileName([string]$asset.name))
        New-Item -ItemType Directory -Path $extractDir -Force | Out-Null

        Invoke-WebRequest -Uri $asset.browser_download_url -Headers $headers -OutFile $zipPath -UseBasicParsing
        Expand-Archive -Path $zipPath -DestinationPath $extractDir -Force

        $gameExe = Find-GameExecutable -ExtractDir $extractDir
        $payloadDir = $gameExe.Directory.FullName

        $sourceBaseQ3 = $null
        $assetBasePath = $null
        $gameArguments = $null
        if (-not $Update) {
            if (-not $AssetsDir) {
                $AssetsDir = Select-Folder -Description "Select your Quake III Arena folder or its baseq3 folder (containing pak0.pk3)."
                if (-not $AssetsDir) {
                    throw "Setup was cancelled because no Quake III Arena asset folder was selected."
                }
            }

            while ($true) {
                try {
                    $sourceBaseQ3 = Resolve-BaseQ3 -Path $AssetsDir
                    break
                }
                catch {
                    if ($env:OS -ne "Windows_NT") {
                        throw
                    }

                    $retry = Show-SetupMessage -Text $_.Exception.Message -Icon "Warning" -Question
                    if ($retry -ne "Yes") {
                        throw "Setup was cancelled because valid Quake III Arena assets were not selected."
                    }

                    $AssetsDir = Select-Folder -Description "Select your Quake III Arena folder or its baseq3 folder (containing pak0.pk3)."
                    if (-not $AssetsDir) {
                        throw "Setup was cancelled because no Quake III Arena asset folder was selected."
                    }
                }
            }
        }

        Write-Host "Installing to: $InstallDir"
        New-Item -ItemType Directory -Path $InstallDir -Force | Out-Null
        Copy-Item -Path (Join-Path $payloadDir "*") -Destination $InstallDir -Recurse -Force

        $installedExe = Join-Path $InstallDir $gameExe.Name
        if (-not (Test-Path -LiteralPath $installedExe -PathType Leaf)) {
            throw "The Spearmint executable was not installed correctly."
        }

        if ($Update) {
            $assetMode = "Preserved the existing Quake III assets and launch settings"
            $gameArguments = Get-ExistingGameArguments -InstallDir $InstallDir
            Write-Host "Updating Spearmint without changing PK3 assets or shortcuts."
        }
        else {
            $copyPk3Files = [bool]$CopyAssets
            if (-not $CopyAssets -and -not $NoCopyAssets) {
                $copyAnswer = Show-SetupMessage `
                    -Text "Copy the Quake III Arena PK3 files into the Spearmint installation?`n`nYes (recommended): copy the files into the chosen installation folder.`nNo: leave the files where they are and load them from $sourceBaseQ3." `
                    -Question
                $copyPk3Files = ($copyAnswer -eq "Yes")
            }

            if ($copyPk3Files) {
                $destinationBaseQ3 = Join-Path $InstallDir "baseq3"
                $pakCount = Copy-BaseAssets -SourceBaseQ3 $sourceBaseQ3 -DestinationBaseQ3 $destinationBaseQ3
                $assetMode = "Copied PK3 files into $destinationBaseQ3"
                Write-Host "Copied $pakCount PK3 asset files from $sourceBaseQ3"
            }
            else {
                $assetBasePath = Split-Path -Parent $sourceBaseQ3
                $assetMode = "Using PK3 files in $sourceBaseQ3 without copying"
                Write-Host "PK3 files will remain in $sourceBaseQ3"
            }
            $gameArguments = Get-GameArguments -AssetBasePath $assetBasePath
        }

        if (-not $NoShortcuts -and -not $Update) {
            $desktop = [Environment]::GetFolderPath("Desktop")
            $startMenu = Join-Path $env:APPDATA "Microsoft\Windows\Start Menu\Programs\Spearmint"
            New-GameShortcut -ShortcutPath (Join-Path $desktop "Spearmint.lnk") -GameExe $installedExe -WorkingDirectory $InstallDir -Arguments $gameArguments
            New-GameShortcut -ShortcutPath (Join-Path $startMenu "Spearmint.lnk") -GameExe $installedExe -WorkingDirectory $InstallDir -Arguments $gameArguments
        }

        $setupInfo = @(
            "Repository: https://github.com/$Repository",
            "Release: $($release.tag_name)",
            "Download: $($asset.name)",
            "Asset source: $sourceBaseQ3",
            "Asset mode: $assetMode",
            "Game arguments: $gameArguments",
            "Installed (UTC): $([DateTime]::UtcNow.ToString('o'))"
        )
        Set-Content -LiteralPath (Join-Path $InstallDir "setup-info.txt") -Value $setupInfo -Encoding UTF8

        $launch = $false
        if ($Update) {
            Write-Host "Spearmint updated successfully. Restarting the game..."
            $launch = $true
        }
        elseif (-not $NoLaunch) {
            $answer = Show-SetupMessage -Text "Spearmint $($release.tag_name) is ready.`n`nInstall location: $InstallDir`n$assetMode`n`nLaunch Spearmint now?" -Question
            $launch = ($answer -eq "Yes")
        }
        else {
            Write-Host "Spearmint $($release.tag_name) installed successfully in $InstallDir"
        }

        if ($launch) {
            Start-Process -FilePath $installedExe -WorkingDirectory $InstallDir -ArgumentList $gameArguments
        }
    }
    finally {
        if ($tempRoot -and (Test-Path -LiteralPath $tempRoot)) {
            Remove-Item -LiteralPath $tempRoot -Recurse -Force -ErrorAction SilentlyContinue
        }
    }
}

if ($MyInvocation.InvocationName -ne ".") {
    try {
        Main
    }
    catch {
        $message = $_.Exception.Message
        Write-Host "Setup failed: $message" -ForegroundColor Red
        if ($env:OS -eq "Windows_NT") {
            Show-SetupMessage -Text "Setup failed:`n`n$message" -Icon "Error" | Out-Null
        }
        exit 1
    }
}
