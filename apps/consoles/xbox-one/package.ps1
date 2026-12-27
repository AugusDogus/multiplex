# Puts a UWP build of multiplex.exe in Multiplex.msix, signed with a certificate
# that exists only while this runs. Developer Mode takes any signature.
#   pwsh package.ps1 -Exe build/multiplex.exe -Out build/Multiplex.msix
param(
  [Parameter(Mandatory)] [string] $Exe,
  [Parameter(Mandatory)] [string] $Out,
  # An installed app is only replaced by one with another version.
  [version] $Version = '1.0.0.0',
  # Trusts the certificate on this PC, so that the package installs here too.
  [switch] $Trust
)
$ErrorActionPreference = 'Stop'

$kits = "${env:ProgramFiles(x86)}\Windows Kits\10\bin"
$bin = Get-ChildItem $kits -Directory -Filter '10.*' |
  Where-Object { Test-Path "$($_.FullName)\x64\makeappx.exe" } |
  Sort-Object { [version] $_.Name } | Select-Object -Last 1
if (-not $bin) { throw "No makeappx.exe under $kits. Install the Windows 10 or 11 SDK." }
$tools = "$($bin.FullName)\x64"

$stage = Join-Path ([IO.Path]::GetTempPath()) "multiplex-$([guid]::NewGuid())"
Copy-Item "$PSScriptRoot\package" $stage -Recurse
Copy-Item $Exe "$stage\multiplex.exe"
$manifest = [xml](Get-Content "$stage\AppxManifest.xml" -Raw)
$manifest.Package.Identity.Version = "$Version"
$manifest.Save("$stage\AppxManifest.xml")
$cert = $null
try {
  & "$tools\makeappx.exe" pack /o /d $stage /p $Out
  if ($LASTEXITCODE) { throw "makeappx failed ($LASTEXITCODE)" }
  $cert = New-SelfSignedCertificate -Type Custom -Subject 'CN=Multiplex Test' `
    -KeyUsage DigitalSignature -CertStoreLocation Cert:\CurrentUser\My `
    -NotAfter (Get-Date).AddYears(1) `
    -TextExtension '2.5.29.37={text}1.3.6.1.5.5.7.3.3', '2.5.29.19={text}'
  & "$tools\signtool.exe" sign /fd SHA256 /sha1 $cert.Thumbprint $Out
  if ($LASTEXITCODE) { throw "signtool failed ($LASTEXITCODE)" }
  if ($Trust) {
    $store = [Security.Cryptography.X509Certificates.X509Store]::new('TrustedPeople', 'LocalMachine')
    $store.Open('ReadWrite')
    $store.Add([Security.Cryptography.X509Certificates.X509Certificate2]::new($cert.RawData))
    $store.Close()
  }
} finally {
  if ($cert) { Remove-Item "Cert:\CurrentUser\My\$($cert.Thumbprint)" -DeleteKey }
  Remove-Item $stage -Recurse -Force
}
