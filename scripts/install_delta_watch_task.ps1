# Установка наблюдателя дельт SGM -> PostgreSQL как запланированной задачи Windows.
#
# Запускать на машине, где живёт dataDir сервиса SGM (или виден по UNC),
# от имени пользователя с доступом к каталогу журналов и к PostgreSQL.
#
# Пример:
#   powershell -ExecutionPolicy Bypass -File scripts/install_delta_watch_task.ps1 `
#     -DataDir 'E:\Sessions\service_sim_topology\sgm-data' `
#     -Dsn 'postgresql://riftfall:***@127.0.0.1:55432/riftfall_test' `
#     -PythonExe 'E:\Sessions\service_sim_topology\venv-sgm\Scripts\python.exe'

param(
    [Parameter(Mandatory = $true)][string]$DataDir,
    [Parameter(Mandatory = $true)][string]$Dsn,
    [string]$PythonExe = 'python',
    [string]$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path,
    [int]$IntervalSeconds = 30,
    [string]$TaskName = 'Riftfall-SGM-DeltaWatch'
)

$ErrorActionPreference = 'Stop'

$module = Join-Path $RepoRoot 'tools\world-sim'
if (-not (Test-Path (Join-Path $module 'worldsim\delta_watch.py'))) {
    throw "delta_watch.py не найден: $module"
}

# Аргументы для python -m worldsim.delta_watch (цикл с интервалом).
$pyArgs = @(
    '-m', 'worldsim.delta_watch',
    '--dsn', $Dsn,
    '--data-dir', $DataDir,
    '--interval', $IntervalSeconds,
    '--verbose'
)

$action = New-ScheduledTaskAction -Execute $PythonExe -Argument ($pyArgs -join ' ') -WorkingDirectory $module
$trigger = New-ScheduledTaskTrigger -AtStartup
$settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries `
    -StartWhenAvailable -RestartCount 3 -RestartInterval (New-TimeSpan -Minutes 1) `
    -ExecutionTimeLimit ([TimeSpan]::Zero)

if (Get-ScheduledTask -TaskName $TaskName -ErrorAction SilentlyContinue) {
    Unregister-ScheduledTask -TaskName $TaskName -Confirm:$false
}
Register-ScheduledTask -TaskName $TaskName -Action $action -Trigger $trigger `
    -Settings $settings -Description 'Импорт журналов дельт SGM (deltas/*.jsonl) в PostgreSQL' | Out-Null

Write-Host "Задача '$TaskName' зарегистрирована."
Write-Host "  dataDir: $DataDir"
Write-Host "  python:  $PythonExe"
Write-Host "  модуль:  $module"
Write-Host "Запуск сейчас: Start-ScheduledTask -TaskName '$TaskName'"
