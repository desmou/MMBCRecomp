# Setup worker of the Windows launcher: builds Mega Man Battle & Chase (Europe, SLES-00766) on this PC from the
# player's own disc. The launcher starts it with stdout and stderr in setup.log (RecompLauncher reads the same lines on
# the launcher's standard output). It prints "progress <0-1> <step>" lines, which the launcher shows on its status line
# and RecompLauncher on its setup bar.
#
#   -Image <file>      the player's .cue (with its .bin beside it) or .chd (first setup, or a new copy)
#   -Reuse <folder>    build from the disc copy an installation kept (<folder>\disc), instead of -Image: an earlier
#                      installation, or this one to build it again
#   -BuildRoot <dir>   this launcher's installation folder: <dir>\SLES-00766 is made and filled. Its name is the first 16
#                      digits of the SHA-256 of the source the game is built from (..\source.zip beside this script)
#   -Tools <dir>       where the build tools are kept, shared by installations (default: $env:MMBC_TOOL_CACHE)
#   -Previous <dir>    an earlier finished installation, whose settings are carried over (default: the -Reuse folder,
#                      else this installation's own)
#   -Managed           started by RecompLauncher: a wrong file is also named in a "wrong-input game <reason>" line
#   -Built             the launcher found a finished build: once the disc checks out, return at once
#
# Steps: check the disc image, fetch the pinned cmake-clang-v1 pack (checked against its SHA-256), unpack the source in
# a short work folder (Windows stops at 260 characters in a path, and the build tree is up to 165 deep), run
# scripts\build_game.py there with the pack's own Python, and let it copy the game and the disc copy into the
# installation. The work folder is then deleted, whether the build finished or not. Nothing from the disc goes anywhere
# else.
param([string]$Image, [string]$Reuse, [Parameter(Mandatory = $true)][string]$BuildRoot, [string]$Tools = '',
      [string]$Previous = '', [switch]$Managed, [switch]$Built)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
# A parent PowerShell 7 process may pass a module path without the Windows PowerShell modules.
$env:PSModulePath = "$PSHOME\Modules;$env:PSModulePath"
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)

$Serial = 'SLES-00766'
$DiscCue = 'Mega Man - Battle & Chase (Europe).cue'
$GameExe = 'Mega_Man_-_Battle___Chase.exe'
# The one known good dump (Redump): the data track of the European disc.
$TrackSize = 339243072
$TrackSha1 = 'e5b2d0b8459c637eb16b0595ce6d7a95883d13b2'
# The build tools: cmake-clang-v1 1.0.14 (llvm-mingw clang 22, CMake, Ninja, SDL3, zlib, Python 3.12).
$PackTag = 'v1.0.14'
$PackUrl = "https://github.com/RetroPortingToolKit/RetroPorting-Toolchains/releases/download/$PackTag/cmake-clang-v1-windows-x64.zip"
$PackSize = 209497009
$PackSha256 = '28da9742385e7ff875b3d9311e8ed89dbdc84f27b6ecba2bc0d0acc11f6d2b4d'
# Kept from one installation to the next: the runtime keeps them beside the game. (Memory cards and save states are
# in the launcher's Memory Cards folder, outside the installations.)
$Carried = @('settings.toml', 'keybinds.ini', 'input.ini', 'mods\state.toml')
# Windows stops at 260 characters in a path. The deepest paths, plus a margin: in the build tree below the source
# folder (165), in the tool pack (105), and in the installation with what the game writes there (76 when built).
$Deepest = 175
$PackDepth = 110
$GameDepth = 100

function Say([string]$text) { [Console]::Out.WriteLine($text); [Console]::Out.Flush() }
function Step([double]$fraction, [string]$label) {
    Say ('progress {0} {1}' -f $fraction.ToString('0.00', [Globalization.CultureInfo]::InvariantCulture), $label)
}
# The wrong file is the player's to fix: RecompLauncher reopens the row of the input named after "wrong-input".
class WrongDisc : Exception { WrongDisc([string]$message) : base($message) {} }
# -Built and the installation is finished: nothing to do.
class AlreadyBuilt : Exception {}

function Get-Track([string]$cue) {
    $folder = Split-Path -Parent $cue
    $files = @()
    foreach ($line in [IO.File]::ReadAllLines($cue)) {
        if ($line -match '^\s*FILE\s+"([^"]+)"\s+\w+' -or $line -match '^\s*FILE\s+(\S+)\s+\w+') { $files += $Matches[1] }
    }
    if ($files.Count -eq 0) { throw [WrongDisc]::new('This .cue file names no track. Pick the .cue that came with your disc image.') }
    if ($files.Count -gt 1) { throw [WrongDisc]::new('This .cue names several track files; the European disc has one. Pick the image of Mega Man: Battle & Chase (Europe).') }
    $track = Join-Path $folder $files[0]
    if (![IO.File]::Exists($track)) { throw [WrongDisc]::new("The track the .cue names is not beside it: $($files[0]). Keep the .bin next to the .cue.") }
    $track
}

