param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('development', 'league')]
    [string]$Mode,
    [Parameter(Mandatory = $true)]
    [ValidatePattern('^[A-Za-z0-9_.-]+$')]
    [string]$Player,
    [ValidateSet('team097_v1.5', 'team097_v3', 'team097_b2')]
    [string[]]$Opponents = @('team097_v1.5', 'team097_v3', 'team097_b2'),
    [ValidateRange(1, 20)][int]$MapsPerStyle = 1,
    [ValidateRange(0, 19)][int]$SkipPerStyle = 8,
    [ValidateRange(1, 10000)][int]$Count = 50,
    [int]$Seed
)

$ErrorActionPreference = 'Stop'
if ($Opponents -contains $Player -or @($Opponents | Select-Object -Unique).Count -ne $Opponents.Count) {
    throw 'Choose distinct players and opponents.'
}
if ($Mode -eq 'league' -and !$PSBoundParameters.ContainsKey('Seed')) {
    throw 'Supply the league pool seed explicitly.'
}
$mutex = [System.Threading.Mutex]::new($false, 'Local\Team097SerialLeague')
$locked = $false
$proc = Get-Process -Id $PID
$affinity = $proc.ProcessorAffinity
$priority = $proc.PriorityClass
$previous = @{}
$pushed = $false
try {
    try { $locked = $mutex.WaitOne(0) }
    catch [System.Threading.AbandonedMutexException] { $locked = $true }
    if (!$locked) { throw 'A serial benchmark is already active.' }
    $mask = $affinity.ToInt64()
    $proc.ProcessorAffinity = [IntPtr]($mask -band (-$mask))
    $proc.PriorityClass = 'Idle'
    foreach ($key in 'CMAKE_BUILD_PARALLEL_LEVEL','OMP_NUM_THREADS','OPENBLAS_NUM_THREADS') {
        $previous[$key] = [Environment]::GetEnvironmentVariable($key, 'Process')
        [Environment]::SetEnvironmentVariable($key, '1', 'Process')
    }
    Push-Location (Join-Path $PSScriptRoot '../../..')
    $pushed = $true
    if ($Mode -eq 'development') {
        & python -B bots/team097/tools/run_sparring.py $Player --opponents @Opponents --maps-per-style $MapsPerStyle --skip-per-style $SkipPerStyle
    } else {
        & python -B bots/team097/tools/run_league.py $Player @Opponents --only-new $Player --seed $Seed --count $Count --workers 1
    }
    if ($LASTEXITCODE -ne 0) { throw "Benchmark exited with code $LASTEXITCODE." }
} finally {
    if ($pushed) { Pop-Location }
    foreach ($key in $previous.Keys) {
        [Environment]::SetEnvironmentVariable($key, $previous[$key], 'Process')
    }
    if ($locked) {
        $proc.ProcessorAffinity = $affinity
        $proc.PriorityClass = $priority
        $mutex.ReleaseMutex()
    }
    $mutex.Dispose()
}
