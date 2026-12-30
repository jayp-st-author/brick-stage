param([string]$Work,[string]$Rom,[string]$UsRom)
$ErrorActionPreference='Stop'
if (!$Rom -and !$UsRom) { throw 'Specify LEGO Rock Band DS with -Rom (Europe), -UsRom (USA), or both.' }
$eu=$us=''
if ($Rom) {
    $eu="$Work/blr3"
    python -I "$PSScriptRoot/recompile.py" $Rom $eu | Out-Host
    if ($LASTEXITCODE) { throw 'Could not compile -Rom (Europe).' }
}
if ($UsRom) {
    $us="$Work/blre"
    python -I "$PSScriptRoot/recompile.py" $UsRom $us --usa | Out-Host
    if ($LASTEXITCODE) { throw 'Could not compile -UsRom (USA).' }
}
"-DBANKS=$eu","-DUSBANKS=$us"
