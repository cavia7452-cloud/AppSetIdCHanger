# Builds the EasySpoof Zygisk module into a flashable Magisk zip.
# Requires: Android NDK (set $NDK below or via $env:ANDROID_NDK_HOME).

$ErrorActionPreference = "Continue"

$proj = $PSScriptRoot
$ndkHome = if ($env:ANDROID_NDK_HOME) { $env:ANDROID_NDK_HOME } else { "C:\android-build\sdk\ndk\26.1.10909125" }
$ndk = Join-Path $ndkHome "ndk-build.cmd"

if (-not (Test-Path $ndk)) { throw "ndk-build not found at $ndk" }

Write-Host "==> ndk-build"
& $ndk NDK_PROJECT_PATH=$proj APP_BUILD_SCRIPT="$proj\jni\Android.mk" NDK_APPLICATION_MK="$proj\jni\Application.mk" -j4
if ($LASTEXITCODE -ne 0) { throw "ndk-build failed ($LASTEXITCODE)" }

# ---- Build the LSPlant callback DEX (com.easyspoof.spoof.Hooker / Spoof) ----
$sdk = if ($env:ANDROID_SDK_ROOT) { $env:ANDROID_SDK_ROOT } else { "C:\android-build\sdk" }
$jdkHome = if ($env:JAVA_HOME) { $env:JAVA_HOME } else { "C:\android-build\jdk\jdk-17.0.19+10" }
$env:JAVA_HOME = $jdkHome
$androidJar = "$sdk\platforms\android-34\android.jar"
$d8 = "$sdk\build-tools\34.0.0\d8.bat"
$dexClasses = Join-Path $proj "build\dexclasses"
if (Test-Path $dexClasses) { Remove-Item -Recurse -Force $dexClasses }
New-Item -ItemType Directory -Force -Path $dexClasses | Out-Null
Write-Host "==> javac + d8 (spoof.dex)"
$javaFiles = (Get-ChildItem "$proj\module\java" -Recurse -Filter *.java).FullName
& "$jdkHome\bin\javac.exe" -source 8 -target 8 -Xlint:-options -cp $androidJar -d $dexClasses $javaFiles
if ($LASTEXITCODE -ne 0) { throw "javac failed" }
$classFiles = (Get-ChildItem $dexClasses -Recurse -Filter *.class).FullName
& $d8 --min-api 26 --lib $androidJar --output "$proj\module" $classFiles
if ($LASTEXITCODE -ne 0) { throw "d8 failed" }
if (Test-Path "$proj\module\spoof.dex") { Remove-Item "$proj\module\spoof.dex" -Force }
Rename-Item "$proj\module\classes.dex" "spoof.dex"

$ver = (Select-String -Path "$proj\module\module.prop" -Pattern '^version=(.+)$').Matches.Groups[1].Value
$stage = Join-Path $proj "dist\stage"
$dist  = Join-Path $proj "dist"
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory -Force -Path "$stage\zygisk" | Out-Null
New-Item -ItemType Directory -Force -Path "$stage\META-INF\com\google\android" | Out-Null

Write-Host "==> staging module files"
Copy-Item "$proj\module\module.prop"  "$stage\module.prop"
Copy-Item "$proj\module\customize.sh" "$stage\customize.sh"
Copy-Item "$proj\module\targets.txt"  "$stage\targets.txt"

# Standard Magisk installer stub (vendored in the module)
Copy-Item "$proj\module\META-INF\com\google\android\update-binary"  "$stage\META-INF\com\google\android\update-binary"
Copy-Item "$proj\module\META-INF\com\google\android\updater-script" "$stage\META-INF\com\google\android\updater-script"

# Default device profile (PROFILE_* keys); edit in the installed module dir to change device
Copy-Item "$proj\module\profile.conf" "$stage\profile.conf"

# Native libraries -> zygisk/<abi>.so
Copy-Item "$proj\libs\arm64-v8a\libeasyspoof.so" "$stage\zygisk\arm64-v8a.so"
Copy-Item "$proj\libs\x86_64\libeasyspoof.so"    "$stage\zygisk\x86_64.so"

# LSPlant (loaded via android_dlopen_ext) + callback DEX for Java-method hooks
Copy-Item "$proj\module\liblsplant_arm64.so"  "$stage\liblsplant_arm64.so"
Copy-Item "$proj\module\liblsplant_x86_64.so" "$stage\liblsplant_x86_64.so"
Copy-Item "$proj\module\spoof.dex"            "$stage\spoof.dex"

$zip = Join-Path $dist "EasySpoof-Zygisk-$ver.zip"
if (Test-Path $zip) { Remove-Item -Force $zip }
Write-Host "==> zipping -> $zip"
# Build the zip manually with FORWARD-SLASH entry names. Windows PowerShell 5.1's
# Compress-Archive writes backslash separators, which busybox unzip (used by the
# Magisk installer) mis-handles, flattening zygisk/ into a literal filename.
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$archive = [System.IO.Compression.ZipFile]::Open($zip, [System.IO.Compression.ZipArchiveMode]::Create)
try {
    $stageFull = (Resolve-Path $stage).Path.TrimEnd('\')
    Get-ChildItem -Path $stage -Recurse -File | ForEach-Object {
        $rel = $_.FullName.Substring($stageFull.Length + 1).Replace('\','/')
        [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
            $archive, $_.FullName, $rel,
            [System.IO.Compression.CompressionLevel]::Optimal) | Out-Null
    }
} finally {
    $archive.Dispose()
}

Write-Host "==> done"
Get-ChildItem $zip | Select-Object Name, @{N='KB';E={[math]::Round($_.Length/1KB,1)}}
