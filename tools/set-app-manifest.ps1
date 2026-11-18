<#
.SYNOPSIS
    Embeds a PerMonitorV2 DPI awareness application manifest (RT_MANIFEST, ID 1) into a Windows PE executable.
.DESCRIPTION
    Uses kernel32 Win32 resource update APIs (BeginUpdateResourceW, UpdateResourceW, EndUpdateResourceW)
    without requiring external resource compilers. Sets process-default PerMonitorV2 DPI awareness at
    process creation, before wWinMain or SetThreadDesktop executes.
#>
param(
    [Parameter(Mandatory=$true)]
    [string]$ExePath
)

$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;

public class Win32ManifestUpdate {
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern IntPtr BeginUpdateResourceW(string pFileName, bool bDeleteExistingResources);

    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern bool UpdateResourceW(IntPtr hUpdate, IntPtr lpType, IntPtr lpName, ushort wLanguage, byte[] lpData, uint cbData);

    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern bool EndUpdateResourceW(IntPtr hUpdate, bool fDiscard);
}
"@ -ErrorAction SilentlyContinue

$resolvedExe = (Resolve-Path $ExePath).Path

$manifestXml = @"
<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
  <application xmlns="urn:schemas-microsoft-com:asm.v3">
    <windowsSettings>
      <dpiAware xmlns="http://schemas.microsoft.com/SMI/2005/WindowsSettings">true/pm</dpiAware>
      <dpiAwareness xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">PerMonitorV2,PerMonitor</dpiAwareness>
    </windowsSettings>
  </application>
</assembly>
"@

$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
$manifestBytes = $utf8NoBom.GetBytes($manifestXml)

$hUpdate = [Win32ManifestUpdate]::BeginUpdateResourceW($resolvedExe, $false)
if ($hUpdate -eq [IntPtr]::Zero) {
    $err = [System.Runtime.InteropServices.Marshal]::GetLastWin32Error()
    throw "BeginUpdateResourceW failed on '$resolvedExe' with error code $err"
}

try {
    $rtManifest = [IntPtr]24  # RT_MANIFEST
    $manifestId = [IntPtr]1   # CREATEPROCESS_MANIFEST_RESOURCE_ID
    $ok = [Win32ManifestUpdate]::UpdateResourceW($hUpdate, $rtManifest, $manifestId, 0, $manifestBytes, [uint32]$manifestBytes.Length)
    if (-not $ok) {
        $err = [System.Runtime.InteropServices.Marshal]::GetLastWin32Error()
        throw "UpdateResourceW RT_MANIFEST failed with error code $err"
    }

    $ok = [Win32ManifestUpdate]::EndUpdateResourceW($hUpdate, $false)
    if (-not $ok) {
        $err = [System.Runtime.InteropServices.Marshal]::GetLastWin32Error()
        throw "EndUpdateResourceW failed with error code $err"
    }
    Write-Host "Embedded PerMonitorV2 DPI manifest into $resolvedExe ($($manifestBytes.Length) bytes)"
} catch {
    [Win32ManifestUpdate]::EndUpdateResourceW($hUpdate, $true)
    throw
}
