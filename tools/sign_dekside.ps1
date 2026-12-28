param(
    [Parameter(Mandatory=$true)][string]$FilePath
)
$ErrorActionPreference = 'Stop'
$root = 'C:\Users\deksi\.gemini\antigravity\scratch\DesktopSnow'
$certDir = Join-Path $root 'cert'
New-Item -ItemType Directory -Path $certDir -Force | Out-Null
$cerPath = Join-Path $certDir 'DekSide.cer'
$thumbFile = Join-Path $certDir 'DekSide.thumb'

$signtool = Get-ChildItem 'C:\Program Files (x86)\Windows Kits\10\bin' -Filter 'signtool.exe' -Recurse -ErrorAction SilentlyContinue |
    Where-Object { $_.FullName -match 'x64' } | Sort-Object FullName | Select-Object -Last 1 -ExpandProperty FullName
if (-not $signtool) {
    Write-Output 'SIGNTOOL_NOT_FOUND'
    exit 1
}

$cert = $null
if (Test-Path $thumbFile) {
    $thumb = (Get-Content $thumbFile -Raw).Trim()
    $cert = Get-ChildItem Cert:\CurrentUser\My -CodeSigningCert | Where-Object { $_.Thumbprint -eq $thumb } | Select-Object -First 1
}
if (-not $cert) {
    $cert = Get-ChildItem Cert:\CurrentUser\My -CodeSigningCert | Where-Object { $_.Subject -eq 'CN=DekSide' } | Select-Object -First 1
}
if (-not $cert) {
    $cert = New-SelfSignedCertificate -Type CodeSigningCert `
        -Subject 'CN=DekSide' `
        -FriendlyName 'DekSide Code Signing (DesktopSnow)' `
        -CertStoreLocation 'Cert:\CurrentUser\My' `
        -NotAfter (Get-Date).AddYears(5)
    Export-Certificate -Cert $cert -FilePath $cerPath -Force | Out-Null
    Set-Content -Path $thumbFile -Value $cert.Thumbprint -NoNewline
    Write-Output "CERT_CREATED thumb=$($cert.Thumbprint)"
} elseif (-not (Test-Path $cerPath)) {
    Export-Certificate -Cert $cert -FilePath $cerPath -Force | Out-Null
}

& $signtool sign /sha1 $cert.Thumbprint /fd SHA256 /d 'DesktopSnow' /du 'https://github.com/DekSide/DesktopSnow' $FilePath
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Output "SIGNED_OK $FilePath"
