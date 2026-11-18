$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$target = Join-Path $repo 'IdleDimmer.exe'
$programs = [Environment]::GetFolderPath('Programs')
$shortcutPath = Join-Path $programs 'Idle Dimmer.lnk'

$wshell = New-Object -ComObject WScript.Shell
$shortcut = $wshell.CreateShortcut($shortcutPath)
$shortcut.TargetPath = $target
$shortcut.WorkingDirectory = $repo
$shortcut.Description = 'Idle Dimmer'
$shortcut.IconLocation = "$target,0"
$shortcut.Save()

Write-Host "Created shortcut: $shortcutPath -> $target"
if (Test-Path $shortcutPath) {
    Write-Host "SUCCESS: Shortcut verified on disk."
} else {
    throw "Shortcut file not found at $shortcutPath"
}
