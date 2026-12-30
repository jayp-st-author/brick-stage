#Requires -Version 7.4
param([ValidateSet('arm64-v8a','x86_64')]$Abi='arm64-v8a',
      [string]$Work=$(if ($env:BRICKSTAGE_WORK) {$env:BRICKSTAGE_WORK} else {"$PSScriptRoot\.work\build"}),
      [string]$Rom,[string]$UsRom,[string]$OutputApk,
      [string]$Sdk=$env:ANDROID_HOME,[string]$Ndk=$env:ANDROID_NDK_HOME,[string]$Jdk=$env:JAVA_HOME,
      [string]$Keystore=$env:BRICKSTAGE_KEYSTORE)
$ErrorActionPreference='Stop'
$PSNativeCommandUseErrorActionPreference=$true
$work=$Work.Replace('\','/')
$banks=& "$PSScriptRoot/build-banks.ps1" $work $Rom $UsRom
if (!$Sdk -or !$Ndk -or !$Jdk) { throw 'Set ANDROID_HOME, ANDROID_NDK_HOME and JAVA_HOME or pass -Sdk, -Ndk and -Jdk.' }
$tools="$sdk\build-tools\36.0.0"
$android="$sdk\platforms\android-35\android.jar"
$jdk="$Jdk\bin"
$ndk=$Ndk.Replace('\','/')
$ninja=(Get-Command ninja.exe).Source.Replace('\','/')
$bin="$work/package-$Abi"
$lib="lib/$Abi/libstage.so"
New-Item -ItemType Directory -Force -Path "$bin/lib/$Abi","$bin/classes" | Out-Null
$rc=& "$PSScriptRoot/build-rcheevos.ps1" $work
$options=@("-DRC=$rc","-DCMAKE_MAKE_PROGRAM=$ninja","-DCMAKE_TOOLCHAIN_FILE=$ndk/build/cmake/android.toolchain.cmake",
    "-DANDROID_ABI=$Abi","-DANDROID_PLATFORM=android-31","-DCMAKE_BUILD_TYPE=Release")+$banks
cmake -S $PSScriptRoot -B "$work/native-$Abi" -G Ninja @options
cmake --build "$work/native-$Abi" --target stage --parallel 2
$symbols=(& "$ndk/toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-nm.exe" -C "$work/native-$Abi/libstage.so") -join "\n"
$entries='GameData::frame(','readPad(','adx('
if ($Rom) { $entries+='nextBlock(' }
if ($UsRom) { $entries+='nextBlockUS(' }
foreach ($name in $entries) {
    if (!$symbols.Contains($name)) { throw "Missing compiled entry $name" }
}
foreach ($name in 'AAudioStreamBuilder_setDataCallback','AAudioStream_getTimestamp','video::command','glDrawArrays','Java_app_brickstage_Game_drawPanel','Java_app_brickstage_Game_touchRow','rc_client_do_frame','rc_hash_generate','Java_app_brickstage_Retro_step') {
    if (!$symbols.Contains($name)) { throw "Missing native output symbol $name" }
}
if ($symbols -match 'melonDS|FreeBIOS|ARMInterpreter|ARMInstrTable|THUMBInstrTable|ARMJIT::CompileBlock|SPU::ReadOutput|blip_read_samples') {
    throw 'Unexpected legacy dependency.'
}
& "$ndk/toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-strip.exe" -o "$bin/$lib" "$work/native-$Abi/libstage.so"
& "$tools\aapt2.exe" compile --dir "$PSScriptRoot/res" -o "$bin/resources.zip"
& "$tools\aapt2.exe" link -o "$bin/base.apk" -I $android --manifest "$PSScriptRoot/AndroidManifest.xml" "$bin/resources.zip"
& "$jdk\javac.exe" -encoding UTF-8 --release 11 -classpath $android -d "$bin/classes" "$PSScriptRoot/Game.java" "$PSScriptRoot/FrameCap.java" "$PSScriptRoot/Band.java" "$PSScriptRoot/Retro.java" "$PSScriptRoot/SaveFiles.java"
$classes = 'Game','Game$Panel','FrameCap','Band','Band$Peer','Retro','SaveFiles' | ForEach-Object { '-C'; "$bin/classes"; "app/brickstage/$_.class" }
& "$jdk\jar.exe" cf "$bin/app.jar" @classes
& "$jdk\java.exe" -cp "$tools\lib\d8.jar" com.android.tools.r8.D8 --min-api 31 --lib $android --output $bin "$bin/app.jar"
New-Item -ItemType Directory -Force -Path "$bin/assets" | Out-Null
Copy-Item -LiteralPath "$rc/LICENSE" -Destination "$bin/assets/rcheevos-LICENSE.txt"
& "$jdk\jar.exe" uf "$bin/base.apk" -C $bin classes.dex -C $bin $lib -C $bin assets/rcheevos-LICENSE.txt
& "$tools\zipalign.exe" -f -P 16 4 "$bin/base.apk" "$bin/aligned.apk"
$pass='pass:android'
if (!$Keystore) {
    $Keystore="$work/debug.keystore"
    if (!(Test-Path -LiteralPath $Keystore)) {
        & "$jdk\keytool.exe" -genkeypair -keystore $Keystore -storepass android -keypass android -alias androiddebugkey -keyalg RSA -keysize 2048 -validity 10000 -dname 'CN=Android Debug,O=Android,C=US'
    }
} elseif ($env:BRICKSTAGE_KEYSTORE_PASSWORD) { $pass='env:BRICKSTAGE_KEYSTORE_PASSWORD' }
$apk=$OutputApk ? $OutputApk : "$work/BrickStage-$Abi.apk"
& "$jdk\java.exe" -jar "$tools\lib\apksigner.jar" sign --ks $Keystore --ks-pass $pass --v4-signing-enabled false --out $apk "$bin/aligned.apk"
& "$jdk\java.exe" -jar "$tools\lib\apksigner.jar" verify --verbose $apk
$expected=@('AndroidManifest.xml','resources.arsc','classes.dex',$lib,'assets/rcheevos-LICENSE.txt',
    'res/drawable/icon.xml','res/drawable-nodpi-v4/icon_foreground.png')
$actual=& "$jdk\jar.exe" tf $apk | Where-Object { $_ -notmatch '^META-INF/([^/]+\.(SF|RSA|DSA|EC)|MANIFEST\.MF)$' }
$diff=Compare-Object -CaseSensitive $expected $actual
if ($diff) { throw "APK contents differ: $($diff.InputObject)" }
Get-FileHash -LiteralPath $apk

