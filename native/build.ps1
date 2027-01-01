# Run from any directory. Dependencies and builds stay inside the ignored build/ directory.
[CmdletBinding()]
param(
    [switch]$Test,
    [switch]$Install,
    [string]$CompilerDirectory,
    [string]$IncludeDirectory
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$originalPath = $env:PATH
Push-Location -LiteralPath $root
try {
    if (-not $CompilerDirectory) {
        $compiler = Get-Command 'g++.exe' -ErrorAction SilentlyContinue
        if ($compiler) { $CompilerDirectory = Split-Path -Parent $compiler.Source }
        else { $CompilerDirectory = Join-Path $env:ProgramFiles 'mingw64\bin' }
    }
    $env:PATH = "$CompilerDirectory;$originalPath"
    $cxx = Join-Path $CompilerDirectory 'g++.exe'
    $res = Join-Path $CompilerDirectory 'windres.exe'
    if (-not (Test-Path -LiteralPath $cxx)) { throw 'MinGW-w64 x64 g++ is required.' }
    $out = 'build/native'
    New-Item -ItemType Directory -Force -Path $out | Out-Null
    if (-not $IncludeDirectory) {
        $IncludeDirectory = "$out/deps/nlohmann_json/include"
        if (-not (Test-Path -LiteralPath "$IncludeDirectory/nlohmann/json.hpp")) {
            python -m pip install --disable-pip-version-check --no-deps --no-compile --target "$out/deps" 'nlohmann_json==3.12.0'
            if ($LASTEXITCODE) { throw 'Could not install the JSON headers.' }
        }
    }
    $flags = @('-std=c++17','-O2','-s','-static','-fno-ident','-Wall','-Wextra','-municode',
        '-D_UNICODE','-D_WIN32_WINNT=0x0A00','-DWINVER=0x0A00','-DNOMINMAX',
        '-finput-charset=UTF-8','-Wl,--no-insert-timestamp',"-I$IncludeDirectory")
    if ($Test) {
        & $cxx @flags 'native/tests.cpp' '-o' "$out/tests.exe" '-lgdi32' '-luser32'
        if ($LASTEXITCODE) { throw 'Test compilation failed.' }
        & ".\$out\tests.exe"
        if ($LASTEXITCODE) { throw 'Tests failed.' }
    }
    & $res '--preprocessor=gcc.exe -E -x c -DRC_INVOKED' '-i' 'native/app.rc' '-o' "$out/app.o"
    if ($LASTEXITCODE) { throw 'Resource compilation failed.' }
    & $cxx @flags '-mwindows' 'native/main.cpp' "$out/app.o" '-o' "$out/TodoWidget.exe" '-lgdi32' '-ldwmapi' '-lshell32'
    if ($LASTEXITCODE) { throw 'Compilation failed.' }
    if ($Install) {
        $target = Join-Path $root 'TodoWidget.exe'
        if (Get-Process -Name 'TodoWidget' -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $target }) {
            throw 'Close the running TodoWidget window before updating.'
        }
        $staged = Join-Path $root ("build\native\install-" + [Guid]::NewGuid().ToString('N') + '.exe')
        Copy-Item -LiteralPath "$out/TodoWidget.exe" -Destination $staged
        if (Test-Path -LiteralPath $target) {
            $backup = Join-Path $root ("build\native\previous-" + (Get-Date -Format 'yyyyMMdd-HHmmss-fff') + '.exe')
            [IO.File]::Replace($staged, $target, $backup)
        } else { [IO.File]::Move($staged, $target) }
        if (-not (Test-Path -LiteralPath '_internal')) {
            New-Item -ItemType Directory -Path '_internal' | Out-Null
        }
        Get-FileHash -LiteralPath $target
    } else { Get-FileHash -LiteralPath "$out/TodoWidget.exe" }
}
finally {
    Pop-Location
    $env:PATH = $originalPath
}
