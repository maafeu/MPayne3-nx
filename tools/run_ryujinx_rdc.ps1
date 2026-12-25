# katamari-nx: one emulator run with RenderDoc captures of Ryujinx's Vulkan back end (banjo-nx's method,
# docs/deko3d-renderer.md section 12): RenderDoc 1.46's Vulkan layer enabled in Ryujinx's environment only
# (VK_LAYER_PATH = the RenderDoc folder, ENABLE_VULKAN_RENDERDOC_CAPTURE = 1), and qrenderdoc running
# tools/rdc_trigger.py, which connects to the target and takes captures -Times seconds after connecting.
# The same rules as tools/run_ryujinx.ps1: no other Ryujinx running, free commit memory at least -MinCommitGB,
# only the processes it started are stopped.
#   powershell -File tools/run_ryujinx_rdc.ps1 -Seconds 420 -Name rdc1 -Toml out/x.toml -Times "330,345"
param([int]$Seconds = 420, [string]$Name = "rdc", [string]$Toml = "", [string]$Times = "330", [double]$MinCommitGB = 8,
      [string]$Build = "switch")
# MPayne3-nx (2026-12-13): -Build, as tools/run_ryujinx.ps1: the NRO of app\out\<-Build> (switch-pgo-use-builtin is
# the package's build; switch\ held the 12-03 NRO).
$root = Split-Path -Parent $PSScriptRoot
# renut-ultimate (2026-11-13): the RenderDoc folder from RENDERDOC_DIR, else banjo-nx's copy.
# MPayne3-nx (2026-12-03): this PC's installed RenderDoc (C:\Program Files\RenderDoc) when RENDERDOC_DIR is not set.
$rdcDir = if ($env:RENDERDOC_DIR) { $env:RENDERDOC_DIR } elseif (Test-Path "C:\Program Files\RenderDoc\qrenderdoc.exe") { "C:\Program Files\RenderDoc" } else { "D:\Banjo kazooie port\tools\RenderDoc_1.46_64" }
# MPayne3-nx (2026-12-03): this port's emulator, data folder, SD folder and NRO, as tools/run_ryujinx.ps1 (RYUJINX_EXE
# picks the build: publish-fork\ for this game, emu3), the NRO of app\out\<-Build> copied to the SD at each run.
$ryu = if ($env:RYUJINX_EXE) { $env:RYUJINX_EXE } else { Join-Path $env:USERPROFILE "Desktop\Ryujinx\publish\Ryujinx.exe" }
$data = Join-Path $env:USERPROFILE "Desktop\Ryujinx\MPayne3"
$sd = Join-Path $data "sdcard\switch\MPayne3"
$nro = Join-Path $sd "MPayne3.nro"
$out = Join-Path $root "out\emu_runs\$Name"
if (Get-Process -Name Ryujinx -ErrorAction SilentlyContinue) { Write-Output "a Ryujinx is running (another port's?): not starting"; exit 2 }
$os = Get-CimInstance Win32_OperatingSystem
$freeCommit = $os.FreeVirtualMemory / 1MB
if ($freeCommit -lt $MinCommitGB) { Write-Output ("free commit memory {0:N1} GB < {1} GB: not starting" -f $freeCommit, $MinCommitGB); exit 3 }
$built = Join-Path $root "app\out\$Build\renut.nro"
if (-not (Test-Path $built)) { Write-Output "no NRO at $built"; exit 4 }
Copy-Item $built $nro -Force
# ilomilo-nx (2026-11-25; renut-ultimate port 291): the SD's own toml is saved and put back after the run.
$sdToml = Join-Path $sd "mpayne3.toml"
$savedToml = Join-Path $root "out\emu_sd_toml_saved.toml"
if ($Toml) { if (Test-Path $sdToml) { Copy-Item $sdToml $savedToml -Force } else { Remove-Item $savedToml -ErrorAction SilentlyContinue }; Copy-Item $Toml $sdToml -Force }
New-Item -ItemType Directory -Force $out | Out-Null
$logs = Join-Path $sd "logs"
if (Test-Path $logs) { Remove-Item -Recurse -Force $logs }
if ($env:RYUJINX_DOTNET_ROOT) { $env:DOTNET_ROOT = $env:RYUJINX_DOTNET_ROOT }
# An explicit layer through VK_LAYER_PATH: it is enabled by VK_INSTANCE_LAYERS (ENABLE_VULKAN_RENDERDOC_CAPTURE alone only
# acts on an implicit, registered layer: the first run's trigger found no target).
$env:VK_LAYER_PATH = $rdcDir
$env:VK_INSTANCE_LAYERS = "VK_LAYER_RENDERDOC_Capture"
$env:ENABLE_VULKAN_RENDERDOC_CAPTURE = "1"
$p = Start-Process -FilePath $ryu -ArgumentList @("-r", "`"$data`"", "`"$nro`"") -PassThru -WindowStyle Minimized `
     -RedirectStandardOutput (Join-Path $out "ryujinx_stdout.txt") -RedirectStandardError (Join-Path $out "ryujinx_stderr.txt")
Remove-Item Env:\VK_LAYER_PATH, Env:\VK_INSTANCE_LAYERS, Env:\ENABLE_VULKAN_RENDERDOC_CAPTURE
$env:RDC_OUT = $out
$env:RDC_TIMES = $Times
$q = Start-Process -FilePath (Join-Path $rdcDir "qrenderdoc.exe") -ArgumentList @("--python", "`"$(Join-Path $root 'tools\rdc_trigger.py')`"") `
     -PassThru -WindowStyle Minimized
Write-Output ("started Ryujinx pid {0} and qrenderdoc pid {1} (free commit {2:N1} GB)" -f $p.Id, $q.Id, $freeCommit)
$deadline = (Get-Date).AddSeconds($Seconds)
while ((Get-Date) -lt $deadline -and -not $p.HasExited) { Start-Sleep -Seconds 2 }
if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force; Write-Output "stopped Ryujinx pid $($p.Id) after $Seconds s" }
Start-Sleep -Seconds 3
if (-not $q.HasExited) { Stop-Process -Id $q.Id -Force; Write-Output "stopped qrenderdoc pid $($q.Id)" }
if (Test-Path $logs) { Copy-Item -Recurse $logs (Join-Path $out "logs") -Force }
if ($Toml) { if (Test-Path $savedToml) { Copy-Item $savedToml $sdToml -Force; Remove-Item $savedToml } else { Remove-Item $sdToml -ErrorAction SilentlyContinue } }
if ($Toml) { Write-Output "the SD's toml put back" }
$caps = Join-Path $sd "capturas"
if (Test-Path $caps) { Get-ChildItem $caps -Filter *.png | Move-Item -Destination $out -Force -ErrorAction SilentlyContinue }
Get-Content (Join-Path $out "trigger.txt") -ErrorAction SilentlyContinue
