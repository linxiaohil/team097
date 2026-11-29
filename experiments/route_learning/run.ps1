param(
    [ValidateSet('sample','train','play','report','check')]
    [string] $Stage = 'play',
    [string] $Python = 'python'
)
$ErrorActionPreference = 'Stop'
# Use the first two logical CPUs available to this process (one on a one-CPU host).
$proc = [Diagnostics.Process]::GetCurrentProcess()
$oldAffinity = $proc.ProcessorAffinity
$oldPriority = $proc.PriorityClass
$envNames = @('OPENBLAS_NUM_THREADS','OMP_NUM_THREADS','MKL_NUM_THREADS','CMAKE_BUILD_PARALLEL_LEVEL')
$savedEnv = @{}
foreach ($name in $envNames) { $savedEnv[$name] = [Environment]::GetEnvironmentVariable($name) }
Push-Location (Join-Path $PSScriptRoot '../../../..')
try {
    $mask = $oldAffinity.ToInt64()
    $first = $mask -band (-$mask)
    $rest = $mask -bxor $first
    $proc.ProcessorAffinity = [IntPtr]($first -bor ($rest -band (-$rest)))
    $proc.PriorityClass = 'BelowNormal'
    foreach ($name in $envNames) { [Environment]::SetEnvironmentVariable($name,'1') }
    $base = 'bots/team097/experiments/route_learning'
    switch ($Stage) {
        'sample' {
            New-Item -ItemType Directory -Force -Path build/route_learning | Out-Null
            & g++ -std=c++17 -O2 -Iengine "$base/probe.cpp" -o build/route_learning/route_probe.exe
            if ($LASTEXITCODE -ne 0) { throw 'Probe build failed' }
            & $Python -B "$base/make_data.py" --workers 1 --frames-per-seed 12
        }
        'train' { & $Python -B "$base/train.py" }
        'check' { & $Python -B "$base/check_weights.py" }
        'play' {
            & $Python -B "$base/install.py"
            if ($LASTEXITCODE -ne 0) { throw 'Strategy packaging failed' }
            & $Python -B bots/team097/tools/run_league.py route_hand route_linear route_mlp route_tactical team097_v1.5 --seed 7319021 --count 12 --workers 1
        }
        'report' { & $Python -B "$base/evaluate.py" }
    }
    if ($LASTEXITCODE -ne 0) { throw "$Stage failed, exit code $LASTEXITCODE" }
} finally {
    $proc.ProcessorAffinity = $oldAffinity
    $proc.PriorityClass = $oldPriority
    foreach ($name in $envNames) { [Environment]::SetEnvironmentVariable($name,$savedEnv[$name]) }
    Pop-Location
}