function Test-Disc([string]$path) {
    if (![IO.File]::Exists($path)) { throw [WrongDisc]::new("The disc image is not there: $path") }
    $kind = [IO.Path]::GetExtension($path).ToLowerInvariant()
    if ($kind -eq '.chd') { return }   # PSXRecomp checks a CHD's track digests itself, before it reads anything else
    if ($kind -ne '.cue') { throw [WrongDisc]::new('Pick the .cue file of your disc image (with its .bin beside it), or a .chd.') }
    $track = Get-Track $path
    $size = (Get-Item -LiteralPath $track).Length
    if ($size -ne $TrackSize) {
        throw [WrongDisc]::new("This is not the European Mega Man: Battle & Chase disc (SLES-00766): its track is $size bytes, not $TrackSize.")
    }
    Step 0.02 'Checking the disc image'
    $sha1 = (Get-FileHash -LiteralPath $track -Algorithm SHA1).Hash.ToLowerInvariant()
    if ($sha1 -ne $TrackSha1) {
        throw [WrongDisc]::new('This image does not match the European Mega Man: Battle & Chase disc (SLES-00766). Make a new image of your disc; a changed or patched image cannot be used.')
    }
}

function Test-Ready([string]$folder) {
    $marker = Join-Path $folder 'ready'
    [IO.File]::Exists($marker) -and [IO.File]::ReadAllText($marker).Trim() -eq $Serial -and
        [IO.File]::Exists((Join-Path $folder "game\$GameExe"))
}

