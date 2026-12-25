# temporary: reflectgen with every libclang a Windows machine may have
$ErrorActionPreference = 'Continue'
$root = (Get-Location).Path.Replace('\', '/')
@'
#pragma once
#include <reflect/Reflect.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory_resource>
#include <mutex>
#include <ranges>
#include <thread>
#include <unordered_map>
#include <intrin.h>
#include <immintrin.h>
#include <windows.h>
struct REFLECT(all) Heavy { int a = 0; float b[4]; __m128 v; };
'@ | Set-Content heavy.h
function Test-Variant($name, $cmakeArgs, $exeGlob) {
    "################ $name"
    $b = "b-" + ($name -replace '[^A-Za-z0-9]', '_')
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $o = & cmake -S reflect -B $b @cmakeArgs 2>&1
    $ok = $LASTEXITCODE
    $o | Select-String -Pattern 'reflect:|Error|error|cannot' | ForEach-Object { "  " + $_.Line }
    if ($ok -ne 0) { $o | Select-Object -Last 25; "FAIL $name configure"; return }
    $o = & cmake --build $b --config Release 2>&1
    if ($LASTEXITCODE -ne 0) { $o | Select-Object -Last 40; "FAIL $name build"; return }
    $o | Select-String -Pattern 'warning' | Select-Object -First 8 | ForEach-Object { "  " + $_.Line }
    $exe = (Get-ChildItem $b -Recurse -Filter reflectgen.exe | Select-Object -First 1).FullName.Replace('\', '/')
    "  built in $([int]($sw.ElapsedMilliseconds/1000)) s: $exe"
    $o = & cmake "-DREFLECTGEN=$exe" "-DWORK=$root/$b/tool" "-DARGS=--driver-mode=cl;/I$root/reflect/include;/std:c++17;/EHsc" -P reflect/test/tool_test.cmake 2>&1
    "  tool test: exit $LASTEXITCODE, $(($o | Select-String 'PASS').Count) PASS"; if ($LASTEXITCODE -ne 0) { $o | Select-Object -Last 20 }
    $o = & cmake "-DREFLECTGEN=$exe" "-DHEADER=$root/reflect/test/diag/Bad.h" "-DOUT=$root/$b/Bad.cpp" "-DARGS=--driver-mode=cl;/I$root/reflect/include;/std:c++17;/EHsc" -P reflect/test/diag/expect.cmake 2>&1
    "  diagnostics: exit $LASTEXITCODE"; if ($LASTEXITCODE -ne 0) { $o | Select-Object -Last 20 }
    $sw.Restart()
    $o = & $exe heavy.h -o "$b/heavy.cpp" --verbose -- --driver-mode=cl /std:c++latest /EHsc "/I$root/reflect/include" 2>&1
    "  heavy header: exit $LASTEXITCODE, $($sw.ElapsedMilliseconds) ms, $(($o | Select-String -Pattern 'warning|error').Count) message(s)"
    $o | Select-String -Pattern 'warning|error' | Select-Object -First 6 | ForEach-Object { "    " + $_.Line.Substring(0, [Math]::Min(260, $_.Line.Length)) }
    Select-String -Path "$b/heavy.cpp" -Pattern '"a"|"b"|"v"' -ErrorAction SilentlyContinue | Select-Object -First 4 | ForEach-Object { "    " + $_.Line.Trim() }
}
$ninja = '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release'
Test-Variant 'found by itself' $ninja
Test-Variant 'LLVM install' ($ninja + '-DLLVM_ROOT=C:/Program Files/LLVM')
Test-Variant 'downloaded' ($ninja + '-DREFLECT_DOWNLOAD_LIBCLANG=ON')
Test-Variant 'Visual Studio generator' @()
$gxx = 'C:/mingw64/bin/g++.exe'
if (Test-Path $gxx) { Test-Variant 'MinGW' ($ninja + "-DCMAKE_CXX_COMPILER=$gxx") }
"################ messages"
& cmake -S reflect -B b-wrong -G Ninja "-DLLVM_ROOT=C:/nowhere" 2>&1 | Select-String -Pattern 'reflect|LLVM' | ForEach-Object { $_.Line }
"################ without its DLL"
$exe = (Get-ChildItem b-downloaded -Recurse -Filter reflectgen.exe | Select-Object -First 1).FullName
Rename-Item b-downloaded/_deps gone
& $exe heavy.h -o x.cpp -- --driver-mode=cl; "exit $LASTEXITCODE"
Set-Content none.h '#pragma once'
& $exe none.h -o x.cpp -- --driver-mode=cl; "a header without REFLECT: exit $LASTEXITCODE"
exit 0
