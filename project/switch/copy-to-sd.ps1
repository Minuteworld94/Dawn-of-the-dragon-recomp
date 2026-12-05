# Copies files to the same paths on the Switch's SD card over USB (MTP), creating folders by copying
# the local folder at the first level that is missing, then reads every file back into
# project\switch\game\out\sd_readback\<path> and compares SHA-256 (MTP reports size 0 for files on
# the Switch, so the read-back is the only check). Only on the user's yes for that copy.
#   copy-to-sd.ps1 -Root <local folder laid out like the SD> -Files atmosphere/contents/X/exefs.nsp,switch/a.nro
param([Parameter(Mandatory)][string]$Root, [Parameter(Mandatory)][string[]]$Files, [string]$Readback)
$ErrorActionPreference = 'Stop'
if (-not $Readback) { $Readback = Join-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) 'game\out\sd_readback' }
$Files = @($Files | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim().Replace('\', '/').Trim('/') } | Where-Object { $_ })
$Root = (Resolve-Path $Root).Path
$flags = 16 + 4 + 1024  # yes to all, no progress window, no error dialog
$sh = New-Object -ComObject Shell.Application

function Find-Child($folder, [string]$name) {
  foreach ($i in $folder.Items()) { if ($i.Name -eq $name) { return $i } }
  # MTP may hide the extension of known file types.
  $base = [IO.Path]::GetFileNameWithoutExtension($name)
  if ($base -and $base -ne $name) { foreach ($i in $folder.Items()) { if ($i.Name -eq $base -and -not $i.IsFolder) { return $i } } }
  return $null
}
# Deepest existing SD folder along $parts (folders only); returns @(folder, index of first missing part).
function Find-Deepest($sdRoot, [string[]]$parts) {
  $f = $sdRoot
  for ($i = 0; $i -lt $parts.Count; $i++) {
    $c = Find-Child $f $parts[$i]
    if (-not $c -or -not $c.IsFolder) { return @($f, $i) }
    $f = $c.GetFolder
  }
  return @($f, $parts.Count)
}

$sw = Find-Child $sh.NameSpace(17) 'Nintendo Switch'
if (-not $sw) { 'NO SWITCH: "Nintendo Switch" is not in This PC'; exit 2 }
$sdItem = Find-Child $sw.GetFolder 'SD Card'
if (-not $sdItem) { 'NO SD CARD folder on the Switch'; exit 2 }
$sd = $sdItem.GetFolder

# 1. Copy: for each file, the local item at the first missing level (a whole folder, or the file).
$copied = @{}
foreach ($rel in $Files) {
  $local = Join-Path $Root $rel
  if (-not (Test-Path -LiteralPath $local -PathType Leaf)) { "MISSING locally: $rel"; exit 1 }
  # Already inside a folder copied above: that copy is still running (MTP copies in the background),
  # so the SD would look half-made - looking again sent pieces twice (first Ultrahand copy, WORK_LOG 167).
  $covered = $false
  foreach ($k in $copied.Keys) { if ($rel.StartsWith($k + '/')) { $covered = $true; break } }
  if ($covered) { continue }
  $parts = $rel -split '/'
  $dirParts = if ($parts.Count -gt 1) { $parts[0..($parts.Count - 2)] } else { @() }
  $r = Find-Deepest $sd $dirParts
  $dest = $r[0]; $i = $r[1]
  $srcRel = ($parts[0..$i]) -join '/'
  if ($copied.ContainsKey($srcRel)) { continue }
  $src = Join-Path $Root $srcRel
  $copied[$srcRel] = $true
  $what = if ($i -lt $dirParts.Count) { "folder $srcRel/ (with everything in it)" } else { "file $srcRel" }
  "copying $what"
  $dest.CopyHere($src, $flags)
}

# 2. Verify every file by read-back.
New-Item -ItemType Directory -Force $Readback | Out-Null
$t0 = Get-Date
foreach ($rel in $Files) {
  $local = Join-Path $Root $rel
  $size = (Get-Item -LiteralPath $local).Length
  $want = (Get-FileHash -LiteralPath $local -Algorithm SHA256).Hash
  $parts = $rel -split '/'
  $rbDir = if ($parts.Count -gt 1) { Join-Path $Readback (($parts | Select-Object -SkipLast 1) -join '\') } else { $Readback }
  New-Item -ItemType Directory -Force $rbDir | Out-Null
  $rbFile = Join-Path $rbDir $parts[-1]
  $rb = $sh.NameSpace((Resolve-Path $rbDir).Path)
  $ok = $false
  while (((Get-Date) - $t0).TotalSeconds -lt 600) {
    $r = Find-Deepest $sd ($parts | Select-Object -SkipLast 1)
    $item = if ($r[1] -eq $parts.Count - 1) { Find-Child $r[0] $parts[-1] } else { $null }
    if ($item) {
      try { if (Test-Path -LiteralPath $rbFile) { Remove-Item -LiteralPath $rbFile -Force } } catch { Start-Sleep -Seconds 3; continue }
      $rb.CopyHere($item, $flags)
      for ($k = 0; $k -lt 240; $k++) {
        if ((Test-Path -LiteralPath $rbFile) -and (Get-Item -LiteralPath $rbFile).Length -eq $size) { break }
        Start-Sleep -Milliseconds 500
      }
      Start-Sleep -Seconds 1
      $got = $null
      try { $got = (Get-FileHash -LiteralPath $rbFile -Algorithm SHA256).Hash } catch { }
      if ($got -eq $want) { $ok = $true; break }
      $len = if (Test-Path -LiteralPath $rbFile) { (Get-Item -LiteralPath $rbFile).Length } else { 0 }
      "  not yet: $rel read back $len of $size bytes"
    }
    Start-Sleep -Seconds 3
  }
  $secs = [int]((Get-Date) - $t0).TotalSeconds
  if ($ok) { "VERIFIED /$rel ($size bytes) after $secs s" }
  else { "FAILED /$rel after $secs s: no matching read-back"; exit 1 }
}
'all copied and verified'
