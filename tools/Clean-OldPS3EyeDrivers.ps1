<#
.SYNOPSIS
    Safely removes old PS3 Eye drivers (CL-Eye, Zadig libusb-win32/libusbK for VID_1415&PID_2000,
    and PSCam4Win) from the Windows Driver Store so PS3 Eye Camera can install cleanly.
.NOTES
    Run as Administrator. Only targets packages associated with Sony PS3 Eye (VID_1415&PID_2000)
    or Code Laboratories CL-Eye; unrelated USB/libusb devices are never touched.
#>
param(
    [switch]$Force
)

$ErrorActionPreference = "Stop"

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    Write-Host "[ERROR] Please run this script from an Administrator PowerShell / Terminal." -ForegroundColor Red
    exit 1
}

Write-Host "Scanning Windows Driver Store for legacy PS3 Eye drivers..." -ForegroundColor Cyan

$raw = & pnputil /enum-drivers
$blocks = ($raw -join "`n") -split "(?m)^\s*$"
$targets = @()

foreach ($b in $blocks) {
    if ($b -notmatch "Published Name:\s*(oem\d+\.inf)") { continue }
    $oem = $Matches[1]
    $orig = if ($b -match "Original Name:\s*(.+)") { $Matches[1].Trim() } else { "" }
    $prov = if ($b -match "Provider Name:\s*(.+)") { $Matches[1].Trim() } else { "" }
    $sign = if ($b -match "Signer Name:\s*(.+)")   { $Matches[1].Trim() } else { "" }

    $isClEye     = ($prov -match "Code Laboratories") -or ($orig -match "ps3eyecamera\.inf")
    $isPs3LibUsb = ($b -match "VID_1415&PID_2000") -and ($prov -match "libusb|libwdi" -or $b -match "libusb-win32|libusbK")
    $isPsCam4Win = ($prov -match "PSCam4Win")

    if ($isClEye -or $isPs3LibUsb -or $isPsCam4Win) {
        $targets += [PSCustomObject]@{
            Published = $oem
            Original  = $orig
            Provider  = $prov
            Signer    = $sign
        }
    }
}

if ($targets.Count -eq 0) {
    Write-Host "[OK] No conflicting legacy PS3 Eye driver packages found." -ForegroundColor Green
    exit 0
}

Write-Host ""
Write-Host "Found the following legacy PS3 Eye driver package(s):" -ForegroundColor Yellow
$targets | Format-Table Published, Original, Provider, Signer -AutoSize

if (-not $Force) {
    $ans = Read-Host "Remove all listed packages from Driver Store? (Y/N)"
    if ($ans -notmatch "^[YyEe]$") {
        Write-Host "Cancelled."
        exit 0
    }
}

foreach ($t in $targets) {
    Write-Host "Removing $($t.Published) ($($t.Provider) / $($t.Original))..." -ForegroundColor Cyan
    & pnputil /delete-driver $t.Published /uninstall /force
}

Write-Host ""
Write-Host "[DONE] Legacy PS3 Eye drivers removed. Unplug and replug your PS3 Eye camera before running Setup." -ForegroundColor Green
