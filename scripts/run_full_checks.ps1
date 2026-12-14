# Полный прогон проверок репозитория: Python-тесты, C++ сервис, мод.
#
# Запускается на машине, где есть нужные инструменты; отсутствующие секции
# помечаются SKIP, а не считаются провалом. Итог: exit 0 — всё доступное зелёное,
# 1 — есть провал.
#
# Примеры:
#   pwsh -File scripts/run_full_checks.ps1
#   pwsh -File scripts/run_full_checks.ps1 -WithPg -PgPort 55432
#   pwsh -File scripts/run_full_checks.ps1 -SkipMod
param(
    [string]$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path,
    [string]$CppBuildDir = '',
    [string]$ModRepo = '',
    [switch]$SkipPython,
    [switch]$SkipCpp,
    [switch]$SkipMod,
    [switch]$WithPg,
    [switch]$WithGameSelftest,
    [string]$PythonExe = '',
    [int]$PgPort = 55432,
    [string]$PgContainer = 'riftfall-pg-test'
)

$ErrorActionPreference = 'Stop'
$results = @()

function Add-Result([string]$name, [string]$status, [string]$detail = '') {
    $script:results += [pscustomobject]@{ Name = $name; Status = $status; Detail = $detail }
    $line = '{0,-4} {1}' -f $status, $name
    if ($detail) { $line += "  $detail" }
    Write-Host $line
}

function Resolve-Python([string]$explicit, [string]$root) {
    if ($explicit) { return $explicit }
    $parent = Split-Path $root -Parent
    $grandparent = Split-Path $parent -Parent
    foreach ($base in @($parent, $grandparent)) {
        $venv = Join-Path $base 'venv-sgm\Scripts\python.exe'
        if (Test-Path $venv) { return $venv }
    }
    $cmd = Get-Command python -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    return ''
}

function Resolve-CppBuild([string]$explicit, [string]$root) {
    if ($explicit) { return $explicit }
    $parent = Split-Path $root -Parent
    $grandparent = Split-Path $parent -Parent
    $candidates = @(
        (Join-Path $parent 'build-sgm'),
        (Join-Path $grandparent 'build-sgm'),
        (Join-Path $root 'build'),
        (Join-Path $root 'build-sgm')
    )
    foreach ($c in $candidates) {
        if ($c -and (Test-Path (Join-Path $c 'riftfall_sgm_stage1_tests.exe'))) { return $c }
    }
    return ''
}

function Resolve-ModRepo([string]$explicit, [string]$root) {
    if ($explicit) { return $explicit }
    $sibling = Join-Path (Split-Path $root -Parent) 'Riftfall-Topology-Planet'
    if (Test-Path (Join-Path $sibling 'gradlew.bat')) { return $sibling }
    return ''
}

Write-Host "repo: $RepoRoot"

# --- PostgreSQL (необязательно): контейнер для интеграционных тестов ---
if ($WithPg) {
    $docker = Get-Command docker -ErrorAction SilentlyContinue
    if (-not $docker) {
        Add-Result 'postgres' 'SKIP' 'docker не найден'
    } else {
        $running = (docker ps --filter "name=$PgContainer" --format '{{.Names}}') 2>$null
        if (-not $running) {
            docker run -d --name $PgContainer -e POSTGRES_PASSWORD=RiftfallTest123 `
                -e POSTGRES_USER=riftfall -e POSTGRES_DB=riftfall_test `
                -p "${PgPort}:5432" postgres:18-alpine | Out-Null
            Start-Sleep -Seconds 8
        }
        $env:RIFTFALL_TEST_PG_DSN = "postgresql://riftfall:RiftfallTest123@127.0.0.1:$PgPort/riftfall_test"
        Add-Result 'postgres' 'OK' "DSN на 127.0.0.1:$PgPort"
    }
}

