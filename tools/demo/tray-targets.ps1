# Return physical button centres, without activating the taskbar.
$ErrorActionPreference='Stop'
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public class PreviewTray {
    [DllImport("user32.dll")] public static extern IntPtr FindWindow(string cls,string title);
    [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr hwnd);
}
'@
$window=[PreviewTray]::FindWindow('Shell_TrayWnd',$null)
if (!$window -or [PreviewTray]::GetDpiForWindow($window) -ne 120) {throw 'Expected a taskbar at 125%'}
$ui=[System.Windows.Automation.AutomationElement]
$root=$ui::FromHandle($window)
$focusable=[System.Windows.Automation.PropertyCondition]::new($ui::IsKeyboardFocusableProperty,$true)
$items=$root.FindAll([System.Windows.Automation.TreeScope]::Descendants,$focusable)
$group=@(foreach($item in $items){
    $p=$item.Current
    $r=$p.BoundingRectangle
    if(!$p.IsOffscreen -and $r.Y -eq 1380 -and $r.X -gt 2080 -and $r.Width -eq 40 -and $r.Height -eq 60){
        [pscustomobject]@{x=[int]$r.X;kind=$p.ClassName}
    }
})
$group=@($group|Sort-Object x)
if (!$group.Count) {
    # Explorer can temporarily publish only the taskbar root.
    Write-Output 0
    exit 0
}
$first=@($group|Where-Object kind -eq 'SystemTray.OmniButtonRight')
if($first.Count -ne 1){throw 'Could not identify the Refined sound button'}
$start=$first[0].x
$buttons=@($group|Where-Object {$_.x -ge $start -and $_.x -lt $start+160})
if(($buttons.kind -join ',') -ne 'SystemTray.OmniButtonRight,Button,SystemTray.AccentButton,Button'){
    throw 'Expected Sound, Bluetooth, network and Quick Settings on this desktop'
}
for($i=0;$i -lt 4;$i++){
    if($buttons[$i].x -ne $start+40*$i){throw 'Unexpected button spacing'}
}
$start
