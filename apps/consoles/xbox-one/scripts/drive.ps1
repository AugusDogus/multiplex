# Stands in for the person at the console, for smoke-uwp.sh. Reads one command a
# line and answers each with "ok", then what was asked for, or with what failed.
#   install <package>   the app's log file
#   start, stop, remove
#   down <key>, up <key>   virtual key codes
#   shot <png>          the whole screen
$ErrorActionPreference = 'Stop'
# Windows PowerShell has the Appx commands that pwsh may lack.
Import-Module Appx -UseWindowsPowerShell -WarningAction SilentlyContinue 3>$null 6>$null
Add-Type -AssemblyName System.Drawing, System.Windows.Forms
Add-Type -Namespace Multiplex -Name Keys -MemberDefinition @'
[DllImport("user32.dll")] public static extern void keybd_event(byte key, byte scan, uint flags, UIntPtr extra);
[DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint type);
[DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
'@
[void][Multiplex.Keys]::SetProcessDPIAware()

function Send-Key([byte] $Key, [uint32] $Flags) {
  # The arrows are extended keys.
  if ($Key -ge 0x25 -and $Key -le 0x28) { $Flags = $Flags -bor 1 }
  [Multiplex.Keys]::keybd_event($Key, [byte][Multiplex.Keys]::MapVirtualKey($Key, 0), $Flags, [UIntPtr]::Zero)
}

function Invoke-Step([string] $Name, [string] $Value) {
  switch ($Name) {
    'install' {
      Add-AppxPackage -Path $Value
      $script:app = Get-AppxPackage -Name Multiplex.Console
      # Windows keeps packaged apps off this PC's own ports otherwise.
      CheckNetIsolation LoopbackExempt -a "-n=$($app.PackageFamilyName)" | Out-Null
      "$env:LOCALAPPDATA\Packages\$($app.PackageFamilyName)\LocalState\multiplex.log"
    }
    'start' {
      Start-Process "shell:AppsFolder\$($app.PackageFamilyName)!App"
      foreach ($i in 1..100) {
        if (Get-Process multiplex -ErrorAction SilentlyContinue) { return }
        Start-Sleep -Milliseconds 100
      }
      # Why Windows would not start it, if it says.
      $why = foreach ($log in 'Application', 'Microsoft-Windows-AppModel-Runtime/Admin',
        'Microsoft-Windows-TWinUI/Operational') {
        Get-WinEvent -LogName $log -MaxEvents 40 -ErrorAction SilentlyContinue |
          Where-Object { $_.Message -match 'multiplex' -and $_.LevelDisplayName -ne 'Information' } |
          Select-Object -First 2 -ExpandProperty Message
      }
      throw "Windows did not start the app. $why"
    }
    'stop' { Get-Process multiplex -ErrorAction SilentlyContinue | Stop-Process -Force -PassThru | Wait-Process }
    'remove' { Remove-AppxPackage $app.PackageFullName }
    'down' { Send-Key ([byte] $Value) 0 }
    'up' { Send-Key ([byte] $Value) 2 }
    'shot' {
      $size = [Windows.Forms.Screen]::PrimaryScreen.Bounds.Size
      $image = [Drawing.Bitmap]::new($size.Width, $size.Height)
      $graphics = [Drawing.Graphics]::FromImage($image)
      $graphics.CopyFromScreen(0, 0, 0, 0, $size)
      $image.Save($Value)
      $graphics.Dispose()
      $image.Dispose()
    }
    default { throw "Unknown step $Name" }
  }
}

while ($null -ne ($line = [Console]::In.ReadLine())) {
  $name, $value = $line.Trim() -split ' ', 2
  try {
    $answer = Invoke-Step $name $value
    [Console]::Out.WriteLine("ok $answer")
  } catch {
    [Console]::Out.WriteLine("$($_.Exception.Message -replace '\s+', ' ')")
  }
}
