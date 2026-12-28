# Экспорт карт планеты в полном разрешении (большая сетка).
#
# По умолчанию сетка 1440x720 — «большое» разрешение эталонных карт.
# Пишет векторные карты (SVG/GeoJSON, включая климатические полигоны
# maps/climate/koppen.geojson, biomes.geojson, precipitation-annual.geojson),
# состояние t=0 и срезы полей planet.field/1.
#
# Растровый просмотрщик полей удалён; итоговая SVG-галерея всех карт —
# planetgen.all_maps_view (только SVG/GeoJSON, без растра).
param(
    [string]$Seed = '0x5eed',
    [int]$Width = 1440,
    [int]$Height = 720,
    [string]$Out = 'Q:\Temp\Multfinite\riftfall_maps',
    [string]$FieldSelection = 'all',
    [string]$MoisturePrepass = 'fast',
    [string]$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
)

$ErrorActionPreference = 'Stop'
$planetGen = Join-Path $RepoRoot 'tools\planet-gen'
if (-not (Test-Path (Join-Path $planetGen 'planetgen\cli.py'))) {
    throw "planet-gen не найден: $planetGen"
}
$env:PYTHONIOENCODING = 'utf-8'
Push-Location $planetGen
try {
    & python -X utf8 -m planetgen.cli --seed $Seed --out $Out --grid $Width $Height `
        --export-fields $FieldSelection --moisture-prepass $MoisturePrepass
    if ($LASTEXITCODE -ne 0) { throw "planetgen завершился с кодом $LASTEXITCODE" }
} finally {
    Pop-Location
}
Write-Host "готово: $Out (сетка $Width x $Height)"
