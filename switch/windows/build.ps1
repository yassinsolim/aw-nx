<#
.SYNOPSIS
Builds Advanced Warfare for the Nintendo Switch 2 under Windows, with no WSL:
the launcher (aw-nx2.nro) and the game's programs (aw.nro, awmp.nro, awmp17.nro)
from your own Game Disc's files.

.DESCRIPTION
  1. XenonRecomp (and the title update's patcher), with clang-cl and the
     Visual Studio Build Tools' libraries, as setup/setup.ps1 builds it.
  2. switch/recomp.sh in devkitPro's MSYS2: the disc's executables to C++.
  3. switch/ppc with Windows clang for the Switch 2's cores (libppc_<title>.a).
  4. switch/ and switch/launcher with devkitA64 and the ounce-devkit's
     Switch2.cmake, linked with the Switch 2 Horizon Mesa SDK's NVK.
  5. The SD card's files in out\sd2 (-Sd for another folder).
A step whose output is there is skipped, except game code recompiled by older
tools, which is made again first (its folder is stamped: switch/ppc_stamp.sh).
Delete out\switch2-* to build again.

Needs: devkitPro (C:\devkitPro) with switch-dev and the ounce-devkit
(github.com/ouncebrew/ounce-devkit), Visual Studio 2022 Build Tools (C++),
an LLVM release for Windows (-Llvm), git, and the Switch 2 Horizon Mesa
26.2.7 SDK (-MesaSdk: its opt\devkitpro\portlibs\switch2 folder).

Never share what this makes: the programs contain the game's code.

.EXAMPLE
powershell -ExecutionPolicy Bypass -File switch\windows\build.ps1 `
    -GameDisc "F:\AW (Game Disc)" -Dlc "F:\content\0000000000000000\41560914" `
    -MesaSdk "C:\mesa-26.2.7-switch2-horizon-sdk\opt\devkitpro\portlibs\switch2" `
    -Llvm "C:\llvm-20.1.8\bin"
#>
param(
    # The Game Disc's files (default.xex, default_mp.xex), unpacked.
    [Parameter(Mandatory)] [string] $GameDisc,
    # Your title update and packs as copied off the console (Content\0000000000000000\41560914):
    # adds awmp17 (multiplayer with title update 17, the map packs, Exo Zombies).
    [string] $Dlc = '',
    [Parameter(Mandatory)] [string] $MesaSdk,
    [Parameter(Mandatory)] [string] $Llvm,
    [string[]] $Titles = @(),
    [int] $Jobs = 0,
    [string] $DevkitPro = 'C:\devkitPro',
    # Where the SD card's files go; with -CopyGame the Game Disc's and -Dlc's files too.
    [string] $Sd = '',
    # The launcher's Homebrew Menu icon: a 256x256 PNG or JPEG. Default: an
    # icon.png (or icon.jpg) in the folder that holds the repository, and
    # then the project's own, switch/icon.jpg, which every program has.
    [string] $Icon = '',
    [switch] $CopyGame
)
$ErrorActionPreference = 'Stop'
$Repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$Out = Join-Path $Repo 'out'
$Logs = Join-Path $Out 'logs'
New-Item -ItemType Directory -Force $Logs | Out-Null
if (-not $Sd) { $Sd = Join-Path $Out 'sd2' }
if (-not $Titles.Count) { $Titles = if ($Dlc) { 'aw', 'awmp', 'awmp17' } else { 'aw', 'awmp' } }
if ('awmp17' -in $Titles -and -not $Dlc) { throw 'awmp17 needs your title update: -Dlc <folder>' }
if (-not $Jobs) {
    $memory = (Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory / 1GB
    $Jobs = [Math]::Max(1, [Math]::Min([Environment]::ProcessorCount, [int]($memory / 4)))
}

function Step($text) { Write-Host "`n==> $text" -ForegroundColor Cyan }
# A POSIX path for devkitPro's MSYS2: F:\a b -> /f/a b
function Posix($path) {
    $full = [IO.Path]::GetFullPath($path)
    '/' + $full.Substring(0, 1).ToLower() + ($full.Substring(2) -replace '\\', '/')
}
function Run($exe, [string[]] $arguments, $log) {
    # Windows PowerShell makes every line a native program writes to stderr
    # an error, a CMake warning included: its exit code alone says.
    $saved = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try { & $exe @arguments *> (Join-Path $Logs $log) }
    finally { $ErrorActionPreference = $saved }
    if ($LASTEXITCODE) { Get-Content (Join-Path $Logs $log) -Tail 30; throw "$exe failed (out\logs\$log)" }
}
# The icon in an NRO's asset section ("ASET" after the program, where elf2nro
# puts it) must be the one meant, never libnx's default (tools/nro_icon.py does
# the same on Linux).
function Test-NroIcon($nro, $icon) {
    $bytes = [IO.File]::ReadAllBytes($nro)
    $start = [int][BitConverter]::ToUInt32($bytes, 0x18)
    if ([Text.Encoding]::ASCII.GetString($bytes, $start, 4) -ne 'ASET') { throw "$nro has no icon (no asset section)" }
    $offset = [int][BitConverter]::ToUInt64($bytes, $start + 8)
    $size = [int][BitConverter]::ToUInt64($bytes, $start + 16)
    $found = New-Object byte[] $size
    [Array]::Copy($bytes, $start + $offset, $found, 0, $size)
    $sha = [Security.Cryptography.SHA256]::Create()
    $same = [BitConverter]::ToString($sha.ComputeHash($found)) -eq [BitConverter]::ToString($sha.ComputeHash([IO.File]::ReadAllBytes($icon)))
    if (-not $same) { throw "$nro's icon is not $icon" }
    Write-Host "icon: $(Split-Path $nro -Leaf) has $icon ($size bytes)"
}
$Bash = Join-Path $DevkitPro 'msys2\usr\bin\bash.exe'
function Msys($script, $log) {
    $text = "set -e`nexport DEVKITPRO=/opt/devkitpro`nexport PATH=`$DEVKITPRO/devkitA64/bin:`$DEVKITPRO/tools/bin:`$PATH`n$script`n"
    $file = Join-Path $Out "$log.sh"
    [IO.File]::WriteAllText($file, $text)
    Run $Bash @('-lc', "bash '$(Posix $file)'") $log
}

foreach ($need in @("$DevkitPro\libounce\cmake\Switch2.cmake", "$MesaSdk\lib\libvulkan.a", "$MesaSdk\include\vulkan\vulkan.h",
                    "$Llvm\clang.exe", "$Llvm\llvm-ar.exe", "$GameDisc\default.xex", "$GameDisc\default_mp.xex", $Bash)) {
    if (-not (Test-Path $need)) { throw "$need is missing" }
}
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = if (Test-Path $vswhere) { & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath }
if (-not $vs) { throw 'Visual Studio 2022 Build Tools with "Desktop development with C++" are needed' }
$cm = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake'
$CMake = Join-Path $cm 'CMake\bin\cmake.exe'
$Ninja = Join-Path $cm 'Ninja\ninja.exe'
$Vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
$Fwd = { param($p) $p -replace '\\', '/' }
$Xenon = Join-Path $Repo 'XenonRecomp'

# A clean environment for Microsoft's tools: devkitPro's MSYS2 on the PATH
# puts its own cmake and link.exe ahead of theirs.
function Vs($commands, $log) {
    $file = Join-Path $Out "$log.cmd"
    $text = "@echo off`r`nset PATH=C:\Windows\System32;C:\Windows;C:\Windows\System32\WindowsPowerShell\v1.0;${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer`r`n" +
            "call `"$Vcvars`" >nul || exit /b 1`r`n" + (($commands | ForEach-Object { "$_ || exit /b 1" }) -join "`r`n") + "`r`n"
    [IO.File]::WriteAllText($file, $text)
    Run 'cmd.exe' @('/c', $file) $log
}

# ---- 1. the recompiler ------------------------------------------------------
$commit = (Select-String -Path (Join-Path $Repo 'build.sh') -Pattern '^XENON_COMMIT=(\w+)').Matches[0].Groups[1].Value
if (-not (Test-Path "$Xenon\build\XenonRecomp\XenonRecomp.exe") -or -not (Test-Path "$Xenon\build\XenonAnalyse\XenonAnalyse.exe")) {
    if (-not (Test-Path "$Xenon\CMakeLists.txt")) {
        Step "clone XenonRecomp at $($commit.Substring(0, 12)) and patch it"
        Run 'git' @('clone', '-q', '-c', 'core.autocrlf=false', '-c', 'core.longpaths=true', 'https://github.com/hedge-dev/XenonRecomp.git', $Xenon) 'xenon_clone.log'
        Run 'git' @('-C', $Xenon, 'checkout', '-q', $commit) 'xenon_checkout.log'
        Run 'git' @('-C', $Xenon, '-c', 'core.longpaths=true', 'submodule', 'update', '-q', '--init', '--recursive') 'xenon_submodules.log'
        Run 'git' @('-C', $Xenon, 'apply', (Join-Path $Repo 'patches\xenonrecomp-mw2.patch')) 'xenon_patch.log'
    }
    Step 'build XenonRecomp (clang-cl and the Build Tools'' libraries)'
    $l = & $Fwd $Llvm
    Vs @("`"$CMake`" -S `"$Xenon`" -B `"$Xenon\build`" -G Ninja -DCMAKE_BUILD_TYPE=Release `"-DCMAKE_MAKE_PROGRAM=$(& $Fwd $Ninja)`" " +
         "`"-DCMAKE_CXX_FLAGS=/D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH /DWIN32 /D_WINDOWS /EHsc`" " +
         "-DCMAKE_C_COMPILER=$l/clang-cl.exe -DCMAKE_CXX_COMPILER=$l/clang-cl.exe -DCMAKE_LINKER=$l/lld-link.exe " +
         "-DCMAKE_AR=$l/llvm-lib.exe -DCMAKE_RC_COMPILER=$l/llvm-rc.exe -DCMAKE_MT=$l/llvm-mt.exe",
         "`"$CMake`" --build `"$Xenon\build`" --target XenonAnalyse XenonRecomp") 'xenon_build.log'
}
if ('awmp17' -in $Titles -and -not (Test-Path "$Xenon\build\xexpatch.exe")) {
    Step 'build the title update''s patcher'
    Vs @("`"$Llvm\clang-cl.exe`" /nologo /std:c++20 /O1 /EHsc /MT /D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH " +
         "/I`"$Xenon\XenonUtils`" /I`"$Xenon\thirdparty\simde`" `"$Repo\tools\xexpatch.cpp`" " +
         "`"$Xenon\build\XenonUtils\XenonUtils.lib`" `"$Xenon\build\thirdparty\disasm\disasm.lib`" " +
         "/Fe`"$Xenon\build\xexpatch.exe`" /Fo`"$Xenon\build\\`"") 'xexpatch_build.log'
}

# ---- 2. the disc's executables to C++ ---------------------------------------
$folders = @{ aw = 'ppc_aw'; awmp = 'ppc_aw_mp'; awmp17 = 'ppc_aw_mp_tu17' }
# What made each recompiled tree, as switch/ppc_stamp.sh writes it: the stamp's
# version, the recompiler's commit and this repository's patch to it. A folder
# with another stamp, or with none, came from tools whose recompiled clock read
# still traps on the console (v0.3.3's stale trees relinked that way): make it
# again rather than link it. The same sentence the shell side prints.
$stampVersion = (Select-String -Path (Join-Path $Repo 'build.sh') -Pattern '^RECOMP_STAMP_VERSION=(\w+)').Matches[0].Groups[1].Value
$patchSha = (Get-FileHash -Algorithm SHA256 (Join-Path $Repo 'patches\xenonrecomp-mw2.patch')).Hash.ToLower()
$stampWant = @("stamp $stampVersion", "recompiler $commit", "recompiler-patch $patchSha") -join "`n"
# "recompiler unknown": made with a XenonRecomp folder that is no git checkout (a copied tree).
$stampWantUnknown = @("stamp $stampVersion", "recompiler unknown", "recompiler-patch $patchSha") -join "`n"
$toRecompile = @()
foreach ($t in $Titles) {
    $dir = Join-Path $Repo $folders[$t]
    $stamped = Get-Content (Join-Path $dir '.recomp-stamp') -Raw -ErrorAction SilentlyContinue
    if ($stamped) {
        $stampedText = ($stamped -replace "`r", '').TrimEnd("`n")
        if ($stampedText -ne $stampWant -and $stampedText -ne $stampWantUnknown) {
            Write-Host "The recompiled game code in $($folders[$t]) was made by an older version of the tools; making it again (about 5 minutes)."
            $toRecompile += $t
        }
    }
    elseif (Test-Path $dir) {
        Write-Host ("The recompiled game code in $($folders[$t]) has no .recomp-stamp: an older version of the tools made it, " +
                    "or a recompile stopped part-way; making it again (about 5 minutes).")
        $toRecompile += $t
    }
    if ($t -notin $toRecompile -and -not (Test-Path (Join-Path $dir 'stubs_generated.cpp'))) { $toRecompile += $t }
}
if ($toRecompile.Count) {
    Step "recompile $($toRecompile -join ', ') (switch/recomp.sh)"
    Msys ("cd '$(Posix $Repo)'`nexport TITLES='$($toRecompile -join ' ')' XEX_DIR='$(Posix $GameDisc)' JOBS=$Jobs" +
          $(if ($Dlc) { " DLC='$(Posix $Dlc)'" } else { '' }) + "`nbash switch/recomp.sh") 'switch2_recomp.log'
}

# ---- 3. the recompiled code, with clang ------------------------------------
$env:DEVKITPRO = & $Fwd $DevkitPro
foreach ($t in $Titles) {
    $build = Join-Path $Out "switch2-ppc-$t"
    Step "$t's recompiled code (clang for the Switch 2's cores)"
    Run $CMake @('-S', "$Repo\switch\ppc", '-B', $build, '-G', 'Ninja', "-DCMAKE_MAKE_PROGRAM=$(& $Fwd $Ninja)",
                 "-DCMAKE_TOOLCHAIN_FILE=$(& $Fwd "$Repo\switch\cmake\switch-clang.cmake")", "-DAW_NX_TITLE=$t",
                 '-DAW_NX_SWITCH2=ON', "-DAW_NX_LLVM_DIR=$(& $Fwd $Llvm)") "switch2_ppc_${t}_configure.log"
    Run $Ninja @('-C', $build, '-j', "$Jobs") "switch2_ppc_$t.log"
}

# ---- 4. the programs and the launcher, with devkitA64 ----------------------
foreach ($t in $Titles) {
    Step "$t.nro (devkitA64, libounce, NVK)"
    $build = Posix (Join-Path $Out "switch2-$t")
    Msys ("cmake -S '$(Posix "$Repo\switch")' -B '$build' -G Ninja -DCMAKE_BUILD_TYPE=Release " +
          "-DCMAKE_TOOLCHAIN_FILE=`$DEVKITPRO/libounce/cmake/Switch2.cmake -DAW_NX_TITLE=$t -DAW_NX_MESA_SDK='$(Posix $MesaSdk)'`n" +
          "ninja -C '$build' -j $Jobs`n" +
          "bash '$(Posix "$Repo\switch\check_timebase.sh")' '$build/$t.elf' || " +
          "{ echo 'build.ps1: delete $($folders[$t]) and run the build again (the recompiled code is remade with the current tools).'; exit 1; }") "switch2_$t.log"
    Test-NroIcon (Join-Path $Out "switch2-$t\$t.nro") (Join-Path $Repo 'switch\icon.jpg')
}
Step 'aw-nx2.nro, the launcher'
$launcher = Posix (Join-Path $Out 'switch2-launcher')
# The icon as the NRO takes it: a 256x256 baseline JPEG.
if (-not $Icon) {
    $Icon = @('icon.png', 'icon.jpg') | ForEach-Object { Join-Path (Split-Path $Repo) $_ } |
        Where-Object { Test-Path $_ } | Select-Object -First 1
}
$iconArg = ''
$iconWanted = Join-Path $Repo 'switch\icon.jpg'
if ($Icon) {
    if (-not (Test-Path $Icon)) { throw "-Icon $Icon is missing" }
    Add-Type -AssemblyName System.Drawing
    $source = [System.Drawing.Image]::FromFile((Resolve-Path $Icon).Path)
    $square = New-Object System.Drawing.Bitmap 256, 256
    $draw = [System.Drawing.Graphics]::FromImage($square)
    $draw.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $draw.DrawImage($source, 0, 0, 256, 256)
    $jpeg = [System.Drawing.Imaging.ImageCodecInfo]::GetImageEncoders() | Where-Object { $_.MimeType -eq 'image/jpeg' }
    $quality = New-Object System.Drawing.Imaging.EncoderParameters 1
    $quality.Param[0] = New-Object System.Drawing.Imaging.EncoderParameter ([System.Drawing.Imaging.Encoder]::Quality), 95L
    $iconJpg = Join-Path $Out 'icon.jpg'
    $square.Save($iconJpg, $jpeg, $quality)
    $draw.Dispose(); $square.Dispose(); $source.Dispose()
    $iconArg = "-DAW_NX_ICON='$(Posix $iconJpg)' "
    $iconWanted = $iconJpg
    Write-Host "icon: $Icon"
}
Msys ("cmake -S '$(Posix "$Repo\switch\launcher")' -B '$launcher' -G Ninja -DCMAKE_BUILD_TYPE=Release $iconArg" +
      "-DCMAKE_TOOLCHAIN_FILE=`$DEVKITPRO/libounce/cmake/Switch2.cmake`nninja -C '$launcher'") 'switch2_launcher.log'
Test-NroIcon (Join-Path $Out 'switch2-launcher\aw-nx2.nro') $iconWanted

# ---- 5. the SD card's files -------------------------------------------------
Step "the SD card's files, in $Sd"
New-Item -ItemType Directory -Force "$Sd\switch\aw-nx2", "$Sd\aw-nx2\bin", "$Sd\aw-nx2\dlc" | Out-Null
Copy-Item -Force "$Out\switch2-launcher\aw-nx2.nro" "$Sd\switch\aw-nx2\aw-nx2.nro"
foreach ($t in $Titles) { Copy-Item -Force "$Out\switch2-$t\$t.nro" "$Sd\aw-nx2\bin\$t.nro" }
if ($CopyGame) {
    Step 'the Game Disc''s files and your packages (robocopy)'
    robocopy $GameDisc "$Sd\aw-nx2\game" /E /XD '$SystemUpdate' /NFL /NDL /NJH /NJS /NP | Out-Null
    if ($LASTEXITCODE -ge 8) { throw 'copying the Game Disc''s files failed' }
    if ($Dlc) {
        Get-ChildItem -Recurse -File $Dlc | Where-Object { $_.Directory.Name -in '00000002', '000B0000' } |
            ForEach-Object {
                # Kept only when whole: one of another size is a copy a run left
                # short (a full card, an unplugged reader), written again, as
                # switch/sd_copy.sh does on Linux.
                $to = "$Sd\aw-nx2\dlc\$($_.Name)"
                if (-not (Test-Path -LiteralPath $to -PathType Leaf) -or (Get-Item -LiteralPath $to).Length -ne $_.Length) {
                    Copy-Item -Force -LiteralPath $_.FullName $to
                }
            }
    }
}
Get-ChildItem "$Sd\switch\aw-nx2\*.nro", "$Sd\aw-nx2\bin\*.nro" | Select-Object FullName, Length | Format-Table -AutoSize
Write-Host @"
Copy what is in $Sd to the root of the Switch 2's SD card$(if (-not $CopyGame) { ', with the Game Disc''s files in aw-nx2\game and your title update and packs in aw-nx2\dlc' }).
Never share these programs: they contain the game's code.
"@
