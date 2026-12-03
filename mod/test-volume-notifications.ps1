$ErrorActionPreference='Stop'
$root=$PSScriptRoot
$testTemp=Join-Path $root 'build-temp'
New-Item -ItemType Directory -Force $testTemp | Out-Null
$oldTemp=$env:TEMP; $oldTmp=$env:TMP; $oldPath=$env:PATH
$env:TEMP=$testTemp; $env:TMP=$testTemp
Push-Location 'C:/Program Files/Windhawk/Compiler'
try {
 & './bin/clang++.exe' '-std=c++23' '-O1' '-DUNICODE' '-D_UNICODE' '-DWIN32_LEAN_AND_MEAN' '-D_WIN32_WINNT=0x0A00' '-DWINVER=0x0A00' '-DNTDDI_VERSION=0x0A000008' '-target' 'x86_64-w64-mingw32' (Join-Path $root 'volume-notification-tests.cpp') '-lole32' '-loleaut32' '-lruntimeobject' '-lshlwapi' '-lpowrprof' '-o' (Join-Path $testTemp 'volume-notification-tests.exe')
 if($LASTEXITCODE){throw "Notification test compilation failed: $LASTEXITCODE"}
 $env:PATH='C:/ProgramData/Windhawk/Engine/Mods/64;'+$oldPath
 $results=@(& (Join-Path $testTemp 'volume-notification-tests.exe'))
 $testExit=$LASTEXITCODE
 $results | Write-Output
 if($testExit -or @($results | Where-Object { $_ -like 'PASS:*' }).Count -ne 6){
   throw "Notification tests did not complete successfully (exit $testExit)"
 }
} finally {
 Pop-Location
 $env:TEMP=$oldTemp; $env:TMP=$oldTmp; $env:PATH=$oldPath
}
