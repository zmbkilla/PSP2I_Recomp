
param(
    [string]$Iso = "",
    [string]$Target = "",
    [string]$Dest = "",
    [string]$RepoUrl = "https://github.com/zmbkilla/PSP2I_Recomp.git",
    [string]$Branch = "",
    [switch]$NonInteractive,
    [switch]$AcceptMsvcLicense,
    [switch]$AcceptAndroidLicense,
    [int]$Jobs = 2,
    [switch]$CleanBuild,
    [switch]$DeleteTools
)

$ErrorActionPreference = "Stop"
$NeedGB = 3      # sources + build trees + the game, with room to spare
$NeedGBMsvc = 4  # the portable compiler and SDK, with their downloads while unpacking
$NeedGBAndroid = 6
$Agent = "psp2i-recomp-setup"
$NdkVer = "27.0.12077973"

$Total = 11
function Emit($kind, $text) { [Console]::Out.WriteLine("PSP2I $kind $text"); [Console]::Out.Flush() }
function Say($msg)  { Emit "INFO" $msg }
function Step($n, $id, $msg) { [Console]::Out.WriteLine(""); Emit "STEP" "$n/$Total $id $msg" }
function Warn($msg) { Emit "WARN" $msg }
function Fail($msg) { Emit "ERROR" $msg; exit 1 }
function Tool($name, $state, $path) { Emit "TOOL" "$name $state $path" }
function Ask($id, $q, $preset) {
    if ($NonInteractive) { $yes = [bool]$preset }
    else { Emit "ASK" "$id $q"; $yes = (Read-Host "$q [y/N]") -match '^[yY]' }
    Emit "ANSWER" ("$id " + $(if ($yes) { "yes" } else { "no" }))
    return $yes
}

function Run($exe, [string[]]$argv, $what) {
    & $exe @argv
    if ($LASTEXITCODE -ne 0) { Fail "$what failed (exit code $LASTEXITCODE)." }
}

function FreeGB($path) {
    return (New-Object System.IO.DriveInfo([System.IO.Path]::GetPathRoot($path))).AvailableFreeSpace / 1GB
}

function LatestAsset($repo, $pattern) {
    $rel = Invoke-RestMethod -Uri "https://api.github.com/repos/$repo/releases/latest" -Headers @{ "User-Agent" = $Agent }
    $a = $rel.assets | Where-Object { $_.name -match $pattern } | Select-Object -First 1
    if (-not $a) { Fail "no download matching '$pattern' in $repo's latest release ($($rel.tag_name))." }
    return $a
}

function Download($url, $file) {
    Say "Downloading $url"
    $old = $ProgressPreference; $ProgressPreference = "SilentlyContinue"   # (the progress bar makes it many times slower)
    try { Invoke-WebRequest -Uri $url -OutFile $file -UseBasicParsing -Headers @{ "User-Agent" = $Agent } }
    finally { $ProgressPreference = $old }
}

function Unzip($zip, $dir) {
    $tmp = "$dir.unpack"
    Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
    Expand-Archive -LiteralPath $zip -DestinationPath $tmp -Force
    $items = @(Get-ChildItem $tmp)
    $from = if ($items.Count -eq 1 -and $items[0].PSIsContainer) { $items[0].FullName } else { $tmp }
    Remove-Item -Recurse -Force $dir -ErrorAction SilentlyContinue
    Move-Item $from $dir
    Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
    Remove-Item -Force $zip -ErrorAction SilentlyContinue
}

