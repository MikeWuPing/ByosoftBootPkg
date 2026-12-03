param(
  [ValidateSet('Ovmf', 'Pkg')][string]$Target = 'Ovmf',
  [ValidateSet('DEBUG', 'RELEASE', 'NOOPT')][string]$BuildTarget = 'DEBUG'
)

# Build-ByosoftBoot.ps1 - bump the version, generate Version.h, then build.
#   -Target Ovmf  (default)  OvmfPkgX64 with ByosoftLogoDxe as the boot logo
#   -Target Pkg              the driver alone (compile check)

$ErrorActionPreference = 'Stop'
$tools  = $PSScriptRoot
$pkg    = Split-Path -Parent $tools
$repo   = Split-Path -Parent $pkg
$driver = Join-Path $pkg 'Drivers\ByosoftLogoDxe'
$logs   = Join-Path $repo 'run_logs'
New-Item -ItemType Directory -Force -Path $logs | Out-Null

# 1) new version -> Version.h + expected_version.txt
$v = & (Join-Path $tools 'New-BuildVersion.ps1') -ProjectRoot $pkg -OutputHeader (Join-Path $driver 'Version.h')
Set-Content -LiteralPath (Join-Path $pkg 'expected_version.txt') -Value $v.VersionString -Encoding ASCII -NoNewline
Write-Host ('[BBB] version {0}' -f $v.VersionString)

# 2) build through cmd.exe so the environment script applies to build itself
$dsc  = if ($Target -eq 'Ovmf') { 'OvmfPkg\OvmfPkgX64.dsc' } else { 'ByosoftBootPkg\ByosoftBootPkg.dsc' }
$log  = Join-Path $logs ('build_{0}.log' -f $Target)
$line = 'call "{0}" && build -p {1} -a X64 -t VS2019 -b {2}' -f (Join-Path $tools 'Set-ByosoftBootEnv.cmd'), $dsc, $BuildTarget
$p = Start-Process -FilePath 'cmd.exe' -ArgumentList @('/c', $line) -NoNewWindow -Wait -PassThru -RedirectStandardOutput $log -RedirectStandardError ($log + '.err')
Get-Content -LiteralPath $log -Tail 25
if ($p.ExitCode -ne 0) {
  Get-Content -LiteralPath ($log + '.err') -Tail 25 -ErrorAction SilentlyContinue
  throw ('build failed with exit code {0}; log: {1}' -f $p.ExitCode, $log)
}
Write-Host ('[BBB] build ok; log: {0}' -f $log)
