$ErrorActionPreference='Stop'
$root=$PSScriptRoot
$testTemp=Join-Path $root 'build-temp'
New-Item -ItemType Directory -Force $testTemp | Out-Null
$oldTemp=$env:TEMP;$oldTmp=$env:TMP;$oldPath=$env:PATH
$env:TEMP=$testTemp;$env:TMP=$testTemp
Push-Location 'C:/Program Files/Windhawk/Compiler'
try{
 & './bin/clang++.exe' '-std=c++23' '-O1' '-DUNICODE' '-D_UNICODE' '-DWIN32_LEAN_AND_MEAN' '-D_WIN32_WINNT=0x0A00' '-DWINVER=0x0A00' '-DNTDDI_VERSION=0x0A000008' '-target' 'x86_64-w64-mingw32' (Join-Path $root 'brightness-tests.cpp') '-o' (Join-Path $testTemp 'brightness-tests.exe')
 if($LASTEXITCODE){throw "Brightness test compilation failed: $LASTEXITCODE"}
 $env:PATH='C:/ProgramData/Windhawk/Engine/Mods/64;'+$oldPath
 & (Join-Path $testTemp 'brightness-tests.exe')
 if($LASTEXITCODE){throw "Brightness tests failed: $LASTEXITCODE"}
}finally{Pop-Location;$env:TEMP=$oldTemp;$env:TMP=$oldTmp;$env:PATH=$oldPath}
