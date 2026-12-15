# Setup worker of the Windows launcher: builds Mega Man Battle & Chase (Europe, SLES-00766) on this PC from the
# player's own disc. The launcher starts it with its output in setup.log (or, for RecompLauncher, on its standard
# output). It prints "progress <0-1> <step>" lines for the status line, and a wrong disc as "wrong-input game <reason>".
#
#   -Image <file>     the player's .cue (with its .bin) or .chd
#   -Support <zip>    the source the launcher carries (release/source_bundle.py), already checked against its digest
#   -Root <dir>       the installation: <dir>\game is the game, <dir>\disc its checked disc copy, <dir>\ready marks it
#                     finished
#   -Tools <dir>      where the build tools are kept, shared by installations
#   -Previous <dir>   an earlier finished installation, whose settings are carried over (optional)
#
# Steps: check the disc image, fetch the pinned cmake-clang-v1 pack (checked against its SHA-256), unpack the source in
# a short work folder (Windows stops at 260 characters in a path, and the build tree is up to 165 deep), run
# scripts\build_game.py there with the pack's own Python, and let it copy the game and the disc copy into -Root. The work
# folder is then deleted, whether the build finished or not. Nothing from the disc goes anywhere else.
param([Parameter(Mandatory = $true)][string]$Image, [Parameter(Mandatory = $true)][string]$Support,
      [Parameter(Mandatory = $true)][string]$Root, [Parameter(Mandatory = $true)][string]$Tools,
      [string]$Previous = '')
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$env:PSModulePath = "$PSHOME\Modules;$env:PSModulePath"
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)

$Serial = 'SLES-00766'
# The one known good dump (Redump): the data track of the European disc.
$TrackSize = 339243072
$TrackSha1 = 'e5b2d0b8459c637eb16b0595ce6d7a95883d13b2'
# The build tools: cmake-clang-v1 1.0.14 (llvm-mingw clang 22, CMake, Ninja, SDL3, zlib, Python 3.12).
$PackTag = 'v1.0.14'
$PackUrl = "https://github.com/RetroPortingToolKit/RetroPorting-Toolchains/releases/download/$PackTag/cmake-clang-v1-windows-x64.zip"
$PackSize = 209497009
$PackSha256 = '28da9742385e7ff875b3d9311e8ed89dbdc84f27b6ecba2bc0d0acc11f6d2b4d'
# Kept from one installation to the next: the runtime keeps them beside the game.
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
class WrongDisc : Exception { WrongDisc([string]$message) : base($message) {} }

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
function Get-WorkFolder {
    $id = (Split-Path -Leaf (Split-Path -Parent $Root))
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

function Test-PathRoom([string]$pack) {
    $need = [Math]::Max($pack.Length + 1 + $PackDepth, $Root.Length + 1 + $GameDepth)
    if ($need -ge 260) {
        throw ("The data folder's path is too long for Windows: the game's files would need paths of $need characters, " +
               'and Windows stops at 260. Move the launcher (or the RecompLauncher library) to a folder with a shorter path, ' +
               'such as C:\Games.')
    }
}

$work = $null
try {
    Test-PathRoom (Join-Path $Tools "cmake-clang-v1-$PackTag")
    Step 0.01 'Checking the disc image'
    $Image = [IO.Path]::GetFullPath($Image)
    Test-Disc $Image
    Say "disc ok: $Image"

    $pack = Get-Pack
    Say "build tools: $pack"

    Step 0.13 'Unpacking the game source'
    Remove-Item -LiteralPath (Join-Path $Root 'ready') -Force -ErrorAction SilentlyContinue
    New-Item -ItemType Directory -Force -Path $Root | Out-Null
    $work = Get-WorkFolder
    $source = Join-Path $work 'source'
    Say "work folder: $work"
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [IO.Compression.ZipFile]::ExtractToDirectory($Support, $source)

    Step 0.15 'Translating and compiling the game (several minutes)'
    $python = Join-Path $pack 'python\python.exe'
    $script = Join-Path $source 'scripts\build_game.py'
    & $python $script --tools $pack --source $source --disc $Image --home (Join-Path $work 'home') `
        --install $Root --progress 0.15 0.98 2>&1 | ForEach-Object { Say "$_" }
    if ($LASTEXITCODE -ne 0) { throw "The game did not build (exit $LASTEXITCODE). The lines above say where it stopped." }

    $game = Join-Path $Root 'game'
    if ($Previous -and (Test-Path -LiteralPath (Join-Path $Previous 'game'))) {
        foreach ($name in $Carried) {
            $from = Join-Path $Previous "game\$name"
            if ([IO.File]::Exists($from)) {
                $to = Join-Path $game $name
                New-Item -ItemType Directory -Force -Path (Split-Path -Parent $to) | Out-Null
                Copy-Item -LiteralPath $from -Destination $to -Force
                Say "kept $name from the earlier installation"
            }
        }
    }
    [IO.File]::WriteAllText((Join-Path $Root 'ready'), "$Serial`n")
    Step 1 'Ready to play'
    $code = 0
} catch [WrongDisc] {
    Say "wrong-input game $($_.Exception.Message)"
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
