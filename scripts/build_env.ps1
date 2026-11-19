# Сборка Riftfall-SGM на этой машине: MSVC 14.51 + CMake + Ninja из VS BuildTools.
# Один процесс cmd.exe обязателен: PATH/LIB/INCLUDE из vcvars64.bat не переживают вызов.
param(
    [ValidateSet('configure', 'build', 'test', 'selftest', 'clean')]
    [string]$Cmd = 'configure',
    [string]$Source = 'E:\Sessions\service_sim_topology\repos\Riftfall-SGM',
    [string]$Build = 'E:\Sessions\service_sim_topology\build-sgm',
    [string]$Config = 'Release',
    [string]$ContractsDir = 'E:\Riftfall - The Lazarus Protocol\contracts',
    [string]$DepsDir = '',
    [string]$Target = ''
)

$ErrorActionPreference = 'Stop'

$vcvars = Get-ChildItem 'C:\Program Files (x86)\Microsoft Visual Studio\*\BuildTools\VC\Auxiliary\Build\vcvars64.bat' -ErrorAction SilentlyContinue |
    Select-Object -Last 1 -ExpandProperty FullName
if (-not $vcvars) { throw 'vcvars64.bat не найден: VS BuildTools без C++ workload?' }

$cmake = Get-ChildItem 'C:\Program Files (x86)\Microsoft Visual Studio\*\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe' -ErrorAction SilentlyContinue |
    Select-Object -Last 1 -ExpandProperty FullName
$ninja = Get-ChildItem 'C:\Program Files (x86)\Microsoft Visual Studio\*\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe' -ErrorAction SilentlyContinue |
    Select-Object -Last 1 -ExpandProperty FullName
if (-not $cmake) { throw 'cmake.exe из BuildTools не найден' }
if (-not $ninja) { throw 'ninja.exe из BuildTools не найден' }

switch ($Cmd) {
    'configure' {
        $inner = '"' + $cmake + '" -S "' + $Source + '" -B "' + $Build + '" -G Ninja' +
            ' -DCMAKE_BUILD_TYPE=' + $Config +
            ' -DCMAKE_MAKE_PROGRAM="' + $ninja + '"' +
            ' -DRIFTFALL_CONTRACTS_DIR="' + $ContractsDir + '"'
        if ($DepsDir) { $inner += ' -DRIFTFALL_DEPS_DIR="' + $DepsDir + '"' }
    }
    'build' {
        # Ninja в этой связке не сканирует #include (правила CXX_COMPILER__*_unscanned_),
        # поэтому правка заголовка не пересобирает зависящие файлы, и тесты падают
        # на рассогласовании ABI (0xC0000409). Сравниваем время заголовков с отметкой
        # последней сборки и при расхождении пересобираем целиком.
        $stamp = Join-Path $Build '.headers-stamp'
        $headerRoots = @((Join-Path $Source 'include'), (Join-Path $ContractsDir 'cpp\include'))
        if ($DepsDir) { $headerRoots += $DepsDir }
        $newestHeader = Get-ChildItem -Path $headerRoots -Recurse -File -Include '*.hpp', '*.h' -ErrorAction SilentlyContinue |
            Sort-Object LastWriteTime -Descending | Select-Object -First 1
        $stampTime = if (Test-Path $stamp) { (Get-Item $stamp).LastWriteTime } else { [datetime]::MinValue }
        $cleanFirst = $newestHeader -and $newestHeader.LastWriteTime -gt $stampTime
        $inner = '"' + $cmake + '" --build "' + $Build + '" --config ' + $Config
        if ($cleanFirst) { $inner += ' --clean-first'; Write-Host 'заголовки новее сборки — пересборка целиком' }
        if ($Target) { $inner += ' --target ' + $Target }
        $script:postBuildStamp = $stamp
    }
    'test' { $inner = '"' + $cmake + '" --build "' + $Build + '" --target test' }
    'selftest' { $inner = '"' + $Build + '\riftfall_sgm_service.exe" --self-check' }
    'clean' { $inner = 'if exist "' + $Build + '" rmdir /s /q "' + $Build + '" & echo clean' }
}

Write-Host "cmd=$Cmd build=$Build"
& $env:ComSpec /c "call `"$vcvars`" >nul && $inner"
$code = $LASTEXITCODE
if ($Cmd -eq 'build' -and $code -eq 0 -and $script:postBuildStamp) {
    # Отметка: заголовки, существовавшие на момент успешной сборки, считаются учтёнными.
    New-Item -ItemType File -Path $script:postBuildStamp -Force | Out-Null
    (Get-Item $script:postBuildStamp).LastWriteTime = Get-Date
}
exit $code
