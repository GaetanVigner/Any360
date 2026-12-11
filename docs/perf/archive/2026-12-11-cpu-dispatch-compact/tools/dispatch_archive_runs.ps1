param([string]$Out = 'C:\Users\Gaetan\AppData\Local\Temp\claude\4b3779b33b6aeead\673148a0-206e-4339-b0bc-a9088a8c3a3c\scratchpad\archive_runs2', [int]$Runs = 3)
$S = 'C:\Users\Gaetan\AppData\Local\Temp\claude\4b3779b33b6aeead\673148a0-206e-4339-b0bc-a9088a8c3a3c\scratchpad'
$exe = 'F:\Any360\any360-cpu-dispatch\out\cpu-dispatch\cpu\cpu_dispatch_bench.exe'
New-Item -ItemType Directory -Force $Out | Out-Null
$utf8 = New-Object Text.UTF8Encoding $false
function Save([string]$path, [string[]]$cmd) { [IO.File]::WriteAllText($path, ((& $exe @cmd) -join "`n") + "`n", $utf8) }
. F:\Crackdown\tools\machine-lock.ps1
Invoke-WithMachineLock -Lane A -Cores 0x0F00 -Name 'cpu-dispatch archive bench (warm + cold, one binary)' -ScriptBlock {
    [IO.Directory]::CreateDirectory($Out) | Out-Null
    if (-not (Test-Path $Out)) { throw "no output dir $Out" }
    [System.Diagnostics.Process]::GetCurrentProcess().ProcessorAffinity = [IntPtr]0x0F00
    for ($r = 1; $r -le $Runs; ++$r) {
        foreach ($t in 'crackdown', 'mirrorsedge') {
            Save "$Out\cpu_dispatch_bench_${t}_run$r.txt" @('65536', $t)
            Save "$Out\cpu_dispatch_bench_cold_entries_${t}_run$r.txt" @('2048', $t, 'cold', "$S\entries_$t.txt")
            Save "$Out\cpu_dispatch_bench_cold_uniform_${t}_run$r.txt" @('2048', $t, 'cold')
            Save "$Out\cold_unpaired_${t}_r$r.txt" @('2048', $t, 'coldrows')
            "run $r $t done"
        }
    }
}

