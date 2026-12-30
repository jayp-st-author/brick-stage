#Requires -Version 5.1
param([string]$Work=$(if ($env:BRICKSTAGE_WORK) {$env:BRICKSTAGE_WORK} else {"$(Split-Path $PSScriptRoot)\.work\build"}),
      [string]$Rom,[string]$Songs,[string]$Out)
$ErrorActionPreference='Stop'
$PSNativeCommandUseErrorActionPreference=$true
$root=Split-Path -Parent $PSScriptRoot
if (!$Rom -or !$Songs) { throw 'Specify -Rom (LEGO Rock Band DS) and -Songs (Rock Band 3 DS).' }
$Rom=(Get-Item -LiteralPath $Rom).FullName
$src="$Work/rcheevos-1433173220a7eaede6a9ed7a18e94117be1821e0"
$Songs=(Get-Item -LiteralPath $Songs).FullName
if (!$Out) { $Out="$Work/retrotest" }
$dir="$Out/$([guid]::NewGuid())"
New-Item -ItemType Directory -Force $dir | Out-Null
$flags=@("-I$src/include",'-DRC_NO_THREADS','-DRC_HASH_NO_DISC','-DRC_HASH_NO_ZIP','-DRC_HASH_NO_ENCRYPTED')
Push-Location "$src/src"
try {
    $sources=Get-Item rcheevos/*.c,rapi/*.c,rhash/hash.c,rhash/hash_rom.c,rhash/md5.c,rc_client.c,rc_util.c,rc_compat.c,rc_version.c
} finally {Pop-Location}
Push-Location $dir
try {
    gcc @flags -O1 -c $sources.FullName
    if ($LASTEXITCODE) { throw "rcheevos compile failed" }
    $objects=$sources | ForEach-Object { $_.BaseName+'.o' }
    g++ @flags -std=c++17 "$PSScriptRoot/retro.cpp" "$root/native/songs.cpp" "$root/native/chart.cpp" -o check.exe @objects -lwinhttp -lcrypt32 -lws2_32 -lz
    if ($LASTEXITCODE) { throw "retro compile failed" }
    & "$dir/check.exe" $Rom $Songs
    if ($LASTEXITCODE) { throw "retro test failed" }
} finally {Pop-Location}
