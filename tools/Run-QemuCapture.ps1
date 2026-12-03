# Run-QemuCapture.ps1 - boot QEMU with OVMF headless and grab framebuffer
# snapshots through the monitor's screendump command.
# The loop only writes PPM (fast); everything is converted to PNG afterwards.
#
#   powershell -ExecutionPolicy Bypass -File tools\Run-QemuCapture.ps1 -Seconds 24 -IntervalMs 200
#   python tools\verify_shots.py
param(
  [string]$Fd         = 'D:\AIProject\edk2\Build\OvmfX64\DEBUG_VS2019\FV\OVMF.fd',
  [string]$OutDir     = (Join-Path (Split-Path -Parent $PSScriptRoot) 'run_logs\bootanim'),
  [string]$Qemu       = 'C:\Program Files\qemu\qemu-system-x86_64.exe',
  [int]   $Seconds    = 25,
  [int]   $IntervalMs = 200,
  [int]   $Port       = 4455,
  [int]   $XRes       = 1920,
  [int]   $YRes       = 1080,
  [int]   $MemMb      = 512
)

$ErrorActionPreference = 'Stop'
$qemu = $Qemu
if (-not (Test-Path -LiteralPath $qemu)) { throw "qemu not found: $qemu" }
if (-not (Test-Path -LiteralPath $Fd))   { throw "firmware not found: $Fd" }

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
Get-ChildItem -LiteralPath $OutDir -File -ErrorAction SilentlyContinue |
  Where-Object { $_.Extension -in @('.png', '.ppm', '.log', '.csv') } | Remove-Item -Force
$serial = Join-Path $OutDir 'serial.log'
$csv    = Join-Path $OutDir 'shots.csv'

$memArg = '{0}M' -f $MemMb
$qemuArgs = @(
  '-machine', 'q35', '-m', $memArg, '-smp', '2',
  '-vga', 'none', '-device', ('VGA,xres={0},yres={1}' -f $XRes, $YRes),
  '-bios', $Fd,
  '-display', 'none',
  '-serial', ('file:{0}' -f $serial),
  '-monitor', ('tcp:127.0.0.1:{0},server,nowait' -f $Port),
  '-no-reboot'
)

$t0 = Get-Date
$proc = Start-Process -FilePath $qemu -ArgumentList $qemuArgs -PassThru -NoNewWindow
Write-Output ('qemu pid={0} started {1}' -f $proc.Id, $t0.ToString('HH:mm:ss.fff'))

$client = $null
for ($i = 0; $i -lt 100; $i++) {
  try {
    $client = New-Object System.Net.Sockets.TcpClient('127.0.0.1', $Port)
    break
  } catch { Start-Sleep -Milliseconds 100 }
}
if ($null -eq $client) { $proc.Kill(); throw 'monitor port never opened' }
$stream = $client.GetStream()
$writer = New-Object System.IO.StreamWriter($stream, [Text.Encoding]::ASCII, 65536, $true)
$writer.AutoFlush = $true

function Drain-Monitor {
  $buf = New-Object byte[] 65536
  while ($stream.DataAvailable) {
    $n = $stream.Read($buf, 0, $buf.Length)
    if ($n -le 0) { break }
  }
}

$writer.WriteLine('')
Start-Sleep -Milliseconds 200
Drain-Monitor

$rows = New-Object System.Collections.Generic.List[string]
$rows.Add('index,host_ms,file')
$idx = 0
$deadline = $t0.AddSeconds($Seconds)
while ((Get-Date) -lt $deadline -and -not $proc.HasExited) {
  $loopStart = Get-Date
  $name = 'shot_{0:d4}' -f $idx
  $ppm  = Join-Path $OutDir ($name + '.ppm')
  $writer.WriteLine(('screendump {0}' -f ($ppm -replace '\\', '/')))
  # wait until the file is complete: size unchanged across two samples
  $last = -1
  for ($k = 0; $k -lt 60; $k++) {
    Start-Sleep -Milliseconds 20
    $len = 0
    if (Test-Path -LiteralPath $ppm) { $len = (Get-Item -LiteralPath $ppm).Length }
    if ($len -gt 100000 -and $len -eq $last) { break }
    $last = $len
  }
  Drain-Monitor
  $hostMs = [int]((Get-Date) - $t0).TotalMilliseconds
  $rows.Add(('{0},{1},{2}.png' -f $idx, $hostMs, $name))
  $idx++
  $spent = [int]((Get-Date) - $loopStart).TotalMilliseconds
  if ($spent -lt $IntervalMs) { Start-Sleep -Milliseconds ($IntervalMs - $spent) }
}

$writer.WriteLine('quit')
Start-Sleep -Milliseconds 300
$client.Close()
if (-not $proc.HasExited) { $proc.Kill() }
$rows | Set-Content -LiteralPath $csv -Encoding ASCII

& python -c "from PIL import Image; import glob, os, sys; [ (Image.open(p).save(p[:-4]+'.png'), os.remove(p)) for p in glob.glob(os.path.join(sys.argv[1], '*.ppm')) ]" $OutDir
Write-Output ('captured {0} shots in {1} s -> {2}' -f $idx, $Seconds, $OutDir)
