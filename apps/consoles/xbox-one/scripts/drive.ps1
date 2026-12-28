# Stands in for the person at the console, for smoke-uwp.sh. Reads one command a
# line and answers each with "ok", then what was asked for, or with what failed.
#   install <package>   the app's log file
#   start, stop, remove
#   tap <key>           a virtual key code
#   shot <png>          the whole screen
$ErrorActionPreference = 'Stop'
# Windows PowerShell has the Appx commands that pwsh may lack.
Import-Module Appx -UseWindowsPowerShell -WarningAction SilentlyContinue 3>$null 6>$null
Add-Type -AssemblyName System.Drawing, System.Windows.Forms
Add-Type -Namespace Multiplex -Name Keys -MemberDefinition @'
[StructLayout(LayoutKind.Explicit, Size = 40)] struct Input {
  [FieldOffset(0)] public uint type;
  [FieldOffset(8)] public ushort key;
  [FieldOffset(10)] public ushort scan;
  [FieldOffset(12)] public uint flags;
}
[DllImport("user32.dll", SetLastError = true)] static extern uint SendInput(uint count, Input[] inputs, int size);
[DllImport("user32.dll")] static extern uint MapVirtualKey(uint code, uint type);
[DllImport("user32.dll")] public static extern bool SetProcessDPIAware();

// Down and up in one piece. Between two calls a slow machine can take long
// enough for the app to see a key that is held, and to repeat it.
public static bool Tap(ushort key) {
  const uint keyboard = 1, extended = 1, release = 2;
  bool arrow = key >= 0x25 && key <= 0x28;
  Input down = new Input { type = keyboard, key = key, scan = (ushort)MapVirtualKey(key, 0), flags = arrow ? extended : 0 };
  Input up = down;
  up.flags |= release;
  return SendInput(2, new[] { down, up }, 40) == 2;
}
'@
[void][Multiplex.Keys]::SetProcessDPIAware()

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
    'tap' {
      if (-not [Multiplex.Keys]::Tap([uint16] $Value)) {
        throw "Windows did not take key $Value (error $([Runtime.InteropServices.Marshal]::GetLastWin32Error()))"
      }
    }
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