# --- Python ---
if (-not $SkipPython) {
    $py = Resolve-Python $PythonExe $RepoRoot
    if (-not $py) {
        Add-Result 'python-tests' 'SKIP' 'python не найден'
    } else {
        Push-Location $RepoRoot
        try {
            $out = & $py tools/run_tests.py --include world-sim --include planet-gen 2>&1
            $code = $LASTEXITCODE
            $tail = ($out | Select-Object -Last 3) -join ' | '
            if ($code -eq 0) {
                Add-Result 'python-tests' 'OK' $tail
            } else {
                Add-Result 'python-tests' 'FAIL' $tail
                $out | Select-Object -Last 25 | ForEach-Object { Write-Host "      $_" }
            }
        } finally {
            Pop-Location
        }
    }
}

# --- C++ сервис ---
if (-not $SkipCpp) {
    $build = Resolve-CppBuild $CppBuildDir $RepoRoot
    if (-not $build) {
        Add-Result 'cpp-tests' 'SKIP' 'каталог сборки сервиса не найден'
    } else {
        $failures = @()
        foreach ($exe in 'riftfall_sgm_stage1_tests.exe', 'riftfall_sgm_projection_tests.exe') {
            $path = Join-Path $build $exe
            if (-not (Test-Path $path)) { $failures += "${exe}: нет файла"; continue }
            $out = & $path 2>&1
            $summary = ($out | Where-Object { $_ -match 'test cases:' } | Select-Object -Last 1)
            if ($LASTEXITCODE -ne 0 -or -not ($summary -match '0 failed')) {
                $failures += "${exe}: $summary"
            }
        }
        $selfCheck = Join-Path $build 'riftfall_sgm_service.exe'
        if (Test-Path $selfCheck) {
            $sc = & $selfCheck --self-check 2>&1
            if (-not ($sc -match 'SELF_CHECK_OK')) { $failures += 'service --self-check не OK' }
        }
        if ($failures.Count -eq 0) {
            Add-Result 'cpp-tests' 'OK' $build
        } else {
            Add-Result 'cpp-tests' 'FAIL' ($failures -join '; ')
        }
    }
}

# --- Мод ---
if (-not $SkipMod) {
    $mod = Resolve-ModRepo $ModRepo $RepoRoot
    if (-not $mod) {
        Add-Result 'mod-build' 'SKIP' 'Riftfall-Topology-Planet не найден рядом'
    } else {
        Push-Location $mod
        try {
            $out = & .\gradlew.bat build --console=plain 2>&1
            $code = $LASTEXITCODE
            $tail = ($out | Select-String -Pattern 'BUILD (SUCCESSFUL|FAILED)' | Select-Object -Last 1)
            if ($code -eq 0) {
                Add-Result 'mod-build' 'OK' "$tail"
            } else {
                Add-Result 'mod-build' 'FAIL' "$tail"
                $out | Select-Object -Last 25 | ForEach-Object { Write-Host "      $_" }
            }
        } finally {
            Pop-Location
        }
    }
}

# --- Живой тест мода (необязательно) ---
if ($WithGameSelftest) {
    $mod = Resolve-ModRepo $ModRepo $RepoRoot
    if (-not $mod) {
        Add-Result 'mod-selftest' 'SKIP' 'Riftfall-Topology-Planet не найден рядом'
    } else {
        Push-Location $mod
        try {
            $out = & .\gradlew.bat runServer --console=plain --no-daemon `
                '-Driftfall.topology.selftest=true' 2>&1
            $line = ($out | Select-String -Pattern 'RIFTFALL_SELFTEST' | Select-Object -Last 1)
            if ($line) {
                Add-Result 'mod-selftest' 'OK' ($line.Line.Trim())
            } else {
                Add-Result 'mod-selftest' 'FAIL' 'нет строки RIFTFALL_SELFTEST'
                $out | Select-Object -Last 20 | ForEach-Object { Write-Host "      $_" }
            }
        } finally {
            Pop-Location
        }
    }
}

# --- Сводка ---
Write-Host ''
$failed = @($results | Where-Object Status -eq 'FAIL')
$ok = @($results | Where-Object Status -eq 'OK').Count
$skip = @($results | Where-Object Status -eq 'SKIP').Count
Write-Host ("итог: OK {0}, SKIP {1}, FAIL {2}" -f $ok, $skip, $failed.Count)
if ($failed.Count -gt 0) {
    $failed | ForEach-Object { Write-Host ("  FAIL: {0} — {1}" -f $_.Name, $_.Detail) }
    exit 1
}
exit 0
