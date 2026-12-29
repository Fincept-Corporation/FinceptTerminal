# check_signature.ps1 <file> <signing policy>: the file came back signed, whole and, for a release, trusted by Windows.
param([Parameter(Mandatory)][string]$File, [Parameter(Mandatory)][string]$Policy)
$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $File)) { Write-Host "::error::${File}: no signed file came back"; exit 1 }
$s = Get-AuthenticodeSignature -LiteralPath $File
$who = if ($s.SignerCertificate) { $s.SignerCertificate.GetNameInfo('SimpleName', $false) } else { '' }
Write-Host "${File}: $($s.Status), signed by '$who', time stamp: $([bool]$s.TimeStamperCertificate)"
if (-not $who -or $s.Status -in 'NotSigned', 'HashMismatch') {
    Write-Host "::error::${File} is not signed, or was changed after signing ($($s.Status))"; exit 1
}
if ($Policy -eq 'release-signing') {
    if ($s.Status -ne 'Valid') { Write-Host "::error::Windows does not trust the signature of ${File}: $($s.StatusMessage)"; exit 1 }
    if ($who -ne 'SignPath Foundation') { Write-Host "::error::${File} is signed by '$who', not by SignPath Foundation"; exit 1 }
    # Without a time stamp every installed copy would lose its signature the day the certificate ends.
    if (-not $s.TimeStamperCertificate) { Write-Host "::error::${File} has no time stamp"; exit 1 }
}
exit 0
