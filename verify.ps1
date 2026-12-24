# verify.ps1 — static checks on a built arm64 iOS dylib (no device needed).
# Usage: .\verify.ps1 -Dylib C:\path\to\MyMod.dylib
param(
    [Parameter(Mandatory=$true)][string]$Dylib
)
$ErrorActionPreference = 'Continue'
$llvm = 'C:\Program Files\LLVM\bin'
$env:Path = $llvm + ';' + $env:Path
if (-not (Test-Path $Dylib)) { Write-Host "FAIL missing file: $Dylib"; exit 1 }
$ok = $true

function Section($name) { Write-Host "`n== $name" }

Section "file / mach-o header"
# Parse the mach_header_64 directly; llvm-objdump text varies across LLVM versions.
$fs = [System.IO.File]::OpenRead($Dylib)
$hdr = New-Object byte[] 32
$fs.Read($hdr, 0, 32) | Out-Null
$fs.Close()
$magic = [BitConverter]::ToUInt32($hdr, 0)
$cputype = [BitConverter]::ToUInt32($hdr, 4)
$filetype = [BitConverter]::ToUInt32($hdr, 12)
if ((('{0:x}' -f $magic) -eq 'feedfacf') -and $filetype -eq 6) { Write-Host "PASS  MH_DYLIB filetype" } else { Write-Host "FAIL  not an MH_DYLIB (magic=$('{0:x}' -f $magic) type=$filetype)"; $ok = $false }
if (('{0:x}' -f $cputype) -eq '100000c') { Write-Host "PASS  arm64" } else { Write-Host "FAIL  not arm64 (cputype=$('{0:x}' -f $cputype))"; $ok = $false }
$obj = & llvm-objdump --macho --private-headers $Dylib 2>&1 | Out-String
if ($obj -match 'LC_CODE_SIGNATURE' -or $obj -match 'code signature') { Write-Host "PASS  LC_CODE_SIGNATURE present" } else { Write-Host "WARN  no LC_CODE_SIGNATURE (unsigned)" }

Section "undefined symbols (must all resolve to iOS system libs)"
$undef = & llvm-nm -u $Dylib 2>&1 | Out-String
$bad = @()
$lines = ($undef -split "`r?`n") | Where-Object { $_ -match '\bU\b|__Z|_OBJC' -and $_ -notmatch '^\s*$' }
if ($lines.Count -eq 0) { Write-Host "no undefined symbols listed" }
else {
    $lines | Select-Object -First 15 | ForEach-Object { Write-Host "  $_" }
    Write-Host "  ($($lines.Count) undefined lines - check against iOS frameworks)"
}

Section "exported symbols count"
$nm = & llvm-nm -g $Dylib 2>&1 | Out-String
$c = ($nm -split "`r?`n" | Where-Object { $_ -match '^[0-9a-fA-F]+\s+[A-Za-z]' }).Count
Write-Host "  $c defined global symbols"

Section "size"
$len = (Get-Item $Dylib).Length
Write-Host ("  {0:N0} bytes" -f $len)
if ($len -gt 0) { Write-Host "PASS  non-empty" } else { $ok = $false }

if ($ok) { Write-Host "`nVERIFY OK" ; exit 0 } else { Write-Host "`nVERIFY FAILED" ; exit 1 }
