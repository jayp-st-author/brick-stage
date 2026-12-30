param([string]$Work)
$ErrorActionPreference='Stop'
$rev='1433173220a7eaede6a9ed7a18e94117be1821e0'
$archive="$work/rcheevos-12.5.0.zip"
$rc="$work/rcheevos-$rev"
if (!(Test-Path -LiteralPath $archive)) {
    Invoke-WebRequest "https://codeload.github.com/RetroAchievements/rcheevos/zip/$rev" -OutFile $archive
}
if ((Get-FileHash -LiteralPath $archive).Hash -ne '044D51D6A206EBEF00536B9CD31C9B90310D99FE0F760A5CBF250AFF1C821312') {
    throw 'Unexpected rcheevos archive.'
}
if (!(Test-Path -LiteralPath "$rc/src/rc_client.c")) { Expand-Archive -LiteralPath $archive -DestinationPath $work }
$rc
