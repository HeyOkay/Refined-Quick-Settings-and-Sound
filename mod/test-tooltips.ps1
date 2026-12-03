$ErrorActionPreference='Stop'
$root=$PSScriptRoot
$testTemp=Join-Path $root 'build-temp'
New-Item -ItemType Directory -Force $testTemp | Out-Null
$oldTemp=$env:TEMP;$oldTmp=$env:TMP;$oldPath=$env:PATH
$env:TEMP=$testTemp;$env:TMP=$testTemp
$testExe=Join-Path $testTemp 'tooltip-tests.exe'
Push-Location 'C:/Program Files/Windhawk/Compiler'
try {
 & './bin/clang++.exe' '-std=c++23' '-O1' '-DUNICODE' '-D_UNICODE' '-DWIN32_LEAN_AND_MEAN' '-D_WIN32_WINNT=0x0A00' '-DWINVER=0x0A00' '-DNTDDI_VERSION=0x0A000008' '-target' 'x86_64-w64-mingw32' (Join-Path $root 'tooltip-tests.cpp') '-lole32' '-loleaut32' '-lruntimeobject' '-lpowrprof' '-luuid' '-o' $testExe
 if($LASTEXITCODE){throw "Tooltip test compilation failed: $LASTEXITCODE"}
 # UWP XAML hosting requires a maxversiontested manifest, even for controls
 # that are never attached to a visible window. Use the existing Win32 API.
 @'
import ctypes as C
from ctypes import wintypes as W
import sys

manifest=b'''<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
  <assemblyIdentity name="HeyOkay.NativeTooltipLifetimeTests" version="1.0.0.0" type="win32" processorArchitecture="amd64" />
  <compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1"><application>
    <maxversiontested Id="10.0.26100.0" />
    <supportedOS Id="{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}" />
  </application></compatibility>
</assembly>'''
k=C.WinDLL('kernel32',use_last_error=True)
k.BeginUpdateResourceW.argtypes=[W.LPCWSTR,W.BOOL];k.BeginUpdateResourceW.restype=W.HANDLE
k.UpdateResourceW.argtypes=[W.HANDLE,C.c_void_p,C.c_void_p,W.WORD,C.c_void_p,W.DWORD];k.UpdateResourceW.restype=W.BOOL
k.EndUpdateResourceW.argtypes=[W.HANDLE,W.BOOL];k.EndUpdateResourceW.restype=W.BOOL
h=k.BeginUpdateResourceW(sys.argv[1],False)
if not h: raise C.WinError(C.get_last_error())
buffer=C.create_string_buffer(manifest)
if not k.UpdateResourceW(h,C.c_void_p(24),C.c_void_p(1),0,buffer,len(manifest)):
    error=C.get_last_error();k.EndUpdateResourceW(h,True);raise C.WinError(error)
if not k.EndUpdateResourceW(h,False): raise C.WinError(C.get_last_error())
'@ | python - $testExe
 if($LASTEXITCODE){throw 'Tooltip test manifest embedding failed'}
 $env:PATH='C:/ProgramData/Windhawk/Engine/Mods/64;'+$oldPath
 $results=@(& $testExe)
 $testExit=$LASTEXITCODE
 $results | Write-Output
 # XAML shutdown may terminate its desktop host; require all completion
 # markers as well as a successful exit to avoid accepting an early exit.
 if($testExit -or @($results | Where-Object { $_ -like 'PASS:*' }).Count -ne 9){
   throw "Tooltip lifetime tests did not complete successfully (exit $testExit)"
 }
} finally {
 Pop-Location
 $env:TEMP=$oldTemp;$env:TMP=$oldTmp;$env:PATH=$oldPath
}
