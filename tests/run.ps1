#Requires -Version 7.4
param([string]$Rom,
      [string]$Work=$(if ($env:BRICKSTAGE_WORK) {$env:BRICKSTAGE_WORK} else {"$(Split-Path $PSScriptRoot)\.work\build"}),
      [ValidateSet('All','Build','Core','Import','Quickplay')][string]$Part='All',
      [string]$Folder,[string]$Save069,[string]$Tones,[string]$Export,[string]$Disc,[string]$Songs,[string]$SongPack,[string]$UsRom,[switch]$Tour,[switch]$Stars,[string]$ReturnedSave,
      [string]$Jdk=$env:JAVA_HOME)
$ErrorActionPreference='Stop'
$PSNativeCommandUseErrorActionPreference=$true
if (!$Rom) { throw 'Tests require -Rom (Europe). Add -UsRom to also test USA.' }
if ($Folder -and $Save069 -and !$UsRom) { throw 'The BLRE save test also requires -UsRom (USA).' }
$rom=(Resolve-Path -LiteralPath $Rom).Path
$root=Split-Path -Parent $PSScriptRoot
$Work=$Work.Replace('\','/')
$generated="$Work/blr3"
$bin="$Work/roomtest"
if($Part -in 'Build','All') {
    if (!$Jdk) { throw 'Set JAVA_HOME or pass -Jdk.' }
    $jdk="$Jdk\bin"
    python -I "$root/recompile.py" $rom $generated
    & "$jdk/javac.exe" -encoding UTF-8 --release 11 -d "$Work/roomtest" "$root/Band.java" "$PSScriptRoot/RoomTest.java" "$root/FrameCap.java" "$PSScriptRoot/FrameCapTest.java"
    & "$jdk/java.exe" -ea -cp "$Work/roomtest" app.brickstage.FrameCapTest
    g++ -O2 -std=c++17 -I"$root/native" "$PSScriptRoot/clicks.cpp" -o "$bin/clicks.exe"
    & "$bin/clicks.exe"
    & "$jdk/java.exe" -cp "$Work/roomtest" app.brickstage.RoomTest
    & "$jdk/java.exe" -cp "$Work/roomtest" app.brickstage.RoomTest rock-band-3

    g++ -O2 -std=c++17 -I"$root/native" "$PSScriptRoot/fullscreen.cpp" "$root/native/panels.cpp" "$root/native/geometry.cpp" -o "$bin/fullscreen.exe"
    & "$bin/fullscreen.exe"

    $banks=@($generated)
    if ($UsRom -or $Tour) {
        if ($Tour -and (!$Songs -or !$UsRom)) { throw 'Tour tests require -UsRom and -Songs (raw RB3 USA .nds).' }
        if ($Tour -and (Get-FileHash -LiteralPath $Songs).Hash -ne 'ad5cddaae59af5468b916ff3d4189f79cd15e47deaa1f503a63214fb8a80350a') {
            throw 'Expected the verified Rock Band 3 DS USA cartridge.'
        }
        $usRom=(Resolve-Path -LiteralPath $UsRom).Path
        if($Songs){$songs=(Resolve-Path -LiteralPath $Songs).Path}
        if($ReturnedSave){$ReturnedSave=(Resolve-Path -LiteralPath $ReturnedSave).Path}
        python -I "$root/recompile.py" $usRom "$Work/blre" --usa
        $banks+="$Work/blre"
    }
    $files=@(Get-ChildItem -LiteralPath $banks -File | Where-Object { $_.Name -match '^(dispatch|code\d+)\.cpp$' })
    $rc=& "$root/build-rcheevos.ps1" $Work
    $usBanks=if($UsRom){"$Work/blre"}else{''}
    cmake -S $root -B "$Work/headless" -G Ninja -DHEADLESS=ON "-DBANKS=$generated" "-DUSBANKS=$usBanks" "-DRC=$rc" -DCMAKE_BUILD_TYPE=Release
    cmake --build "$Work/headless" --parallel 2
    $files | ForEach-Object -ThrottleLimit 2 -Parallel {
        $obj=[IO.Path]::ChangeExtension($_.FullName,'o')
        if ((Test-Path -LiteralPath $obj) -and
            (Get-Item -LiteralPath $obj).LastWriteTime -gt $_.LastWriteTime -and
            (Get-Item -LiteralPath $obj).LastWriteTime -gt (Get-Item "$using:root/native/game.h").LastWriteTime) {return}
        g++ -O1 -std=c++17 -Wno-overflow -I"$using:root/native" -c $_.FullName -o $obj
        if ($LASTEXITCODE) {throw "Could not compile $($_.Name)"}
    }
    $objects=$files | ForEach-Object { [IO.Path]::ChangeExtension($_.FullName,'o') }
    $z=if(Test-Path -LiteralPath "$Work/libz.a"){"$Work/libz.a"}else{"-lz"}
    $common=@("$Work/headless/libheadless.a","$Work/headless/librcheevos.a",$z,"-lbcrypt")
    if($Tour) {
        $dir=New-Item -ItemType Directory -Path "$Work/tour-$([guid]::NewGuid())"
        $exe="$dir/tour.exe"
        g++ -O2 -std=c++17 -DBRICK_DUAL -I"$root/native" -o $exe "$PSScriptRoot/tour.cpp" `
            "$root/native/runtime.cpp" @objects @common
        & "$jdk/javac.exe" --release 11 -d $dir "$root/SaveFiles.java" "$PSScriptRoot/SaveTest.java"
        Push-Location $dir
        try {
            $buttons=@()
            if($Stars){$buttons+='--stars'}
            & $exe $usRom $songs @buttons
            $params=@('tour.packet')
            if($ReturnedSave){$params+=$ReturnedSave}
            & "$jdk/java.exe" -cp . app.brickstage.SaveTest @params
            if($ReturnedSave){
                $packet=(Get-Item 'pair-*/returned.packet').FullName
                & $exe $usRom $songs $packet @buttons
            }
        } finally { Pop-Location }
        return
    }
    $flags=@('-std=c++17','-O3',"-I$root/native")
    if($UsRom){$flags+='-DBRICK_DUAL'}
    g++ @flags -c "$root/native/runtime.cpp" -o "$generated/runtime.o"
    g++ @flags -DsongTime=gameTime -c "$root/native/runtime.cpp" -o "$generated/gametime.o"
    $checks='quickplay','menu','folder','delay','deleted','sync'
    if($Songs -and $SongPack){$checks+='starts'}
    if($Tones){$checks+='custom','editor'}
    foreach($check in $checks) {
        $clock=if($check -in 'delay','sync','starts','custom'){'gametime'}else{'runtime'}
        g++ @flags "$PSScriptRoot/$check.cpp" "$generated/$clock.o" @objects @common -o "$bin/$check.exe"
    }
    g++ @flags "$PSScriptRoot/download.cpp" -lwinhttp -lws2_32 -o "$bin/download.exe"
    & "$bin/download.exe"
    g++ @flags "$PSScriptRoot/models.cpp" "$root/native/video.cpp" "$root/native/geometry.cpp" -lopengl32 -lgdi32 -o "$bin/models.exe"
    & "$bin/models.exe"
    if($Songs -and $SongPack) {
        g++ @flags "$PSScriptRoot/chart.cpp" @common -o "$bin/chart.exe"
        & "$bin/chart.exe" $Songs $SongPack
    }
    g++ @flags -municode "$PSScriptRoot/import.cpp" @common -lpsapi -o "$bin/import.exe"
    if($Part -eq 'Build'){return}
}
if($Part -in 'Import','All'){
    if($Folder -and $Save069){
        $scratch=New-Item -ItemType Directory "$Work/scan-$([guid]::NewGuid())"
        & "$bin/folder.exe" $Folder $scratch $Save069 $UsRom
    }
    python -I "$PSScriptRoot/import.py" --fuzz "$bin/import.exe" --work $Work
    if($Export -and $Disc) {
        python -I "$PSScriptRoot/import.py" --transactions "$bin/import.exe" $Export $Disc --work $Work
    }
    if($Part -eq 'Import'){return}
}
$reference=$rom
$exe="$bin/quickplay.exe"
foreach($region in @($reference,$UsRom)) {
    if(!$region){continue}
    $rom=$region
    if($Part -ne 'Quickplay'){
        & "$bin/menu.exe" $rom
        & "$bin/sync.exe" $rom
        if($Songs -and $SongPack){& "$bin/starts.exe" $rom $Songs $SongPack}
        if($Tones) {
            $dir=New-Item -ItemType Directory "$Work/editor-$([guid]::NewGuid())"
            & "$bin/editor.exe" $rom $dir "$Tones/tone.wav"
            $dir=New-Item -ItemType Directory "$Work/custom-$([guid]::NewGuid())"
            $sources=@()
            if($Songs -and $SongPack){$sources=@($Songs,$SongPack)}
            & "$bin/custom.exe" $rom $dir "$Tones/tone.wav" "$Tones/tone.mp3" "$Tones/tone.ogg" @sources
        }
        $runs='0 0 0','80 60 140','0 0 140' | ForEach-Object -ThrottleLimit 3 -Parallel {
            $line=& "$using:bin/delay.exe" $using:rom 9 3 @($_ -split ' ') 2>$null
            [pscustomobject]@{Case=$_;Hits=[int]($line -split ' ')[0];Misses=[int]($line -split ' ')[1]}
        }
        $on,$set,$late='0 0 0','80 60 140','0 0 140' | ForEach-Object { $c=$_; $runs | Where-Object Case -eq $c }
        if ($on.Hits -lt 200 -or [math]::Abs($on.Hits-$set.Hits) -gt 4 -or [math]::Abs($on.Misses-$set.Misses) -gt 2 -or $late.Misses -lt 100) {
            throw "Delay correction changed play: $($runs | Out-String)"
        }
        @{'ea3ba3a0'=@(); 'b3cf62ba'=@('ea3ba3a0','a524b29d'); '921ffbe7'=@('ea3ba3a0','a524b29d','b3cf62ba','ad9cb1e8','f2145028')}.GetEnumerator() | ForEach-Object {
            $song=& "$bin/deleted.exe" $rom 3 - @($_.Value) 2>$null
            if ($song -ne $_.Key) { throw "Row 3 is $song instead of $($_.Key) after deleting $($_.Value)" }
        }
    }
    if($Part -eq 'Core'){continue}
    $env:BRICK_TEST_USA=if($rom -eq $UsRom){$UsRom}else{$null}
    $matrix=if($env:BRICK_TEST_USA){'usa'}else{'europe'}
    python -I "$PSScriptRoot/songs.py" $exe $reference "$Work/$matrix"
    if ($SongPack) {
        $sources=@()
        if ($Songs) { $sources+=$Songs }
        python -I "$PSScriptRoot/songs.py" $exe $reference "$Work/$matrix-unplugged" @sources --pack $SongPack
    } elseif ($Songs) { python -I "$PSScriptRoot/songs.py" $exe $reference "$Work/$matrix-rb3" $Songs }
}