function Get-Pack {
    $pack = Join-Path $Tools "cmake-clang-v1-$PackTag"
    $done = Join-Path $pack 'unpacked.ok'
    if ([IO.File]::Exists($done) -and [IO.File]::ReadAllText($done).Trim() -eq $PackSha256) { return $pack }
    New-Item -ItemType Directory -Force -Path $Tools | Out-Null
    $zip = Join-Path $Tools "cmake-clang-v1-$PackTag-windows-x64.zip"
    $ok = $false
    if ([IO.File]::Exists($zip) -and (Get-Item -LiteralPath $zip).Length -eq $PackSize) {
        $ok = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant() -eq $PackSha256
    }
    if (!$ok) {
        Step 0.06 'Downloading the build tools (210 MB)'
        Say "  $PackUrl"
        $part = "$zip.part"
        [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
        $client = New-Object Net.WebClient
        try { $client.DownloadFile($PackUrl, $part) } finally { $client.Dispose() }
        $got = (Get-Item -LiteralPath $part).Length
        $sha = (Get-FileHash -LiteralPath $part -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($got -ne $PackSize -or $sha -ne $PackSha256) {
            Remove-Item -LiteralPath $part -Force
            throw "The downloaded build tools are not the expected file (size $got, SHA-256 $sha). Try again; if it repeats, a proxy or filter may be changing downloads."
        }
        Move-Item -LiteralPath $part -Destination $zip -Force
        Say '  checksum ok'
    }
    Step 0.12 'Unpacking the build tools'
    if (Test-Path -LiteralPath $pack) { Remove-Item -LiteralPath $pack -Recurse -Force }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [IO.Compression.ZipFile]::ExtractToDirectory($zip, $pack)
    foreach ($need in @('bin\clang.exe', 'bin\clang++.exe', 'bin\cmake.exe', 'bin\ninja.exe', 'python\python.exe')) {
        if (![IO.File]::Exists((Join-Path $pack $need))) { throw "The build tools are incomplete: $need is missing." }
    }
    [IO.File]::WriteAllText($done, $PackSha256)
    Remove-Item -LiteralPath $zip -Force
    $pack
}

# A short folder for the build: the temporary folder, or failing that the root of the system drive.
function Get-WorkFolder([string]$id) {
    if ($id.Length -gt 8) { $id = $id.Substring(0, 8) }
    foreach ($base in @([IO.Path]::GetTempPath(), "$env:SystemDrive\")) {
        $work = Join-Path $base "mmbc-$id"
        if ($work.Length + 8 + $Deepest -lt 260) {
            try {
                if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force }
                New-Item -ItemType Directory -Force -Path $work | Out-Null
                return $work
            } catch { Say "  cannot use $work for the build: $($_.Exception.Message)" }
        }
    }
    throw 'Windows has no short folder for the build: the temporary folder path is too long and the drive root is not writable.'
}

function Test-PathRoom([string]$pack, [string]$region) {
    $need = [Math]::Max($pack.Length + 1 + $PackDepth, $region.Length + 1 + $GameDepth)
    if ($need -ge 260) {
        throw ('The installation folder''s path is too long for Windows: the game''s files would need paths of ' +
               "$need characters, and Windows stops at 260. Install the game in a folder with a shorter path, " +
               'such as C:\Games.')
    }
}

$work = $null
try {
    if (!$Tools) { $Tools = $env:MMBC_TOOL_CACHE }
    if (!$Tools) { throw 'The launcher did not name a folder for the build tools.' }
    $BuildRoot = [IO.Path]::GetFullPath($BuildRoot)
    $Tools = [IO.Path]::GetFullPath($Tools)
    $region = Join-Path $BuildRoot $Serial
    if ($Reuse) {
        $Reuse = [IO.Path]::GetFullPath($Reuse)
        $Image = Join-Path $Reuse "disc\$DiscCue"
        if (!$Previous) { $Previous = $Reuse }
    }
    if (!$Image) { throw 'Choose the image of your Mega Man: Battle & Chase (Europe) disc.' }
    # Building this installation again keeps its own settings.
    if (!$Previous -and (Test-Path -LiteralPath (Join-Path $region 'game'))) { $Previous = $region }
    Test-PathRoom (Join-Path $Tools "cmake-clang-v1-$PackTag") $region

    # The source the game is built from, and the installation it makes, are named by its digest.
    $source = Join-Path (Split-Path -Parent $PSScriptRoot) 'source.zip'
    if (![IO.File]::Exists($source)) { throw 'The launcher files are incomplete. Open the launcher again to restore them.' }
    $id = Split-Path -Leaf $BuildRoot
    $digest = (Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($id -notmatch '^[0-9a-f]{16}$' -or !$digest.StartsWith($id)) {
        throw 'The launcher files do not match this launcher. Open the launcher again to restore them.'
    }

    Step 0.01 'Checking the disc image'
    $Image = [IO.Path]::GetFullPath($Image)
    Test-Disc $Image
    Say "disc ok: $Image"
    if ($Built -and (Test-Ready $region)) { Step 1 'Already built'; throw [AlreadyBuilt]::new() }

    $pack = Get-Pack
    Say "build tools: $pack"

    Step 0.13 'Unpacking the game source'
    Remove-Item -LiteralPath (Join-Path $region 'ready') -Force -ErrorAction SilentlyContinue
    New-Item -ItemType Directory -Force -Path $region | Out-Null
    $work = Get-WorkFolder $id
    $tree = Join-Path $work 'source'
    Say "work folder: $work"
    # The settings to carry, kept aside first: the build replaces the installation's game folder, which may be the one
    # they come from.
    $kept = Join-Path $work 'kept'
    if ($Previous -and (Test-Path -LiteralPath (Join-Path $Previous 'game'))) {
        foreach ($name in $Carried) {
            $from = Join-Path $Previous "game\$name"
            if ([IO.File]::Exists($from)) {
                $to = Join-Path $kept $name
                New-Item -ItemType Directory -Force -Path (Split-Path -Parent $to) | Out-Null
                Copy-Item -LiteralPath $from -Destination $to -Force
            }
        }
    }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [IO.Compression.ZipFile]::ExtractToDirectory($source, $tree)

    Step 0.15 'Translating and compiling the game (several minutes)'
    $python = Join-Path $pack 'python\python.exe'
    $script = Join-Path $tree 'scripts\build_game.py'
    & $python $script --tools $pack --source $tree --disc $Image --home (Join-Path $work 'home') `
        --install $region --progress 0.15 0.98 2>&1 | ForEach-Object { Say "$_" }
    if ($LASTEXITCODE -ne 0) { throw "The game did not build (exit $LASTEXITCODE). The lines above say where it stopped." }

    $game = Join-Path $region 'game'
    foreach ($name in $Carried) {
        $from = Join-Path $kept $name
        if ([IO.File]::Exists($from)) {
            $to = Join-Path $game $name
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $to) | Out-Null
            Copy-Item -LiteralPath $from -Destination $to -Force
            Say "kept $name"
        }
    }
    [IO.File]::WriteAllText((Join-Path $region 'ready'), "$Serial`n")
    Step 1 'Ready to play'
    $code = 0
} catch [AlreadyBuilt] {
    $code = 0
} catch [WrongDisc] {
    if ($Managed) { Say "wrong-input game $($_.Exception.Message)" }
    Say "error $($_.Exception.Message)"
    $code = 3
} catch {
    Say "error $($_.Exception.Message)"
    $code = 1
} finally {
    if ($work -and (Test-Path -LiteralPath $work)) {
        try { Remove-Item -LiteralPath $work -Recurse -Force } catch { Say "  could not delete the work folder $work" }
    }
}
exit $code
