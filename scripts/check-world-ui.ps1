# Проверка UI-эндпоинтов сервиса: state, logs, reload, страница /world.
$ErrorActionPreference = 'Stop'
$exe = 'E:\Sessions\service_sim_topology\build-sgm\riftfall_sgm_service.exe'
$dir = 'E:\Sessions\service_sim_topology\logs\ui-check'
Remove-Item $dir -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Path $dir -Force | Out-Null

# Фикстура: 4 ЧР по 64x64 чанка, швы между ними, крышка на первом.
$doc = @'
{
  "tables": [
    { "world": "riftfall:r00", "projectionVersion": 1, "widthChunks": 64, "heightChunks": 64,
      "profile": "FLAT_TORUS", "planetRadiusBlocks": 9556500,
      "seams": [
        { "seamId": "meridian", "kind": "MERIDIAN", "axis": "U", "at": 0, "shift": [0,0], "yaw": 0, "targetWorld": "riftfall:r10" },
        { "seamId": "pole", "kind": "POLE", "axis": "V", "at": 0, "shift": [32,0], "yaw": 180, "targetWorld": "riftfall:r01" }
      ],
      "caps": [ { "capId": "N", "pole": "NORTH", "capHalfSideChunks": 8, "ringsPerHemisphere": 8, "guardBlocks": 1, "anchorChunks": [16,16] } ] },
    { "world": "riftfall:r10", "projectionVersion": 1, "widthChunks": 64, "heightChunks": 64,
      "profile": "FLAT_TORUS", "planetRadiusBlocks": 9556500,
      "seams": [
        { "seamId": "meridian", "kind": "MERIDIAN", "axis": "U", "at": 0, "shift": [0,0], "yaw": 0, "targetWorld": "riftfall:r00" },
        { "seamId": "pole", "kind": "POLE", "axis": "V", "at": 0, "shift": [32,0], "yaw": 180, "targetWorld": "riftfall:r11" }
      ], "caps": [] },
    { "world": "riftfall:r01", "projectionVersion": 1, "widthChunks": 64, "heightChunks": 64,
      "profile": "FLAT_TORUS", "planetRadiusBlocks": 9556500,
      "seams": [
        { "seamId": "meridian", "kind": "MERIDIAN", "axis": "U", "at": 0, "shift": [0,0], "yaw": 0, "targetWorld": "riftfall:r11" },
        { "seamId": "pole", "kind": "POLE", "axis": "V", "at": 0, "shift": [32,0], "yaw": 180, "targetWorld": "riftfall:r00" }
      ], "caps": [] },
    { "world": "riftfall:r11", "projectionVersion": 1, "widthChunks": 64, "heightChunks": 64,
      "profile": "FLAT_TORUS", "planetRadiusBlocks": 9556500,
      "seams": [
        { "seamId": "meridian", "kind": "MERIDIAN", "axis": "U", "at": 0, "shift": [0,0], "yaw": 0, "targetWorld": "riftfall:r01" },
        { "seamId": "pole", "kind": "POLE", "axis": "V", "at": 0, "shift": [32,0], "yaw": 180, "targetWorld": "riftfall:r10" }
      ], "caps": [] }
  ],
  "bindings": [],
  "portals": []
}
'@
$doc | Out-File -Encoding utf8 "$dir\projection.json"

# Привязки: у r00 сетка 4x4 по 16 чанков (крышка ровно в центре), у остальных 4 по 32x32.
$fixture = $doc | ConvertFrom-Json
$bindings = @()
$i = 0
foreach ($t in $fixture.tables) {
    $cells = if ($t.world -eq 'riftfall:r00') {
        $list = @()
        foreach ($z in 0, 16, 32, 48) { foreach ($x in 0, 16, 32, 48) { $list += , @($x, $z, 16) } }
        $list
    } else {
        @(@(0, 0, 32), @(32, 0, 32), @(0, 32, 32), @(32, 32, 32))
    }
    foreach ($cell in $cells) {
        $bindings += [ordered]@{
            bindingId = "$($t.world)-b$i"
            world = $t.world
            projectionVersion = 1
            rect = [ordered]@{ cx0 = $cell[0]; cz0 = $cell[1]; cx1 = $cell[0] + $cell[2]; cz1 = $cell[1] + $cell[2] }
            regionRef = [ordered]@{ serviceId = 1; domainId = 106; flags = 0; ecsId = 100 + $i }
            band = 0
            transform = [ordered]@{ yaw = 0; du = 0; dv = 0 }
            seam = $null
        }
        $i++
    }
}
$fixture.bindings = $bindings
$fixture | ConvertTo-Json -Depth 12 | Out-File -Encoding utf8 "$dir\projection.json"

$port = 19571
$proc = Start-Process -FilePath $exe -ArgumentList '--up', '--data-dir', $dir, '--port', $port -PassThru -WindowStyle Hidden
try {
    $ok = $false
    for ($k = 0; $k -lt 40; $k++) {
        Start-Sleep -Milliseconds 250
        try {
            $h = Invoke-WebRequest "http://127.0.0.1:$port/healthz" -TimeoutSec 2 -UseBasicParsing
            if ($h.StatusCode -eq 200) { $ok = $true; break }
        } catch { }
    }
    if (-not $ok) { throw 'сервис не поднялся' }

    '--- /world ---'
    $page = Invoke-WebRequest "http://127.0.0.1:$port/world" -UseBasicParsing
    "status=$($page.StatusCode) длина=$($page.Content.Length)"
    foreach ($needle in 'cvL1', 'cvL2', 'cvL3', 'logList', '/api/state', 'EventSource') {
        "  содержит ${needle}: " + ($page.Content.Contains($needle))
    }

    '--- /api/state ---'
    $state = Invoke-WebRequest "http://127.0.0.1:$port/api/state" -UseBasicParsing | Select-Object -ExpandProperty Content | ConvertFrom-Json
    "worlds=$($state.worlds.Count) nodes=$($state.nodes.Count) edges=$($state.edges.Count)"
    "projection: ready=$($state.projection.ready) tables=$($state.projection.tables.Count) bindings=$($state.projection.bindings.Count) seams=$($state.projection.seams.Count) caps=$($state.projection.caps.Count)"
    "clock=$($state.clock[0].dayOfYear)/$($state.clock[0].season)"
    "logs=$($state.logs.Count); последняя: " + ($state.logs[-1].level + ' ' + $state.logs[-1].text)

    '--- /api/logs?limit=5 ---'
    $logs = Invoke-WebRequest "http://127.0.0.1:$port/api/logs?limit=5" -UseBasicParsing | Select-Object -ExpandProperty Content | ConvertFrom-Json
    "строк: $($logs.lines.Count)"

    '--- reload ---'
    $reload = Invoke-WebRequest "http://127.0.0.1:$port/internal/projection/reload" -Method Post -UseBasicParsing
    "status=$($reload.StatusCode) тело=$($reload.Content)"
} finally {
    if ($proc -and -not $proc.HasExited) { Stop-Process -Id $proc.Id -Force }
}
