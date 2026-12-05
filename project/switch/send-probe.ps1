# Sends the Switch probe to the console over Wi-Fi and prints what it reports (WORK_LOG 165).
# On the Switch first: Atmosphere running, the homebrew menu opened THROUGH A GAME (hold R while
# starting any game = full memory), then Y = "nxlink netloader" (it shows the Switch's IP).
# Usage: project\switch\send-probe.ps1 [-Ip 192.168.x.x]
#   Without -Ip, nxlink looks for the Switch on the network by itself.
#   Windows may ask to let nxlink use the network (it listens for the probe's report): allow it on
#   private networks, otherwise the probe still runs but its report only goes to the SD card.
param([string]$Ip = "")
$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$nro = "$PSScriptRoot\probe\out\spyronx_probe.nro"
$nxlink = "$root\TOOLS\devkitpro\tools\bin\nxlink.exe"
if (-not (Test-Path $nro)) { throw "build it first: project\switch\build-probe.ps1" }
$nxargs = @("-s")
if ($Ip) { $nxargs += @("-a", $Ip) }
& $nxlink @nxargs $nro
