# Copies kit files to the Switch's SD card (/switch/SpyroRecomp/) over USB (MTP), then reads each
# back into project\switch\game\out\sd_readback and compares SHA-256 (WORK_LOG 167: FolderItem.Size
# reads 0 for files on the Switch, so the read-back is the only check). The shell copy runs inside
# this process: it must stay alive until verified. Only on the user's yes for that copy.
#   copy-to-switch.ps1 -Kit "<kit>\SpyroRecomp" -Files spyronx.nro,spyro_shaders_nx.bin
param([Parameter(Mandatory)][string]$Kit, [Parameter(Mandatory)][string[]]$Files, [string]$Readback)
$ErrorActionPreference = 'Stop'
# Not as a param default: Windows PowerShell 5.1 leaves $PSScriptRoot empty there, and the read-back
# then went to E:\game\out\sd_readback (first use, test 7 - moved back, WORK_LOG 167).
if (-not $Readback) { $Readback = Join-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) 'game\out\sd_readback' }
# powershell -File passes "a,b" as one string: split it.
$Files = @($Files | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })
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
$dst = $appdir.GetFolder
'found /switch/SpyroRecomp: ' + (($dst.Items() | ForEach-Object Name) -join ', ')

New-Item -ItemType Directory -Force $Readback | Out-Null
$rb = $sh.NameSpace((Resolve-Path $Readback).Path)

foreach ($name in $Files) {
  $src = Join-Path $Kit $name
  $size = (Get-Item $src).Length
  $want = (Get-FileHash $src -Algorithm SHA256).Hash
  $t0 = Get-Date
  $dst.CopyHere($src, $flags)
  "copying $name ($size bytes), expected SHA-256 $want"
  Start-Sleep -Seconds ([Math]::Max(5, [int]($size / 1.6MB)))  # ~1.3 MB/s seen over MTP
  $ok = $false
  while (((Get-Date) - $t0).TotalSeconds -lt 300) {
    $item = Find-Child $dst $name
    if ($item) {
      $local = Join-Path $Readback $name
      try { if (Test-Path $local) { Remove-Item $local -Force } } catch { Start-Sleep -Seconds 5; continue }
      $rb.CopyHere($item, $flags)
      # Wait until the read-back has its full size (it is written while we look).
      for ($k = 0; $k -lt 240; $k++) {
        if ((Test-Path $local) -and (Get-Item $local).Length -eq $size) { break }
        Start-Sleep -Milliseconds 500
      }
      Start-Sleep -Seconds 1
      $got = $null
      try { $got = (Get-FileHash $local -Algorithm SHA256).Hash } catch { }
      if ($got -eq $want) { $ok = $true; break }
      $len = if (Test-Path $local) { (Get-Item $local).Length } else { 0 }
      "  not yet: read back $len bytes" + $(if ($got) { ", hash $($got.Substring(0, 8))..." } else { '' })
    }
    Start-Sleep -Seconds 5
  }
  $secs = [int]((Get-Date) - $t0).TotalSeconds
  if ($ok) { "VERIFIED $name after $secs s: the read-back matches ($want)" }
  else { "FAILED $name after $secs s: no matching read-back"; exit 1 }
}
'all copied and verified'
