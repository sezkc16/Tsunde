# build_tests.ps1 — builds core tests to wasm with the local LLVM and runs them in Node.
# No Windows SDK, no MSVC, no downloads needed for the logic tests.
$ErrorActionPreference = 'Continue'
$root = Split-Path -Parent $PSScriptRoot
$core = Join-Path $root 'core'
$tests = $PSScriptRoot
$out = Join-Path $tests 'core_tests.wasm'
$clang = 'C:\Program Files\LLVM\bin\clang++.exe'
$env:Path = "C:\Program Files\LLVM\bin;" + $env:Path
& clang --target=wasm32 -nostdlib -O2 -std=c++17 -fno-exceptions -fno-rtti `
  -Wall -Wextra -I $core `
  "-Wl,--no-entry" "-Wl,--export-all" "-Wl,--strip-debug" `
  -o $out (Join-Path $tests 'test_api.cpp') (Join-Path $core 'ps_core_impl.cpp')
if ($LASTEXITCODE -ne 0) { throw "clang failed ($LASTEXITCODE)" }
node (Join-Path $tests 'runner.mjs')
exit $LASTEXITCODE