[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12

Step 1 "pc" "Checking this PC"
if ($env:OS -ne "Windows_NT") { Fail "this script runs on Windows; on a Mac use setup_recomp.sh." }
if (-not [Environment]::Is64BitOperatingSystem) { Fail "the build needs 64-bit Windows." }
Say "Windows, 64-bit."

Step 2 "iso" "Your disc image"
if (-not $Iso -and -not $NonInteractive) {
    Say "Choose your Phantasy Star Portable 2 Infinity disc image (.iso, NPJH50332)."
    try {
        Add-Type -AssemblyName System.Windows.Forms
        $dlg = New-Object System.Windows.Forms.OpenFileDialog
        $dlg.Title = "Your PSP2i disc image (.iso)"
        $dlg.Filter = "PSP disc image (*.iso)|*.iso"
        if ($dlg.ShowDialog() -eq [System.Windows.Forms.DialogResult]::OK) { $Iso = $dlg.FileName }
    } catch { }
    if (-not $Iso) { $Iso = (Read-Host "Path of your .iso").Trim('"') }
}
if (-not $Iso) { Fail "no disc image given. The game is built from your own ISO: give it with -Iso FILE (or choose it when asked, without -NonInteractive)." }
if (-not (Test-Path -LiteralPath $Iso -PathType Leaf)) { Fail "no file at '$Iso'." }
if ([System.IO.Path]::GetExtension($Iso) -ne ".iso") { Fail "only .iso disc images are supported (got '$Iso')." }
$Iso = (Resolve-Path -LiteralPath $Iso).Path
Say "Disc image: $Iso"

Step 3 "target" "Which version to build"
if (-not $Target -and -not $NonInteractive) {
    Say "1 = Windows (built on this PC)"
    Say "2 = Android (an .apk, built on this PC)"
    Say "3 = Mac (built on a Mac, with setup_recomp.sh)"
    Say "4 = Linux (built on Linux, with setup_recomp.sh)"
    $Target = switch ((Read-Host "Version to build [1]").Trim()) { "2" { "android" } "3" { "mac" } "4" { "linux" } default { "windows" } }
}
if (-not $Target) { Fail "no version given: -Target windows, android, mac or linux." }
$Target = $Target.ToLowerInvariant()
if ($Target -notin @("windows", "android", "mac", "linux")) { Fail "unknown version '$Target': windows, android, mac or linux." }
Emit "TARGET" $Target
if ($Target -eq "mac") { Fail "the Mac version is built on a Mac: run setup/setup_recomp.sh there (Apple's tools only run on macOS)." }
if ($Target -eq "linux") { Fail "the Linux version is built on Linux: run setup/setup_recomp.sh there." }
if ($Target -eq "android" -and $Jobs -lt 1) { Fail "-Jobs must be 1 or more." }

Step 4 "folder" "Where to set it up"
if (-not $Dest) {
    $default = Join-Path (Get-Location) "PSP2I_Recomp"
    $answer = if ($NonInteractive) { "" } else { Read-Host "Folder to set up the recomp in [$default]" }
    $Dest = if ($answer) { $answer } else { $default }
}
$Dest = [System.IO.Path]::GetFullPath($Dest)
New-Item -ItemType Directory -Force $Dest | Out-Null
$src = Join-Path $Dest "source"
$work = Join-Path $Dest "work"
$tools = Join-Path $Dest "tools"
$manifest = Join-Path $tools "downloaded.txt"     # the folders this setup downloaded (for the clean-up)
New-Item -ItemType Directory -Force $work, $tools | Out-Null
if ($Target -eq "android") { $NeedGB += $NeedGBAndroid }
$free = FreeGB $Dest
Say ("Free space on {0}: {1:N1} GB (about {2} GB needed, {3} GB more if the compiler is downloaded)" -f [System.IO.Path]::GetPathRoot($Dest), $free, $NeedGB, $NeedGBMsvc)
if ($free -lt $NeedGB) { Fail ("not enough free space: {0:N1} GB free, about {1} GB needed." -f $free, $NeedGB) }

function Remember($line) { if (-not ((Remembered $line) -contains $line)) { Add-Content -LiteralPath $manifest -Value $line } }
function Remembered($prefix) {
    if (-not (Test-Path $manifest)) { return @() }
    return @(Get-Content $manifest | Where-Object { $_.StartsWith($prefix) })
}

Step 5 "tools" "Checking the build tools"

$git = $null
$c = Get-Command git -ErrorAction SilentlyContinue
if ($c) { $git = $c.Source; Tool "git" "found" $git }
elseif (Test-Path "$tools\git\cmd\git.exe") { $git = "$tools\git\cmd\git.exe"; Tool "git" "found" $git }
else {
    Tool "git" "downloading" "$tools\git"
    $a = LatestAsset "git-for-windows/git" '^MinGit-[0-9.]+-64-bit\.zip$'
    Download $a.browser_download_url "$tools\mingit.zip"
    Unzip "$tools\mingit.zip" "$tools\git"
    $git = "$tools\git\cmd\git.exe"
    if (-not (Test-Path $git)) { Fail "MinGit did not unpack as expected ($git missing)." }
    Remember "folder $tools\git"
    Tool "git" "installed" $git
}

$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
$vs = $null
if (Test-Path $vswhere) {
    $vs = & $vswhere -latest -products * -version "[17.0,18.0)" -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
}
$bt = Join-Path $tools "BuildTools"
$btDone = Join-Path $bt "psp2i-setup-complete.txt"   # written last: a folder without it is an interrupted download

function JsonFile($file) {
    Add-Type -AssemblyName System.Web.Extensions
    $s = New-Object System.Web.Script.Serialization.JavaScriptSerializer
    $s.MaxJsonLength = [int]::MaxValue
    return $s.DeserializeObject([System.IO.File]::ReadAllText($file))
}
function Field($d, $k) { if ($d -and $d.ContainsKey($k)) { return $d[$k] } return $null }

function Payload($pl, $file) {
    if (-not (Test-Path $file)) {
        New-Item -ItemType Directory -Force (Split-Path $file) | Out-Null
        Download (Field $pl "url") $file
    }
    $want = Field $pl "sha256"
    if ($want -and (Get-FileHash -Algorithm SHA256 $file).Hash -ne $want.ToUpperInvariant()) {
        Remove-Item -Force $file
        Fail "a download did not match Microsoft's checksum ($(Field $pl 'fileName')); run the setup again."
    }
}

function UnpackVsix($file, $root) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $z = [System.IO.Compression.ZipFile]::OpenRead($file)
    try {
        foreach ($e in $z.Entries) {
            $n = [Uri]::UnescapeDataString($e.FullName)
            if (-not $n.StartsWith("Contents/") -or $n.EndsWith("/")) { continue }
            $out = Join-Path $root ($n.Substring(9) -replace '/', '\')
            New-Item -ItemType Directory -Force (Split-Path $out) | Out-Null
            [System.IO.Compression.ZipFileExtensions]::ExtractToFile($e, $out, $true)
        }
    } finally { $z.Dispose() }
}

function GetPortableMsvc($root) {
    $dl = "$root.downloads"
    Remove-Item -Recurse -Force $root -ErrorAction SilentlyContinue
    New-Item -ItemType Directory -Force $root, $dl | Out-Null

    Download "https://aka.ms/vs/17/release/channel" "$dl\channel.json"
    $items = Field (JsonFile "$dl\channel.json") "channelItems"
    $product = $items | Where-Object { (Field $_ "id") -eq "Microsoft.VisualStudio.Product.BuildTools" } | Select-Object -First 1
    $res = Field $product "localizedResources" | Where-Object { (Field $_ "language") -eq "en-us" } | Select-Object -First 1
    $license = Field $res "license"
    if (-not $license) { $license = "https://visualstudio.microsoft.com/license-terms/" }
    Say "Microsoft's C++ compiler and Windows SDK are downloaded from Microsoft under their licence:"
    Say "  $license"
    if (-not (Ask "msvc-license" "Accept Microsoft's licence for the Visual Studio 2022 Build Tools?" $AcceptMsvcLicense)) {
        Fail "the compiler's licence was not accepted. Accept it, or install Visual Studio 2022 with C++ yourself, then run the setup again."
    }
    $item = $items | Where-Object { (Field $_ "id") -eq "Microsoft.VisualStudio.Manifests.VisualStudio" } | Select-Object -First 1
    $first = @(Field $item "payloads")[0]
    Download (Field $first "url") "$dl\packages.json"
    $pk = @{}                                    # package id (any case) -> its entries
    foreach ($p in (Field (JsonFile "$dl\packages.json") "packages")) {
        $id = Field $p "id"
        if (-not $pk.ContainsKey($id)) { $pk[$id] = New-Object System.Collections.ArrayList }
        [void]$pk[$id].Add($p)
    }
    function Pkg($id) {
        foreach ($p in @($pk[$id])) { $l = Field $p "language"; if ($p -and (-not $l -or $l -eq "en-US")) { return $p } }
        return $null
    }

    $vcv = $pk.Keys | ForEach-Object { if ($_ -match '^Microsoft\.VC\.(\d+\.\d+\.\d+\.\d+)\.Tools\.HostX64\.TargetX64\.base$') { [version]$Matches[1] } } |
        Sort-Object -Descending | Select-Object -First 1
    if (-not $vcv) { Fail "Microsoft's package list has no x64 C++ compiler." }
    $sdkIds = @{}
    foreach ($id in $pk.Keys) { if ($id -match '^Microsoft\.VisualStudio\.Component\.Windows1[01]SDK\.(\d+)$') { $sdkIds[[int]$Matches[1]] = $id } }
    $sdkBuild = $sdkIds.Keys | Sort-Object -Descending | Select-Object -First 1
    if (-not $sdkBuild) { Fail "Microsoft's package list has no Windows SDK." }
    Say "Compiler $vcv, Windows SDK 10.0.$sdkBuild"

    $names = @("Microsoft.VC.$vcv.Tools.HostX64.TargetX64.base", "Microsoft.VC.$vcv.Tools.HostX64.TargetX64.Res.base",
               "Microsoft.VC.$vcv.CRT.Headers.base", "Microsoft.VC.$vcv.CRT.x64.Desktop.base", "Microsoft.VisualCpp.DIA.SDK")
    foreach ($n in $names) {
        $p = Pkg $n
        if (-not $p) { Fail "Microsoft's package list lacks $n." }
        $i = 0
        foreach ($pl in (Field $p "payloads")) {
            $f = "$dl\$n.$i.vsix"; $i++
            Payload $pl $f
            UnpackVsix $f $root
            Remove-Item -Force $f
        }
    }

    $sdk = Pkg $sdkIds[$sdkBuild]
    $sdkMsis = Pkg (@((Field $sdk "dependencies").Keys)[0])
    if (-not $sdkMsis) { Fail "Microsoft's package list lacks the Windows SDK's installers." }
    $files = @{}
    foreach ($pl in (Field $sdkMsis "payloads")) { $files[(Field $pl "fileName") -replace '/', '\'] = $pl }
    $msis = @("Windows SDK for Windows Store Apps Tools", "Windows SDK for Windows Store Apps Headers",
              "Windows SDK for Windows Store Apps Headers OnecoreUap", "Windows SDK for Windows Store Apps Libs",
              "Universal CRT Headers Libraries and Sources", "Windows SDK Desktop Libs x64")
    foreach ($a in @("x86", "x64", "arm", "arm64")) { $msis += "Windows SDK Desktop Headers $a"; $msis += "Windows SDK OnecoreUap Headers $a" }
    $cabs = @($files.Keys | Where-Object { $_.EndsWith(".cab") })
    foreach ($m in $msis) {
        $key = "Installers\$m-x86_en-us.msi"
        if (-not $files.ContainsKey($key)) { continue }
        $msi = "$dl\$key"
        Payload $files[$key] $msi
        $text = [System.Text.Encoding]::ASCII.GetString([System.IO.File]::ReadAllBytes($msi))
        foreach ($cab in $cabs) { if ($text.Contains((Split-Path $cab -Leaf))) { Payload $files[$cab] "$dl\$cab" } }
        Say "Unpacking $m"
        $p = Start-Process -FilePath "msiexec.exe" -Wait -PassThru -ArgumentList "/a `"$msi`" /quiet /qn TARGETDIR=`"$root`""
        if ($p.ExitCode -ne 0) { Fail "unpacking '$m' failed (msiexec exit code $($p.ExitCode))." }
        Remove-Item -Force (Join-Path $root (Split-Path $msi -Leaf)) -ErrorAction SilentlyContinue
    }

    $vc = Get-ChildItem "$root\VC\Tools\MSVC" -Directory | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
    if (-not $vc) { Fail "the compiler did not unpack as expected." }
    $bin = Join-Path $vc.FullName "bin\Hostx64\x64"
    $dia = Join-Path $root "DIA SDK\bin\amd64\msdia140.dll"
    if (Test-Path $dia) { Copy-Item $dia $bin -Force }
    Remove-Item -Force (Join-Path $bin "vctip.exe") -ErrorAction SilentlyContinue   # the compiler's usage reporting
    Remove-Item -Recurse -Force $dl
    Set-Content -LiteralPath $btDone -Value "msvc $vcv`r`nsdk 10.0.$sdkBuild"
}

function UsePortableMsvc($root) {
    $vc = (Get-ChildItem "$root\VC\Tools\MSVC" -Directory | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1).FullName
    $kits = Join-Path $root "Windows Kits\10"
    $sv = (Get-ChildItem "$kits\Include" -Directory | Where-Object { $_.Name -match '^10\.' } | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1).Name
    if (-not $vc -or -not $sv) { Fail "the compiler in $root is incomplete; delete that folder and run the setup again." }
    $sdkBin = "$kits\bin\$sv\x64"
    $env:PATH = "$vc\bin\Hostx64\x64;$sdkBin;$sdkBin\ucrt;$env:PATH"
    $env:INCLUDE = (@("$vc\include") + (@("ucrt", "shared", "um", "winrt", "cppwinrt") | ForEach-Object { "$kits\Include\$sv\$_" })) -join ";"
    $env:LIB = "$vc\lib\x64;$kits\Lib\$sv\ucrt\x64;$kits\Lib\$sv\um\x64"
    $env:VCToolsInstallDir = "$vc\"
    $env:WindowsSdkDir = "$kits\"
    $env:WindowsSDKVersion = "$sv\"
    $env:VSCMD_ARG_HOST_ARCH = "x64"; $env:VSCMD_ARG_TGT_ARCH = "x64"
    return @{ cl = "$vc\bin\Hostx64\x64\cl.exe"; rc = "$sdkBin\rc.exe"; mt = "$sdkBin\mt.exe" }
}

$msvc = $null
if ($vs) { Tool "msvc" "found" $vs }
else {
    if (-not (Test-Path $btDone)) {
        if ((FreeGB $tools) -lt $NeedGBMsvc + $NeedGB) { Fail ("not enough free space for the compiler: about {0} GB needed." -f ($NeedGBMsvc + $NeedGB)) }
        Tool "msvc" "downloading" $bt
        Say "No Visual Studio 2022 with C++ here: getting Microsoft's compiler and Windows SDK into $bt"
        Say "(a folder of files, not an install: deleting the folder removes it)"
        Remember "folder $bt"
        GetPortableMsvc $bt
        $msvc = UsePortableMsvc $bt
        Tool "msvc" "installed" $bt
    } else {
        $msvc = UsePortableMsvc $bt
        Tool "msvc" "found" $bt
    }
}

$ninja = $null
if ($msvc) {
    $c = Get-Command ninja -ErrorAction SilentlyContinue
    if ($c) { $ninja = $c.Source; Tool "ninja" "found" $ninja }
    elseif (Test-Path "$tools\ninja\ninja.exe") { $ninja = "$tools\ninja\ninja.exe"; Tool "ninja" "found" $ninja }
    else {
        Tool "ninja" "downloading" "$tools\ninja"
        $a = LatestAsset "ninja-build/ninja" '^ninja-win\.zip$'
        Download $a.browser_download_url "$tools\ninja.zip"
        Unzip "$tools\ninja.zip" "$tools\ninja"
        $ninja = "$tools\ninja\ninja.exe"
        if (-not (Test-Path $ninja)) { Fail "Ninja did not unpack as expected ($ninja missing)." }
        Remember "folder $tools\ninja"
        Tool "ninja" "installed" $ninja
    }
}

$cmake = $null
$c = Get-Command cmake -ErrorAction SilentlyContinue
$bundled = if ($vs) { Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" } else { "" }
if ($c) { $cmake = $c.Source }
elseif ($bundled -and (Test-Path $bundled)) { $cmake = $bundled }
elseif (Test-Path "$tools\cmake\bin\cmake.exe") { $cmake = "$tools\cmake\bin\cmake.exe" }
if ($cmake) { Tool "cmake" "found" $cmake }
else {
    Tool "cmake" "downloading" "$tools\cmake"
    $a = LatestAsset "Kitware/CMake" '^cmake-[0-9.]+-windows-x86_64\.zip$'
    Download $a.browser_download_url "$tools\cmake.zip"
    Unzip "$tools\cmake.zip" "$tools\cmake"
    $cmake = "$tools\cmake\bin\cmake.exe"
    if (-not (Test-Path $cmake)) { Fail "CMake did not unpack as expected ($cmake missing)." }
    Remember "folder $tools\cmake"
    Tool "cmake" "installed" $cmake
}

if ($Target -eq "android") {
    $jdk = Join-Path $tools "jdk17"
    if (Test-Path "$jdk\bin\java.exe") { Tool "jdk17" "found" $jdk }
    else {
        Tool "jdk17" "downloading" $jdk
        Download "https://api.adoptium.net/v3/binary/latest/17/ga/windows/x64/jdk/hotspot/normal/eclipse" "$tools\jdk17.zip"
        Unzip "$tools\jdk17.zip" $jdk
        if (-not (Test-Path "$jdk\bin\java.exe")) { Fail "the JDK did not unpack as expected." }
        Remember "folder $jdk"
        Tool "jdk17" "installed" $jdk
    }
    $env:JAVA_HOME = $jdk

    $py = $null
    foreach ($n in @("python", "py")) {
        $c = Get-Command $n -ErrorAction SilentlyContinue
        if ($c -and $c.Source -notlike "*\WindowsApps\*") {
            & $c.Source -c "import sys; sys.exit(0 if sys.version_info[0] == 3 else 1)" 2>$null
            if ($LASTEXITCODE -eq 0) { $py = $c.Source; break }
        }
    }
    if ($py) { Tool "python" "found" $py }
    elseif (Test-Path "$tools\python\python.exe") { Tool "python" "found" "$tools\python"; $env:PATH = "$tools\python;$env:PATH" }
    else {
        Tool "python" "downloading" "$tools\python"
        Download "https://www.python.org/ftp/python/3.12.10/python-3.12.10-embed-amd64.zip" "$tools\python.zip"
        Unzip "$tools\python.zip" "$tools\python"
        if (-not (Test-Path "$tools\python\python.exe")) { Fail "Python did not unpack as expected." }
        Remember "folder $tools\python"
        $env:PATH = "$tools\python;$env:PATH"
        Tool "python" "installed" "$tools\python"
    }

    $sdk = Join-Path $tools "android-sdk"
    $sdkm = "$sdk\cmdline-tools\latest\bin\sdkmanager.bat"
    if (Test-Path $sdkm) { Tool "android-cmdline-tools" "found" $sdk }
    else {
        Tool "android-cmdline-tools" "downloading" $sdk
        $old = $ProgressPreference; $ProgressPreference = "SilentlyContinue"
        try { [xml]$repo = (Invoke-WebRequest -Uri "https://dl.google.com/android/repository/repository2-3.xml" -UseBasicParsing -Headers @{ "User-Agent" = $Agent }).Content }
        finally { $ProgressPreference = $old }
        $url = $null
        foreach ($p in $repo.SelectNodes("//*[local-name()='remotePackage'][@path='cmdline-tools;latest']")) {
            foreach ($a in $p.SelectNodes(".//*[local-name()='archive']")) {
                $os = $a.SelectSingleNode(".//*[local-name()='host-os']")
                $u = $a.SelectSingleNode(".//*[local-name()='url']")
                if ($os -and $u -and $os.InnerText -eq "windows") { $url = "https://dl.google.com/android/repository/" + $u.InnerText; break }
            }
        }
        if (-not $url) { Fail "could not find Google's Android command-line tools for Windows." }
        New-Item -ItemType Directory -Force "$sdk\cmdline-tools" | Out-Null
        Download $url "$tools\cmdline-tools.zip"
        Unzip "$tools\cmdline-tools.zip" "$sdk\cmdline-tools\latest"
        if (-not (Test-Path $sdkm)) { Fail "the Android command-line tools did not unpack as expected." }
        Remember "folder $sdk"
        Tool "android-cmdline-tools" "installed" $sdk
    }
    $env:ANDROID_HOME = $sdk; $env:ANDROID_SDK_ROOT = $sdk
    $env:ANDROID_USER_HOME = Join-Path $tools "android-user"; $env:GRADLE_USER_HOME = Join-Path $tools "gradle"
    Remember "folder $env:ANDROID_USER_HOME"; Remember "folder $env:GRADLE_USER_HOME"
    $sdkPkgs = @("platforms;android-35", "build-tools;34.0.0", "ndk;$NdkVer", "cmake;3.22.1")
    $missing = @($sdkPkgs | Where-Object { -not (Test-Path (Join-Path $sdk ($_ -replace ';', '\'))) })
    if (-not $missing.Count) { Tool "android-sdk" "found" $sdk }
    else {
        Say "Google's Android SDK packages ($($sdkPkgs -join ', ')) need their licences accepted."
        Say "Read them with: `"$sdkm`" --sdk_root=`"$sdk`" --licenses"
        if (-not (Ask "android-license" "Accept the Android SDK licences and download the packages (about 3 GB, into $sdk)?" $AcceptAndroidLicense)) {
            Fail "the Android SDK licences were not accepted."
        }
        (@("y") * 50) | & $sdkm "--sdk_root=$sdk" --licenses | Out-Null
        Tool "android-sdk" "installing" $sdk
        Run $sdkm (@("--sdk_root=$sdk") + $sdkPkgs) "Installing the Android SDK packages"
        Tool "android-sdk" "installed" $sdk
    }
}

function Fwd($p) { return $p -replace '\\', '/' }
if ($msvc) {
    $genName = "Ninja Multi-Config"
    $gen = @("-G", $genName, "-DCMAKE_MAKE_PROGRAM=$(Fwd $ninja)", "-DCMAKE_C_COMPILER=$(Fwd $msvc.cl)",
             "-DCMAKE_CXX_COMPILER=$(Fwd $msvc.cl)", "-DCMAKE_RC_COMPILER=$(Fwd $msvc.rc)", "-DCMAKE_MT=$(Fwd $msvc.mt)",
             "-DCMAKE_CONFIGURATION_TYPES=Release", "-DCMAKE_TRY_COMPILE_CONFIGURATION=Release")
} else {
    $genName = "Visual Studio 17 2022"
    $gen = @("-G", $genName, "-A", "x64")
}
function FreshIfOtherGenerator($dir) {
    $cache = Join-Path $dir "CMakeCache.txt"
    if ((Test-Path $cache) -and -not (Select-String -LiteralPath $cache -SimpleMatch "CMAKE_GENERATOR:INTERNAL=$genName" -Quiet)) {
        Say "Build files in $dir were made with another compiler setup: starting them again."
        Remove-Item -Recurse -Force $dir
    }
}

Step 6 "sources" "Getting the sources"
if (Test-Path (Join-Path $src ".git")) {
    Say "Already there: updating."
    Run $git @("-C", $src, "pull", "--ff-only") "Updating the repository"
} else {
    $argv = @("clone", "--depth", "1")
    if ($Branch) { $argv += @("--branch", $Branch) }
    Run $git ($argv + @($RepoUrl, $src)) "Cloning $RepoUrl"
}
& $git -C $src submodule update --init --recursive --depth 1
if ($LASTEXITCODE -ne 0) {
    Say "Shallow submodule fetch refused; fetching them in full."
    Run $git @("-C", $src, "submodule", "update", "--init", "--recursive") "Getting the submodules"
}
$env:TEMP = $work; $env:TMP = $work      # build temp files on the same drive

Step 7 "recompiler" "Building the recompiler"
$rc = Join-Path $src "psprecomp"
FreshIfOtherGenerator "$rc\build"
Run $cmake (@("-S", $rc, "-B", "$rc\build") + $gen) "Configuring the recompiler"
Run $cmake @("--build", "$rc\build", "--config", "Release", "--target", "allegrexrecomp") "Building the recompiler"
$recomp = Join-Path $rc "build\tools\allegrexrecomp\Release\allegrexrecomp.exe"
if (-not (Test-Path $recomp)) { Fail "the recompiler was not built ($recomp)." }

Step 8 "eboot" "Taking the EBOOT out of your disc image (the ISO is only read)"
Get-ChildItem $work -Filter "*SYSDIR_EBOOT.BIN" -ErrorAction SilentlyContinue | Remove-Item -Force
Run $recomp @("extract", $Iso, "PSP_GAME/SYSDIR/EBOOT.BIN", $work) "Reading the ISO"
$eboot = Get-ChildItem $work -Filter "*SYSDIR_EBOOT.BIN" | Select-Object -First 1
if (-not $eboot) { Fail "the ISO has no PSP_GAME/SYSDIR/EBOOT.BIN. Is it a PSP game disc?" }

Add-Type -TypeDefinition @"
public static class EbootCheck {
    public static string Why(byte[] b) {
        if (b.Length >= 4 && b[0] == 0x7E && b[1] == 0x50 && b[2] == 0x53 && b[3] == 0x50)
            return "it is encrypted (~PSP); this disc is not the release the recomp supports";
        if (b.Length < 52 || b[0] != 0x7F || b[1] != 0x45 || b[2] != 0x4C || b[3] != 0x46)
            return "it is not a PSP ELF";
        const uint LO = 0x08804040u, HI = 0x08DFC170u;
        uint phoff = System.BitConverter.ToUInt32(b, 0x1C);
        int phentsize = System.BitConverter.ToUInt16(b, 0x2A), phnum = System.BitConverter.ToUInt16(b, 0x2C);
        for (int i = 0; i < phnum && phoff + (i + 1) * phentsize <= b.Length; i++) {
            int p = (int)phoff + i * phentsize;
            uint type = System.BitConverter.ToUInt32(b, p), off = System.BitConverter.ToUInt32(b, p + 4);
            uint vaddr = System.BitConverter.ToUInt32(b, p + 8), filesz = System.BitConverter.ToUInt32(b, p + 16);
            if (type != 1 || vaddr > LO || HI > vaddr + filesz) continue;
            long lo = off + (LO - vaddr), hi = off + (HI - vaddr);
            if (hi > b.Length) break;
            ulong h = 0xCBF29CE484222325UL;
            unchecked { for (long k = lo; k < hi; k++) h = (h ^ b[k]) * 0x100000001B3UL; }
            return h == 0xE94D5451B49E4AB4UL ? null : "it is not the NPJH50332 (Phantasy Star Portable 2 Infinity) EBOOT";
        }
        return "it is not the NPJH50332 (Phantasy Star Portable 2 Infinity) EBOOT";
    }
}
"@
$why = [EbootCheck]::Why([System.IO.File]::ReadAllBytes($eboot.FullName))
if ($why) { Fail "the disc's EBOOT cannot be used: $why." }
Say "EBOOT OK: Phantasy Star Portable 2 Infinity (NPJH50332)."

Step 9 "generate" "Generating the game's C code from your EBOOT"
$port = Join-Path $src "port"
New-Item -ItemType Directory -Force (Join-Path $port "gen") | Out-Null
Push-Location $port
try {
    $emitArgs = @("emit", $eboot.FullName, "gen", "recomp", "--hooks", "hooks.txt", "--fixes", "fixes.txt", "--switches", "switches.txt", "--fps30", "fps30.txt", "--siteload", "siteload.txt")
    if ($Target -eq "windows") { $emitArgs += "--hook-all" }
    Run $recomp $emitArgs "Generating the code"
} finally { Pop-Location }

if ($Target -eq "android") {
    Step 10 "compile" "Building the APK (this takes a while)"
    $game = Join-Path $Dest "Android"
    $andr = Join-Path $port "android"
    Set-Content -LiteralPath "$andr\local.properties" -Value ("sdk.dir=" + $sdk.Replace('\', '\\')) -Encoding ASCII
    Push-Location $andr
    try { Run "$andr\gradlew.bat" @("assembleRelease", "--no-daemon", "-Ppsp2iJobs=$Jobs") "Building the APK" }
    finally { Pop-Location }
    $apk = "$andr\app\build\outputs\apk\release\app-release.apk"
    if (-not (Test-Path $apk)) { Fail "the build finished but $apk is missing." }
    $lic = Join-Path $game "licenses"
    New-Item -ItemType Directory -Force $lic | Out-Null
    Copy-Item $apk (Join-Path $game "psp2i-android.apk") -Force
    $licFiles = @{ "$src\LICENSE" = "PSP2I_Recomp-LICENSE.txt"; "$rc\LICENSE" = "psprecomp-LICENSE.txt"; "$rc\THIRD_PARTY.txt" = "psprecomp-THIRD_PARTY.txt";
                   "$andr\deps\SDL\LICENSE.txt" = "SDL3-LICENSE.txt"; "$src\psp2i_atrac\COPYING.LGPLv2.1" = "psp2i_atrac-COPYING.LGPLv2.1" }
    foreach ($f in $licFiles.Keys) { if (Test-Path $f) { Copy-Item $f (Join-Path $lic $licFiles[$f]) -Force } }
} else {
    Step 10 "compile" "Compiling the game (this takes a while)"
    $game = Join-Path $Dest "Game"
    FreshIfOtherGenerator "$port\build-prod"
    Run $cmake (@("-S", $port, "-B", "$port\build-prod", "-DPSP2I_PROD=ON", "-DPSP2I_PROD_DIR=$game") + $gen) "Configuring the game"
    Run $cmake @("--build", "$port\build-prod", "--config", "Release", "--parallel", "--target", "psp2i") "Compiling the game"
    if (-not (Test-Path (Join-Path $game "psp2i.exe"))) { Fail "the build finished but $game\psp2i.exe is missing." }
    Copy-Item $eboot.FullName (Join-Path $game "EBOOT.BIN") -Force
    New-Item -ItemType Directory -Force (Join-Path $game "GameData") | Out-Null
}

Step 11 "done" "Done"
if ($Target -eq "android") {
    Say "The APK is in: $game\psp2i-android.apk"
    Say "Install it on an arm64 Android 7.0+ device; on first start it asks for your .iso and your GameData folder."
    Say "It contains your game's code: keep it to yourself."
} else {
    Say "The game is in: $game"
    Say "To play: put your .iso in $game (or in $game\GameData), then start psp2i.exe."
    Say "(The setup does not copy the ISO, to save disk space.)"
}
if (Ask "clean-build" "Delete the build files (about 1 GB)? The game stays; a later update rebuilds them." $CleanBuild) {
    Remove-Item -Recurse -Force "$port\build-prod", "$rc\build", "$port\gen", "$port\android\app\build", "$port\android\app\.cxx",
        "$port\android\build", "$port\android\.gradle", "$port\android\deps" -ErrorAction SilentlyContinue
    Say "Build files deleted."
}
$folders = Remembered "folder "
if ($folders.Count) {
    Say "Tools this setup downloaded (each is only a folder; tools you already had are not listed):"
    $folders | ForEach-Object { Say "  $($_.Substring(7))" }
    Say "Keeping them makes the next update faster; without them it downloads them again."
    if (Ask "delete-tools" "Delete the downloaded tools?" $DeleteTools) {
        foreach ($f in $folders) { Remove-Item -Recurse -Force $f.Substring(7) -ErrorAction SilentlyContinue }
        Remove-Item -Force $manifest -ErrorAction SilentlyContinue
        Say "Deleted."
    }
}
Emit "DONE" $game
exit 0
