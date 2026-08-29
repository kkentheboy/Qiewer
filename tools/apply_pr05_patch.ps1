$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

function Replace-RegexOnce {
    param(
        [Parameter(Mandatory=$true)][string]$Path,
        [Parameter(Mandatory=$true)][string]$Pattern,
        [Parameter(Mandatory=$true)][string]$Replacement
    )
    $text = [IO.File]::ReadAllText((Resolve-Path $Path))
    $matches = [regex]::Matches($text, $Pattern, [Text.RegularExpressions.RegexOptions]::Multiline)
    if ($matches.Count -ne 1) {
        throw "Expected exactly one patch anchor in $Path, found $($matches.Count): $Pattern"
    }
    $updated = [regex]::Replace(
        $text,
        $Pattern,
        [Text.RegularExpressions.MatchEvaluator]{ param($m) $Replacement },
        [Text.RegularExpressions.RegexOptions]::Multiline,
        [TimeSpan]::FromSeconds(5))
    [IO.File]::WriteAllText((Resolve-Path $Path), $updated, [Text.UTF8Encoding]::new($false))
}

$branch = (git branch --show-current).Trim()
if ($branch -ne 'raw/shadow-core-cpu') { throw "Unexpected branch: $branch" }

Replace-RegexOnce 'src/raw_worker.cpp' '#include "diagnostics\.h"\r?\n' @'
#include "diagnostics.h"
#include "raw_core/raw_core_libraw_adapter.h"
'@
Replace-RegexOnce 'src/raw_worker.cpp' '    if \(error == 0\) error = api\.unpack\(raw\);\r?\n    if \(error == 0\) \{' @'
    if (error == 0) error = api.unpack(raw);
    rawcore::RawCoreShadowSnapshot rawCoreShadow;
    if (error == 0 && rawcore::IsRawCoreShadowEnabled()) {
        rawcore::RunRawCoreShadow(raw, rawCoreShadow);
    }
    if (error == 0) {
'@
Replace-RegexOnce 'src/raw_worker.cpp' '    if \(error == 0\) \{\r?\n        image = api\.makeMemImage\(raw, &memoryError\);\r?\n        if \(!image\) error = memoryError != 0 \? memoryError : -1;\r?\n    \}\r?\n    const bool written = error == 0 && image && WriteLibRawBitmap\(outputPath, \*image\);' @'
    if (error == 0) {
        image = api.makeMemImage(raw, &memoryError);
        if (!image) error = memoryError != 0 ? memoryError : -1;
    }
    if (image && rawCoreShadow.attempted) {
        rawcore::CompleteRawCoreShadow(
            source,
            rawCoreShadow,
            image->width,
            image->height,
            image->colors,
            image->bits,
            image->data,
            image->dataSize);
    }
    const bool written = error == 0 && image && WriteLibRawBitmap(outputPath, *image);
'@
Replace-RegexOnce 'CMakeLists.txt' 'if\(WIN32\)\r?\n    file\(GLOB_RECURSE QIEWER_LIBRAW_DLL_CANDIDATES' @'
if(WIN32)
    file(GLOB_RECURSE QIEWER_LIBRAW_HEADER_CANDIDATES
        "${QIEWER_LIBRAW_DEPS_ROOT}/*/libraw/libraw.h")
    if(QIEWER_LIBRAW_HEADER_CANDIDATES)
        list(GET QIEWER_LIBRAW_HEADER_CANDIDATES 0 QIEWER_LIBRAW_HEADER)
        get_filename_component(QIEWER_LIBRAW_INCLUDE_DIR "${QIEWER_LIBRAW_HEADER}" DIRECTORY)
        get_filename_component(QIEWER_LIBRAW_INCLUDE_DIR "${QIEWER_LIBRAW_INCLUDE_DIR}" DIRECTORY)
    else()
        message(FATAL_ERROR
            "Qiewer: LibRaw headers are missing. Run powershell -NoProfile "
            "-ExecutionPolicy Bypass -File tools/bootstrap_deps.ps1")
    endif()

    file(GLOB_RECURSE QIEWER_LIBRAW_DLL_CANDIDATES
'@
Replace-RegexOnce 'CMakeLists.txt' '        src/raw_worker\.cpp\r?\n' @'
        src/raw_worker.cpp
        src/raw_core/raw_core.cpp
        src/raw_core/raw_core_libraw_adapter.cpp
'@
Replace-RegexOnce 'CMakeLists.txt' '    target_include_directories\(Qiewer PRIVATE "\$\{CMAKE_CURRENT_SOURCE_DIR\}/resources" "\$\{CMAKE_CURRENT_SOURCE_DIR\}/src"\)' @'
    target_include_directories(Qiewer PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/resources"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${QIEWER_LIBRAW_INCLUDE_DIR}")
'@
Replace-RegexOnce 'CMakeLists.txt' '    add_test\(NAME QiewerOpenCvRestoreV13Contract\r?\n        COMMAND "\$\{Python3_EXECUTABLE\}" "\$\{CMAKE_CURRENT_SOURCE_DIR\}/tools/test_opencv_restore_v13_contract\.py"\)\r?\nendif\(\)' @'
    add_test(NAME QiewerOpenCvRestoreV13Contract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_opencv_restore_v13_contract.py")
    add_test(NAME QiewerRawCoreShadowContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_raw_core_shadow_contract.py")
endif()
'@
Replace-RegexOnce 'CMakeLists.txt' 'add_executable\(QiewerCoreTests\r?\n' @'
add_executable(QiewerRawCoreTests
    tools/tests/test_raw_core.cpp
    src/raw_core/raw_core.cpp
)
target_compile_features(QiewerRawCoreTests PRIVATE cxx_std_17)
target_include_directories(QiewerRawCoreTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(QiewerRawCoreTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
if(MSVC)
    set_property(TARGET QiewerRawCoreTests PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerRawCoreTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerRawCoreTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerRawCoreTests COMMAND QiewerRawCoreTests)

add_executable(QiewerCoreTests
'@

python tools/test_raw_core_shadow_contract.py
if ($LASTEXITCODE -ne 0) { throw 'PR05 shadow contract failed' }
$targetDir = Join-Path $PWD '.pr05-targeted'
if (Test-Path $targetDir) { Remove-Item $targetDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $targetDir | Out-Null
cl /nologo /std:c++17 /EHsc /W4 /WX /permissive- /utf-8 /I src src\raw_core\raw_core.cpp tools\tests\test_raw_core.cpp /Fe:"$targetDir\QiewerRawCoreTests.exe"
if ($LASTEXITCODE -ne 0) { throw 'RawCore targeted compile failed' }
& "$targetDir\QiewerRawCoreTests.exe"
if ($LASTEXITCODE -ne 0) { throw 'RawCore targeted test failed' }
$stubDir = Join-Path $targetDir 'stub\libraw'
New-Item -ItemType Directory -Force -Path $stubDir | Out-Null
@'
#pragma once
#include <cstdint>
typedef unsigned short ushort;
struct libraw_image_sizes_t { ushort raw_height, raw_width, height, width, top_margin, left_margin; ushort iheight, iwidth; unsigned raw_pitch; };
struct libraw_iparams_t { char guard[4]; char make[64]; char model[64]; char software[64]; char normalized_make[64]; char normalized_model[64]; unsigned maker_index; unsigned raw_count; unsigned dng_version; unsigned is_foveon; int colors; unsigned filters; };
struct libraw_colordata_t { unsigned curve[1]; unsigned cblack[4104]; unsigned black; unsigned data_maximum; unsigned maximum; unsigned linear_max[4]; float fmaximum; float fnorm; ushort white[8][8]; float cam_mul[4]; float pre_mul[4]; float cmatrix[3][4]; float ccm[3][4]; float rgb_cam[3][4]; };
struct libraw_rawdata_t { void* raw_alloc; ushort* raw_image; ushort (*color4_image)[4]; ushort (*color3_image)[3]; float* float_image; float (*float3_image)[3]; float (*float4_image)[4]; short (*ph1_cblack)[2]; short (*ph1_rblack)[2]; libraw_iparams_t iparams; libraw_image_sizes_t sizes; int ioparams; libraw_colordata_t color; };
struct libraw_data_t { libraw_rawdata_t rawdata; };
'@ | Set-Content -LiteralPath (Join-Path $stubDir 'libraw.h') -Encoding UTF8
cl /nologo /std:c++17 /EHsc /W4 /WX /permissive- /utf-8 /c /I src /I "$targetDir\stub" src\raw_core\raw_core_libraw_adapter.cpp /Fo:"$targetDir\raw_core_libraw_adapter.obj"
if ($LASTEXITCODE -ne 0) { throw 'RawCore LibRaw adapter syntax compile failed' }
git rm -- '.github/workflows/pr05-raw-shadow-patch.yml' 'tools/apply_pr05_patch.ps1'
if ($LASTEXITCODE -ne 0) { throw 'Failed to remove PR05 patch executor files' }
$diffCheck = git diff --check
if ($LASTEXITCODE -ne 0) { throw "git diff --check failed: $diffCheck" }
git config user.name 'Qiewer PR05 Bot'
git config user.email 'qiewer-pr05@users.noreply.github.com'
git add -- CMakeLists.txt src/raw_worker.cpp src/raw_core tools/test_raw_core_shadow_contract.py tools/tests/test_raw_core.cpp
git commit -m 'PR05 RAW: add CPU RawCore shadow'
if ($LASTEXITCODE -ne 0) { throw 'PR05 product commit failed' }
git push origin HEAD:raw/shadow-core-cpu
if ($LASTEXITCODE -ne 0) { throw 'PR05 product push failed' }
Write-Host "PR05_PRODUCT_SHA=$((git rev-parse HEAD).Trim())"
