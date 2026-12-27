# Installs Multiplex.msix on this PC, starts it, and waits for its log to say
# that frames are being drawn. package.ps1 -Trust must have made the package.
# With -Server, the app must have been built for that @multiplex/emulate; its
# sign-in code is approved and the libraries must arrive.
param(
  [Parameter(Mandatory)] [string] $Package,
  [string] $Server,
  [string] $Shot,
  [int] $Seconds = 60
)
$ErrorActionPreference = 'Stop'

# Windows PowerShell has the Appx commands that pwsh may lack.
Import-Module Appx -UseWindowsPowerShell -WarningAction SilentlyContinue
Add-AppxPackage -Path $Package
$app = Get-AppxPackage -Name Multiplex.Console
$log = "$env:LOCALAPPDATA\Packages\$($app.PackageFamilyName)\LocalState\multiplex.log"
try {
  if ($Server) {
    # Windows keeps packaged apps off this PC's own ports otherwise.
    CheckNetIsolation LoopbackExempt -a "-n=$($app.PackageFamilyName)" | Out-Null
  }
  Start-Process "shell:AppsFolder\$($app.PackageFamilyName)!App"
  $approved = $false
  $deadline = (Get-Date).AddSeconds($Seconds)
  do {
    Start-Sleep 1
    $text = if (Test-Path $log) { Get-Content $log -Raw } else { '' }
    if ($Server -and $text -match 'pin_request=0' -and -not $approved) {
      Start-Sleep 3
      Invoke-WebRequest -Method Post "$Server/emulate/pins/1/approve" | Out-Null
      $approved = $true
    }
    $drawn = ($text -split "`n" | Where-Object { $_ -match 'MPX_PERF' }).Count
    $listed = $text -match 'MPX_PLEX catalog=0'
    $seen = if ($Server) { $listed -and $drawn -ge 3 } else { $drawn -ge 1 }
  } until ($seen -or (Get-Date) -gt $deadline)
  if ($Shot) {
    Add-Type -AssemblyName System.Windows.Forms, System.Drawing
    $b = [Windows.Forms.Screen]::PrimaryScreen.Bounds
    $image = [Drawing.Bitmap]::new($b.Width, $b.Height)
    [Drawing.Graphics]::FromImage($image).CopyFromScreen(0, 0, 0, 0, $b.Size)
    $image.Save([IO.Path]::GetFullPath($Shot))
  }
  if (Test-Path $log) { Get-Content $log }
  if (-not $seen) {
    # Why Windows would not start it, if it says.
    foreach ($name in 'Application', 'Microsoft-Windows-AppModel-Runtime/Admin',
      'Microsoft-Windows-TWinUI/Operational', 'Microsoft-Windows-AppXDeploymentServer/Operational') {
      Get-WinEvent -LogName $name -MaxEvents 40 -ErrorAction SilentlyContinue |
        Where-Object { $_.Message -match 'multiplex' -and $_.LevelDisplayName -ne 'Information' } |
        Select-Object -First 4 | ForEach-Object { "[$name] $($_.Message)" }
    }
    throw "After $Seconds s the app had not drawn$(if ($Server) { ' its libraries' }). Its log is above, if it wrote one."
  }
} finally {
  Remove-AppxPackage $app.PackageFullName
}
