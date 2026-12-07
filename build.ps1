$ErrorActionPreference = 'Stop'

$compiler = (Get-Command g++.exe -CommandType Application).Source
$bin = Split-Path -Parent $compiler
$resourceCompiler = Join-Path $bin 'windres.exe'
$compilerDlls = @('libgcc_s_seh-1.dll', 'libgmp-10.dll', 'libisl-23.dll', 'libmpc-3.dll',
    'libmpfr-6.dll', 'libwinpthread-1.dll', 'zlib1.dll', 'libzstd.dll', 'libintl-8.dll',
    'libiconv-2.dll', 'libcharset-1.dll')

Push-Location -LiteralPath $PSScriptRoot
$stage = Join-Path ([IO.Path]::GetTempPath()) ("autoclicker-" + [guid]::NewGuid())
try {
    $null = New-Item -ItemType Directory -Path $stage
    $resource = Join-Path $stage 'AutoClicker.o'
    $compilerArgs = @()
    $resourceArgs = @("--preprocessor=$compiler")

    # Some Windows process environments omit PATH when GCC starts its front ends.
    # Keep matching MSYS2 DLLs next to those front ends for this build.
    $missingDlls = $compilerDlls | Where-Object { -not (Test-Path -LiteralPath (Join-Path $bin $_)) }
    if (-not $missingDlls) {
        foreach ($dll in $compilerDlls) {
            Copy-Item -LiteralPath (Join-Path $bin $dll) -Destination $stage
        }
        foreach ($tool in @('cc1', 'cc1plus', 'as', 'collect2', 'ld', 'lto-wrapper')) {
            $source = & $compiler "-print-prog-name=$tool"
            Copy-Item -LiteralPath $source -Destination $stage
        }
        $prefix = '-B' + $stage.Replace('\', '/') + '/'
        $compilerArgs += $prefix
        $resourceArgs += "--preprocessor-arg=$prefix"
    }
    $resourceArgs += @('--preprocessor-arg=-E', '--preprocessor-arg=-xc', '--preprocessor-arg=-DRC_INVOKED')
    & $resourceCompiler @resourceArgs AutoClicker.rc -O coff -o $resource
    if ($LASTEXITCODE -ne 0) { throw 'Failed to compile application resources.' }

    & $compiler @compilerArgs -std=c++20 -D_WIN32_WINNT=0x0A00 -O2 -Wall -Wextra -Wpedantic -municode -mwindows -static 'main.cpp' $resource -o 'AutoClicker.exe' -lcomctl32 -lgdi32 -luser32
    if ($LASTEXITCODE -ne 0) { throw 'Failed to build AutoClicker.exe.' }
}
finally {
    if (Test-Path -LiteralPath $stage) {
        Get-ChildItem -LiteralPath $stage -File | Remove-Item
        Remove-Item -LiteralPath $stage
    }
    Pop-Location
}
