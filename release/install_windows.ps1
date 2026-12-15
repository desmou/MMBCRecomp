# Installs the launcher: the standalone EXE supplies its embedded support ZIP and its own path. Standard installs into a
# numbered folder per launcher build with a Start menu shortcut; Portable keeps everything in one folder.
param([string]$Archive, [string]$Digest, [int]$Build, [string]$Destination,
      [ValidateSet('Standard', 'Portable', 'Existing', 'Managed')][string]$Mode = 'Standard',
      [switch]$Silent, [string]$LauncherFile, [string]$ResultFile)
$ErrorActionPreference = 'Stop'
# A parent PowerShell 7 process may pass a module path without the Windows PowerShell modules.
$env:PSModulePath = "$PSHOME\Modules;$env:PSModulePath"
[AppContext]::SetSwitch('Switch.System.IO.UseLegacyPathHandling', $false)
[AppContext]::SetSwitch('Switch.System.IO.BlockLongPaths', $false)

function Get-InstallFolder([string]$Path) {
    $value = $Path.Trim()
    if ($value -notmatch '^(?:[a-z]:[\\/]|\\\\[^\\]+\\[^\\]+)') {
        throw 'Enter a full folder path or choose Browse.'
    }
    $full = [IO.Path]::GetFullPath($value)
    if ($full.Length -gt [IO.Path]::GetPathRoot($full).Length) { $full = $full.TrimEnd('\') }
    return $full
}

function Get-ExistingPlayer([string]$Path, [int]$Build) {
    $folder = Get-InstallFolder $Path
    if ([IO.File]::Exists((Join-Path $folder 'installed.txt')) -and [IO.Path]::GetFileName($folder) -match '^[0-9]+$') {
        $folder = [IO.Path]::GetDirectoryName($folder)
    }
    $errorText = 'Choose the folder containing your installed Mega Man Battle & Chase Recomp launcher or its numbered Standard installation.'
    if (![IO.Directory]::Exists($folder)) { throw $errorText }
    $name = 'Mega Man Battle & Chase Recomp.exe'
    if ([IO.File]::Exists((Join-Path $folder $name)) -and
        [IO.File]::Exists((Join-Path $folder 'Source\scripts\prepare_windows.ps1'))) {
        $mode = 'Portable'
        $playerFolder = $folder
        $marker = Join-Path $folder 'portable.txt'
        $installed = if ([IO.File]::Exists($marker)) { [int]([IO.File]::ReadAllText($marker).Trim()) } else { 0 }
    } else {
        $versions = @(Get-ChildItem -LiteralPath $folder -Directory | Where-Object {
            $_.Name -match '^[1-9][0-9]{0,8}$' -and [IO.File]::Exists((Join-Path $_.FullName $name)) -and
            [IO.File]::Exists((Join-Path $_.FullName 'installed.txt')) -and
            [IO.File]::Exists((Join-Path $_.FullName 'Source\scripts\prepare_windows.ps1'))
        })
        if (!$versions.Count) { throw $errorText }
        $mode = 'Standard'
        $latest = $versions | Sort-Object { [int]$_.Name } -Descending | Select-Object -First 1
        $playerFolder = $latest.FullName
        $installed = [int]$latest.Name
    }
    if ($installed -gt $Build) { throw 'This installation already has a newer launcher. Open the launcher in that folder.' }
    return [pscustomobject]@{ Mode = $mode; Folder = $folder; PlayerFolder = $playerFolder }
}

function Select-InstallFolder($Standard, $Portable, $InitialMode, $InitialFolder, [int]$CandidateBuild) {
    Add-Type -AssemblyName System.Windows.Forms
    [Windows.Forms.Application]::EnableVisualStyles()
    $form = [Windows.Forms.Form]::new()
    $form.Text = 'Mega Man Battle & Chase Recomp Setup'
    $form.Font = [Drawing.SystemFonts]::MessageBoxFont
    $form.AutoScaleMode = 'Dpi'
    $form.AutoScaleDimensions = [Drawing.SizeF]::new(96, 96)
    $form.ClientSize = [Drawing.Size]::new(540, 222)
    $form.FormBorderStyle = 'FixedDialog'
    $form.StartPosition = 'CenterScreen'
    $form.MaximizeBox = $false
    $form.MinimizeBox = $false
    $standardButton = [Windows.Forms.RadioButton]::new()
    $standardButton.Text = 'Standard'
    $standardButton.SetBounds(16, 10, 490, 24)
    $standardHint = [Windows.Forms.Label]::new()
    $standardHint.Text = "Add a Start menu shortcut and use this Windows account's saves."
    $standardHint.SetBounds(36, 35, 492, 22)
    $portableButton = [Windows.Forms.RadioButton]::new()
    $portableButton.Text = 'Portable'
    $portableButton.SetBounds(16, 58, 490, 24)
    $portableHint = [Windows.Forms.Label]::new()
    $portableHint.Text = 'Keep the launcher, game, tools, settings and saves together in this folder.'
    $portableHint.SetBounds(36, 83, 496, 22)
    $label = [Windows.Forms.Label]::new()
    $label.Text = 'Installation folder'
    $label.SetBounds(16, 114, 495, 20)
    $folder = [Windows.Forms.TextBox]::new()
    $folder.SetBounds(16, 136, 410, 26)
    $browse = [Windows.Forms.Button]::new()
    $browse.Text = 'Browse...'
    $browse.SetBounds(434, 134, 90, 28)
    $install = [Windows.Forms.Button]::new()
    $install.Text = 'Install'
    $install.SetBounds(336, 181, 90, 28)
    $cancel = [Windows.Forms.Button]::new()
    $cancel.Text = 'Cancel'
    $cancel.DialogResult = 'Cancel'
    $cancel.SetBounds(434, 181, 90, 28)
    $form.Controls.AddRange(@($standardButton, $standardHint, $portableButton, $portableHint, $label, $folder, $browse, $install, $cancel))
    $existing = $InitialMode -eq 'Existing'
    if ($existing) {
        $form.Text = 'Use existing installation'
        foreach ($item in @($standardButton, $standardHint, $portableButton, $portableHint)) { $item.Visible = $false }
        $form.ClientSize = [Drawing.Size]::new(540, 126)
        $label.Text = 'Choose the folder containing your Standard or Portable installation.'
        $label.Top = 15
        $folder.Top = 42
        $browse.Top = 40
        $install.Top = $cancel.Top = 82
        $install.Text = 'Use folder'
    }
    $form.AcceptButton = $install
    $form.CancelButton = $cancel
    $portableButton.Checked = $InitialMode -eq 'Portable'
    $standardButton.Checked = !$portableButton.Checked
    $folder.Text = $InitialFolder
    $portableButton.Add_CheckedChanged({
        if ($portableButton.Checked -and $folder.Text -eq $Standard) { $folder.Text = $Portable }
        if (!$portableButton.Checked -and $folder.Text -eq $Portable) { $folder.Text = $Standard }
    })
    $browse.Add_Click({
        $picker = [Windows.Forms.FolderBrowserDialog]::new()
        try {
            $picker.Description = 'Choose the installation folder'
            if ([IO.Directory]::Exists($folder.Text)) { $picker.SelectedPath = $folder.Text }
            if ($picker.ShowDialog($form) -eq 'OK') { $folder.Text = $picker.SelectedPath }
        } finally { $picker.Dispose() }
    })
    $install.Add_Click({
        try {
            $folder.Text = Get-InstallFolder $folder.Text
            if ($existing) { $form.Tag = Get-ExistingPlayer $folder.Text $CandidateBuild }
            $form.DialogResult = 'OK'
        } catch {
            [void][Windows.Forms.MessageBox]::Show($form, $_.Exception.Message, $form.Text, 'OK', 'Warning')
        }
    })
    try {
        if ($form.ShowDialog() -eq 'OK') {
            if ($existing) { return $form.Tag }
            $selectedMode = if ($portableButton.Checked) { 'Portable' } else { 'Standard' }
            return [pscustomobject]@{ Mode = $selectedMode; Folder = $folder.Text }
        }
    } finally { $form.Dispose() }
}

function Get-RegisteredPlayer($Registry, $DefaultFolder) {
    $fallback = [pscustomobject]@{ Build = 0; Folder = $DefaultFolder }
    if (!$Registry) { return $fallback }
    try { $key = $Registry.OpenSubKey('Software\Mega Man Battle & Chase Recomp') }
    catch [System.Security.SecurityException] { return $fallback }
    catch [System.UnauthorizedAccessException] { return $fallback }
    if (!$key) { return $fallback }
    try {
        $buildNumber = [int]$key.GetValue('InstalledBuild', 0)
        $folder = [string]$key.GetValue('InstallDir', $DefaultFolder)
        if ($buildNumber -le 0 -or ![IO.Path]::IsPathRooted($folder) -or
            ![IO.File]::Exists((Join-Path $folder "$buildNumber\Mega Man Battle & Chase Recomp.exe"))) {
            return $fallback
        }
        return [pscustomobject]@{ Build = $buildNumber; Folder = $folder }
    } finally { $key.Dispose() }
}

function Install-Player($Archive, $Digest, [int]$Build, $Mode, $Folder, $Registry, $DefaultFolder, $StartPrograms, $SingleExe, $ReuseExisting = $false) {
    $name = 'Mega Man Battle & Chase Recomp'
    $root = Get-InstallFolder $Folder
    $managed = $Mode -eq 'Managed'
    $portable = $managed -or $Mode -eq 'Portable'
    $target = $root
    $priorData = ''
    if (!$portable) {
        $registered = Get-RegisteredPlayer $Registry $DefaultFolder
        if ($registered.Build -gt $Build) {
            if ($ReuseExisting -and $registered.Folder -ne $root) {
                throw 'A newer Standard launcher is registered. Use that launcher to update the selected folder.'
            }
            return Join-Path $registered.Folder "$($registered.Build)\$name.exe"
        }
        $target = Join-Path $root $Build.ToString()
        $oldMarker = Join-Path $registered.Folder "$($registered.Build)\installed.txt"
        $oldData = Join-Path $registered.Folder 'Data\Installations'
        if ($registered.Build -gt 0 -and $registered.Folder -ne $root -and [IO.Directory]::Exists($oldData)) {
            $priorData = $oldData
        } elseif ([IO.File]::Exists($oldMarker)) {
            $priorData = [IO.File]::ReadAllText($oldMarker)
        }
    }
    if ((Get-FileHash -LiteralPath $Archive -Algorithm SHA256).Hash -ne $Digest) {
        throw 'The player ZIP failed its SHA-256 check. Obtain a fresh copy and retry.'
    }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [void][IO.Directory]::CreateDirectory($root)
    $lock = [IO.FileStream]::new((Join-Path $root '.mmbc-install.lock'), 'OpenOrCreate', 'ReadWrite', 'None', 1, 'DeleteOnClose')
    $stage = Join-Path $root ('.mmbc-' + [IO.Path]::GetRandomFileName())
    $undo = [Collections.Generic.List[object]]::new()
    $clean = $true
    try {
        # Check the destination under its lock so simultaneous installs cannot mix the two modes.
        if ($ReuseExisting) {
            $existing = Get-ExistingPlayer $root $Build
            if ($existing.Mode -ne $Mode) { throw 'The installation changed. Choose its folder again.' }
            if (!$portable) {
                $priorData = [IO.File]::ReadAllText((Join-Path $existing.PlayerFolder 'installed.txt'))
            }
        }
        if ($portable) {
            $numberedApps = Get-ChildItem -LiteralPath $root -Directory | Where-Object {
                $_.Name -match '^[0-9]+$' -and [IO.File]::Exists((Join-Path $_.FullName "$name.exe"))
            }
            if ($numberedApps -or [IO.File]::Exists((Join-Path $root 'installed.txt'))) {
                throw 'This folder contains a standard installation. Choose a separate folder for the portable copy.'
            }
        } elseif ([IO.File]::Exists((Join-Path $root "$name.exe"))) {
            throw 'This folder contains a launcher. Choose a separate folder for the standard installation.'
        }
        try { [IO.Compression.ZipFile]::ExtractToDirectory($Archive, $stage) }
        catch {
            # Without the Windows long-path policy, a path beyond 259 characters is reported as a missing folder.
            $cause = $_.Exception.GetBaseException()
            $zip = [IO.Compression.ZipFile]::OpenRead($Archive)
            try { $longest = ($zip.Entries | ForEach-Object { $_.FullName.Length } | Measure-Object -Maximum).Maximum }
            finally { $zip.Dispose() }
            if (($cause -is [IO.DirectoryNotFoundException] -or $cause -is [IO.PathTooLongException]) -and
                $stage.Length + 1 + $longest -gt 259) {
                throw 'The path of this folder is too long for Windows. Move the game to a folder nearer the drive root, such as C:\Games.'
            }
            throw
        }
        $payload = Join-Path $stage $name
        if ($SingleExe) {
            if (!$managed) { [IO.File]::Copy($SingleExe, (Join-Path $payload "$name.exe")) }
            [IO.File]::WriteAllText((Join-Path $payload 'launcher-support.txt'), $Digest.ToLowerInvariant())
        }
        if ($portable -and !$managed) { [IO.File]::WriteAllText((Join-Path $payload 'portable.txt'), $Build.ToString()) }
        elseif (!$portable) { [IO.File]::WriteAllText((Join-Path $payload 'installed.txt'), $priorData) }
        $known = ($managed -or [IO.File]::Exists((Join-Path $target "$name.exe"))) -and
                 [IO.File]::Exists((Join-Path $target 'Source\scripts\prepare_windows.ps1'))
        # Only replace files in the verified payload. An existing Data folder belongs to the player.
        foreach ($file in Get-ChildItem -LiteralPath $payload -Recurse -File) {
            $relative = $file.FullName.Substring($payload.Length + 1)
            $dest = Join-Path $target $relative
            $saved = $null
            if ([IO.File]::Exists($dest)) {
                if ((Get-FileHash -LiteralPath $dest).Hash -eq (Get-FileHash -LiteralPath $file.FullName).Hash) { continue }
                if (!$known) { throw "The destination already contains $relative. Choose a separate game folder." }
                $saved = Join-Path $stage "backup\$relative"
                [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($saved))
                [IO.File]::Move($dest, $saved)
            }
            $change = [pscustomobject]@{ Path = $dest; Backup = $saved; Written = $false }
            $undo.Add($change)
            [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($dest))
            [IO.File]::Move($file.FullName, $dest)
            $change.Written = $true
        }
    } catch {
        for ($i = $undo.Count - 1; $i -ge 0; $i--) {
            $change = $undo[$i]
            try {
                if ($change.Written) { [IO.File]::Delete($change.Path) }
                if ($change.Backup) { [IO.File]::Move($change.Backup, $change.Path) }
            } catch { $clean = $false }
        }
        if (!$clean) { throw "Windows could not restore all files. Earlier files are in $stage\backup." }
        throw
    } finally {
        try {
            if ($clean -and [IO.Directory]::Exists($stage) -and
                [IO.Path]::GetDirectoryName((Resolve-Path -LiteralPath $stage).ProviderPath) -eq $root) {
                Remove-Item -LiteralPath $stage -Recurse -Force
            }
        } finally { $lock.Dispose() }
    }
    $launcher = Join-Path $target "$name.exe"
    if (!$portable) {
        [void][IO.Directory]::CreateDirectory($StartPrograms)
        $link = (New-Object -ComObject WScript.Shell).CreateShortcut((Join-Path $StartPrograms "$name.lnk"))
        $link.TargetPath = $launcher
        $link.Arguments = ''
        $link.WorkingDirectory = $target
        $link.IconLocation = "$launcher,0"
        $link.Save()
        $key = $Registry.CreateSubKey('Software\Mega Man Battle & Chase Recomp')
        try {
            $key.SetValue('InstallDir', $root, 'String')
            $key.SetValue('InstalledBuild', $Build, 'DWord')
        } finally { $key.Dispose() }
    }
    if ($managed) { return $target }
    return $launcher
}

if ($MyInvocation.InvocationName -ne '.') {
    $registry = $null
    try {
        if (![Environment]::Is64BitOperatingSystem) { throw 'Mega Man Battle & Chase Recomp needs a 64-bit (x64) PC.' }
        $reuseExisting = $Mode -eq 'Existing'
        $standard = Join-Path ([Environment]::GetFolderPath('LocalApplicationData')) 'Programs\Mega Man Battle & Chase Recomp'
        $documents = [Environment]::GetFolderPath('MyDocuments')
        if (!$documents) { $documents = [Environment]::GetFolderPath('UserProfile') }
        $portableFolder = Join-Path $documents 'Mega Man Battle & Chase Recomp Portable'
        if ($LauncherFile -and !$Silent) { $portableFolder = [IO.Path]::GetDirectoryName($LauncherFile) }
        if (!$Silent -or $Mode -eq 'Standard') {
            $registry = [Microsoft.Win32.RegistryKey]::OpenBaseKey('CurrentUser', 'Registry64')
            $registered = Get-RegisteredPlayer $registry $standard
        }
        if (!$Destination) {
            $Destination = if ($Mode -eq 'Portable') { $portableFolder }
                elseif ($Mode -ne 'Existing' -or $registered.Build -gt 0) { $registered.Folder }
                else { '' }
        }
        if (!$Silent) {
            $choice = Select-InstallFolder $registered.Folder $portableFolder $Mode $Destination $Build
            if (!$choice) { exit 0 }
            $Mode = $choice.Mode
            $Destination = $choice.Folder
        }
        $registrationLock = $null
        try {
            if ($Mode -eq 'Standard') {
                $registrationLock = [Threading.Mutex]::new($false, 'Local\MegaManBattleChaseRecompSetup')
                try { [void]$registrationLock.WaitOne() } catch [Threading.AbandonedMutexException] {}
            }
            $launcher = Install-Player $Archive $Digest $Build $Mode $Destination $registry $standard ([Environment]::GetFolderPath('Programs')) $LauncherFile $reuseExisting
        } finally {
            if ($registrationLock) { $registrationLock.ReleaseMutex(); $registrationLock.Dispose() }
        }
        if ($ResultFile) {
            [IO.File]::WriteAllText($ResultFile, $launcher)
            exit 0
        }
        if ($Mode -eq 'Standard' -and !$Silent) {
            # A previous standard launcher owns the Start menu window until it closes.
            try {
                ([Threading.Mutex]::OpenExisting('Local\MegaManBattleChaseRecompLauncher')).Dispose()
                [void][Windows.Forms.MessageBox]::Show('Setup is complete. Close the open launcher, then reopen Mega Man Battle & Chase Recomp from Start.', 'Mega Man Battle & Chase Recomp Setup')
                exit 0
            } catch [Threading.WaitHandleCannotBeOpenedException] {}
        }
        if (!$Silent) { Invoke-Item -LiteralPath $launcher }
    } catch {
        [Console]::Error.WriteLine($_.Exception.Message)
        if ($ResultFile) { [IO.File]::WriteAllText($ResultFile, $_.Exception.Message) }
        elseif (!$Silent) {
            Add-Type -AssemblyName System.Windows.Forms
            [void][Windows.Forms.MessageBox]::Show($_.Exception.Message, 'Mega Man Battle & Chase Recomp Setup', 'OK', 'Error')
        }
        exit 1
    } finally { if ($registry) { $registry.Dispose() } }
}
