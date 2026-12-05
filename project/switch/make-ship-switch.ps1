# Builds the Switch release (WORK_LOG 167): ship\release-switch\SpyroNX-<Version>-switch\ and its zip,
# ship\release-switch\RELEASE_NOTES.md and the pre-filled GitHub "new release" link in
# ship\RELEASE_LINK.txt. Contents: SpyroNX-Setup.exe (drop the game's .iso on it) + spyronx.nro (the
# game's shaders are inside it) + README.txt + licenses. No game files.
# Needs: project\switch\build-game.ps1 and project\switch\setup\build-setup.ps1 run first.
param(
  [string]$Version = 'v0.2.7-prealpha',
  [string]$Title = 'Pre-alpha 2.7 - the scuffed Switch port'
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$project = "$root\project"; $template = "$project\ship_template"; $tools = "$root\TOOLS"
$nro = "$project\switch\game\out\spyronx.nro"
$setup = "$project\switch\setup\out\SpyroNX-Setup.exe"
foreach ($f in $nro, $setup) { if (-not (Test-Path $f)) { throw "missing $f - build it first" } }
# The shaders must be inside the .nro (romfs): a build without the pack would need a file players can't make.
if (-not ([Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($nro))).Contains('SNXS')) { throw "spyronx.nro has no shader pack inside" }

$out = "$root\ship\release-switch"
$name = "SpyroNX-$Version-switch"
$rel = "$out\$name"
if (Test-Path $rel) { Remove-Item -Recurse -Force $rel }
New-Item -ItemType Directory -Force "$rel\licenses" | Out-Null
Copy-Item $setup "$rel\SpyroNX-Setup.exe"
Copy-Item $nro "$rel\spyronx.nro"
$utf8 = New-Object Text.UTF8Encoding($false)
$readme = [IO.File]::ReadAllText("$template\README_SWITCH.txt").Replace('{VERSION}', $Version)
[IO.File]::WriteAllText("$rel\README.txt", $readme.Replace("`r`n", "`n").Replace("`n", "`r`n"), $utf8)
Copy-Item "$template\LICENSE" "$rel\licenses\LICENSE.txt"
Copy-Item "$template\THIRD_PARTY_NOTICES.md" "$rel\licenses\THIRD_PARTY_NOTICES.md"
Copy-Item "$tools\src\rexglue-sdk\LICENSE" "$rel\licenses\reXglue-sdk.txt"
Copy-Item "$tools\src\plume\LICENSE" "$rel\licenses\plume.txt"
Copy-Item "$tools\src\XenosRecomp\LICENSE.md" "$rel\licenses\XenosRecomp.txt"

Get-ChildItem $out -Filter "SpyroNX-*-switch.zip" | Remove-Item -Force
$zip = "$out\$name.zip"
Compress-Archive -Path $rel -DestinationPath $zip -CompressionLevel Optimal -Force

$notes = [IO.File]::ReadAllText("$template\RELEASE_NOTES_SWITCH.md")
[IO.File]::WriteAllText("$out\RELEASE_NOTES.md", $notes, $utf8)
$tag = "$Version-switch"
$link = "https://github.com/Minuteworld94/Dawn-of-the-dragon-recomp/releases/new?tag=$([uri]::EscapeDataString($tag))" +
        "&target=main&title=$([uri]::EscapeDataString($Title))&body=$([uri]::EscapeDataString($notes.Replace("`r`n", "`n")))&prerelease=1"
[IO.File]::WriteAllText("$root\ship\RELEASE_LINK.txt", $link, $utf8)
Get-Item $zip | Select-Object FullName, @{n = 'MB'; e = { [math]::Round($_.Length / 1MB, 1) } }
