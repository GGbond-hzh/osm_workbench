param(
    [Parameter(Mandatory)][string]$RuntimeDir,
    [Parameter(Mandatory)][string]$OutputDir,
    [Parameter(Mandatory)][string]$Dumpbin
)
# Use a compatible set from one GIS distribution, including indirect imports.
$ErrorActionPreference = 'Stop'
$queue = [Collections.Generic.Queue[string]]::new()
foreach ($name in 'geos_c.dll','sqlite3.dll','mod_spatialite.dll','libpq.dll') {
    $queue.Enqueue($name)
}
$seen = @{}
while ($queue.Count) {
    $name = $queue.Dequeue()
    if ($seen.ContainsKey($name)) {continue}
    $seen[$name] = $true
    $src = Join-Path $RuntimeDir $name
    $dst = Join-Path $OutputDir $name
    $imports = & $Dumpbin /dependents $src
    if ($LASTEXITCODE) {throw "Cannot read PE imports: $src"}
    foreach ($line in $imports) {
        if ($line -match '^\s+([\w.+-]+\.dll)\s*$') {
            $child = $Matches[1]
            if (Test-Path -LiteralPath (Join-Path $RuntimeDir $child)) {$queue.Enqueue($child)}
        }
    }
    Copy-Item -LiteralPath $src -Destination $dst -Force
}
Write-Output "Deployed $($seen.Count) spatial runtime libraries to $OutputDir."
