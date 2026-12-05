# Copies the run's results FROM the Switch's SD card (/switch/SpyroRecomp/logs and speed_report.txt)
# over USB (MTP) into a new folder project\switch\game\out\sd_logsN (WORK_LOG 167). Reads only:
# nothing on the card is changed.
#   copy-from-switch.ps1            -> next free sd_logsN
#   copy-from-switch.ps1 -Dest <dir>
param([string]$Dest)
$ErrorActionPreference = 'Stop'
$out = Join-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) 'game\out'
if (-not $Dest) {
  # One more than the highest sd_logsN there (sd_logs1-3 were never made; WORK_LOG 167).
  $n = 1 + (@(Get-ChildItem $out -Directory -Filter 'sd_logs*' | ForEach-Object { if ($_.Name -match '^sd_logs(\d+)$') { [int]$Matches[1] } }) + 0 | Measure-Object -Maximum).Maximum
  $Dest = Join-Path $out "sd_logs$n"
}
$flags = 16 + 4 + 1024  # yes to all, no progress window, no error dialog
$sh = New-Object -ComObject Shell.Application

function Find-Child($folder, [string]$name) {
  $base = [IO.Path]::GetFileNameWithoutExtension($name)
  foreach ($i in $folder.Items()) { if ($i.Name -eq $name -or $i.Name -eq $base) { return $i } }
  return $null
}

$sw = Find-Child $sh.NameSpace(17) 'Nintendo Switch'
if (-not $sw) { 'NO SWITCH: "Nintendo Switch" is not in This PC'; exit 2 }
$sd = Find-Child $sw.GetFolder 'SD Card'
if (-not $sd) { 'NO SD CARD folder on the Switch'; exit 2 }
$sf = Find-Child $sd.GetFolder 'switch'
$appdir = if ($sf) { Find-Child $sf.GetFolder 'SpyroRecomp' } else { $null }
if (-not $appdir) { 'NO /switch/SpyroRecomp folder on the SD card'; exit 2 }
$app = $appdir.GetFolder

New-Item -ItemType Directory -Force $Dest | Out-Null
$target = $sh.NameSpace((Resolve-Path $Dest).Path)
$items = @()
$logs = Find-Child $app 'logs'
if ($logs) { foreach ($i in $logs.GetFolder.Items()) { $items += $i } }
$report = Find-Child $app 'speed_report.txt'
if ($report) { $items += $report }
foreach ($i in $items) { $target.CopyHere($i, $flags) }
# The shell copies in the background: wait until the file count and sizes stop changing.
$last = ''
for ($k = 0; $k -lt 120; $k++) {
  Start-Sleep -Seconds 2
  $now = (Get-ChildItem $Dest -File | ForEach-Object { "$($_.Name)=$($_.Length)" }) -join ';'
  if ($now -eq $last -and (Get-ChildItem $Dest -File).Count -ge $items.Count) { break }
  $last = $now
}
"copied to $Dest :"
Get-ChildItem $Dest -File | Sort-Object LastWriteTime | ForEach-Object { '  {0}  {1:N0} bytes  {2}' -f $_.Name, $_.Length, $_.LastWriteTime }
