# Builds BrickStage.exe with MinGW-w64 (g++, windres), CMake and Ninja from PATH.
param([string]$Work=$(if ($env:BRICKSTAGE_WORK) {$env:BRICKSTAGE_WORK} else {"$PSScriptRoot\.work\build"}),
      [string]$Rom,[string]$UsRom,[string]$Zlib="$Work/libz.a",
      [string]$Output="$PSScriptRoot\BrickStage-Windows")
$ErrorActionPreference='Stop'
function Check { if ($LASTEXITCODE) { throw "The last build step failed ($LASTEXITCODE)." } }
$work=$Work.Replace('\','/')
$banks=& "$PSScriptRoot/build-banks.ps1" $work $Rom $UsRom
$rc=& "$PSScriptRoot/build-rcheevos.ps1" $work
if(!(Test-Path -LiteralPath $Zlib)){ $Zlib=g++ '-print-file-name=libz.a'; Check }
$Zlib=(Resolve-Path -LiteralPath $Zlib).Path.Replace('\','/')
$symbols=nm $Zlib; Check
if($symbols -match '__imp_(inflate|crc32)$' -or !($symbols -match ' T inflate$')){
    throw 'Pass -Zlib with a static MinGW libz.a. The selected library requires a DLL.'
}
$options=@("-DZLIB_LIBRARY=$Zlib","-DRC=$rc","-DCMAKE_BUILD_TYPE=Release")+$banks
cmake -S $PSScriptRoot -B "$work/windows" -G Ninja @options; Check
cmake --build "$work/windows" --parallel 2; Check
$imports=objdump -p "$work/windows/BrickStage.exe"; Check
if($imports -match 'DLL Name: .*zlib'){throw 'The release executable requires a zlib DLL.'}
g++ -O2 -std=c++17 -static -DBRICK_LAN_TEST -D_WIN32_WINNT=0x0A00 "-I$PSScriptRoot/native" "$PSScriptRoot/tests/windows.cpp" `
    "$PSScriptRoot/native/lan.cpp" -o "$work/windows/test.exe" -lws2_32 -liphlpapi; Check
& "$work/windows/test.exe" "$work/windows/test-$([guid]::NewGuid())"; Check
New-Item -ItemType Directory -Force -Path $Output | Out-Null
Copy-Item -LiteralPath "$work/windows/BrickStage.exe" -Destination $Output
Get-ChildItem -LiteralPath $Output
