param(
    [string]$Executable = (Join-Path $PSScriptRoot '..\build-s4\orbit_simulator.exe'),
    [string]$OutputDirectory = (Join-Path $PSScriptRoot '..\build-s4\test-results\ui-smoke')
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class ApsilumeNumericalSmoke {
    [StructLayout(LayoutKind.Sequential)] public struct Point { public int X, Y; }
    [StructLayout(LayoutKind.Sequential)] public struct Rect { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr handle);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr handle, IntPtr after, int x, int y, int width, int height, uint flags);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr handle, out Rect rect);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr handle, ref Point point);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint flags, uint x, uint y, uint data, UIntPtr extra);
    [DllImport("user32.dll")] public static extern void keybd_event(byte code, byte scan, uint flags, UIntPtr extra);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern short VkKeyScan(char character);
    public static void Wheel(int delta) { mouse_event(0x0800, 0, 0, unchecked((uint)delta), UIntPtr.Zero); }
}
'@
[ApsilumeNumericalSmoke]::SetProcessDPIAware() | Out-Null
$Executable = (Resolve-Path -LiteralPath $Executable).Path
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$OutputDirectory = (Resolve-Path -LiteralPath $OutputDirectory).Path
$statePath = Join-Path $OutputDirectory 'ui-state.json'
$oldState = $env:ORBITSIMLITE_UI_STATE
$oldPath = $env:PATH
$process = $null

function Read-State {
    for($attempt = 0; $attempt -lt 60; $attempt++) {
        try { return Get-Content -LiteralPath $statePath -Raw | ConvertFrom-Json } catch { Start-Sleep -Milliseconds 50 }
    }
    throw 'Could not read application diagnostics.'
}

function Client-Origin {
    $point = New-Object ApsilumeNumericalSmoke+Point
    [ApsilumeNumericalSmoke]::ClientToScreen($script:handle, [ref]$point) | Out-Null
    return $point
}

function Send-Key([byte]$Code, [bool]$Control = $false) {
    [ApsilumeNumericalSmoke]::SetForegroundWindow($script:handle) | Out-Null
    if($Control) { [ApsilumeNumericalSmoke]::keybd_event(17, 0, 0, [UIntPtr]::Zero) }
    [ApsilumeNumericalSmoke]::keybd_event($Code, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 45
    [ApsilumeNumericalSmoke]::keybd_event($Code, 0, 2, [UIntPtr]::Zero)
    if($Control) { [ApsilumeNumericalSmoke]::keybd_event(17, 0, 2, [UIntPtr]::Zero) }
    Start-Sleep -Milliseconds 180
}

function Click-Widget([string]$Name) {
    $state = Read-State
    $property = $state.widgets.PSObject.Properties[$Name]
    if(-not $property) { throw "Widget not visible: $Name" }
    $bounds = $property.Value
    $origin = Client-Origin
    [ApsilumeNumericalSmoke]::SetCursorPos([int]($origin.X + $bounds.x + $bounds.w / 2), [int]($origin.Y + $bounds.y + $bounds.h / 2)) | Out-Null
    [ApsilumeNumericalSmoke]::mouse_event(2, 0, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 60
    [ApsilumeNumericalSmoke]::mouse_event(4, 0, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 250
}

function Set-Field([string]$Name, [string]$Value) {
    Click-Widget $Name
    Send-Key 65 $true
    foreach($character in $Value.ToCharArray()) {
        $code = [ApsilumeNumericalSmoke]::VkKeyScan($character)
        if(($code -band 256) -ne 0) { [ApsilumeNumericalSmoke]::keybd_event(16, 0, 0, [UIntPtr]::Zero) }
        [ApsilumeNumericalSmoke]::keybd_event([byte]($code -band 255), 0, 0, [UIntPtr]::Zero)
        [ApsilumeNumericalSmoke]::keybd_event([byte]($code -band 255), 0, 2, [UIntPtr]::Zero)
        if(($code -band 256) -ne 0) { [ApsilumeNumericalSmoke]::keybd_event(16, 0, 2, [UIntPtr]::Zero) }
        Start-Sleep -Milliseconds 25
    }
    Send-Key 13
}

function Scroll-Panel([int]$Delta) {
    $origin = Client-Origin
    [ApsilumeNumericalSmoke]::SetCursorPos($origin.X + 1350, $origin.Y + 600) | Out-Null
    Start-Sleep -Milliseconds 150
    [ApsilumeNumericalSmoke]::Wheel($Delta)
    Start-Sleep -Milliseconds 300
}

function Capture([string]$Name) {
    $origin = Client-Origin
    $rect = New-Object ApsilumeNumericalSmoke+Rect
    [ApsilumeNumericalSmoke]::GetClientRect($script:handle, [ref]$rect) | Out-Null
    [ApsilumeNumericalSmoke]::SetCursorPos($origin.X + 10, $origin.Y + $rect.Bottom - 10) | Out-Null
    Start-Sleep -Milliseconds 150
    $bitmap = New-Object System.Drawing.Bitmap($rect.Right, $rect.Bottom)
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    try {
        $graphics.CopyFromScreen($origin.X, $origin.Y, 0, 0, $bitmap.Size)
        $bitmap.Save((Join-Path $OutputDirectory "$Name.png"), [System.Drawing.Imaging.ImageFormat]::Png)
    } finally { $graphics.Dispose(); $bitmap.Dispose() }
    Read-State | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath (Join-Path $OutputDirectory "$Name.json") -Encoding UTF8
    Write-Output "Captured $Name"
}

try {
    if(Test-Path -LiteralPath $statePath) { Remove-Item -LiteralPath $statePath }
    $env:ORBITSIMLITE_UI_STATE = $statePath
    $dependencyPath = Join-Path $env:USERPROFILE 'vcpkg\installed\x64-windows\bin'
    if(Test-Path -LiteralPath $dependencyPath) { $env:PATH = "$dependencyPath;$env:PATH" }
    $arguments = '--run --scene 2 --integrator adaptive --dt 0.2 --substeps 1 --data-dir "' + (Join-Path $OutputDirectory 'data') + '"'
    $process = Start-Process -FilePath $Executable -ArgumentList $arguments -PassThru
    for($attempt = 0; $attempt -lt 100; $attempt++) {
        $process.Refresh()
        if($process.MainWindowHandle -ne [IntPtr]::Zero) { break }
        Start-Sleep -Milliseconds 100
    }
    $script:handle = $process.MainWindowHandle
    if($handle -eq [IntPtr]::Zero) { throw 'Application window did not open.' }
    [ApsilumeNumericalSmoke]::SetWindowPos($handle, [IntPtr](-1), 15, 15, 1440, 980, 0x0040) | Out-Null
    [ApsilumeNumericalSmoke]::SetForegroundWindow($handle) | Out-Null
    Start-Sleep -Milliseconds 800
    if(-not (Read-State).paused) { Click-Widget 'play' }
    Click-Widget 'section_0'
    Click-Widget 'section_1'
    Click-Widget 'section_2'
    if((Read-State).numerics.integrator -ne 'Adaptive RK4') { throw 'Adaptive launch setting was lost.' }
    Capture '01-adaptive-controls'
    Click-Widget 'step'
    $state = Read-State
    if($state.numerics.last_step.accepted -lt 1 -or $state.numerics.last_step.accepted_error_ratio -gt 1) {
        throw 'Adaptive step did not report accepted work within tolerance.'
    }
    Scroll-Panel -720
    Capture '02-adaptive-diagnostics'
    Scroll-Panel 2400
    Set-Field 'property_12' '-1'
    if([string]::IsNullOrEmpty((Read-State).error)) { throw 'Invalid tolerance was accepted.' }
    Capture '03-invalid-tolerance'
    Send-Key 27
    Set-Field 'property_9' '1'
    Set-Field 'property_12' '1e-14'
    Set-Field 'property_13' '1e-16'
    Set-Field 'property_14' '1e-16'
    Set-Field 'property_15' '1'
    Set-Field 'property_16' '1'
    $before = Read-State
    Click-Widget 'step'
    $after = Read-State
    if([string]::IsNullOrEmpty($after.numerical_error) -or -not $after.paused -or $after.time -ne $before.time) {
        throw 'Failed adaptive step did not pause and preserve time.'
    }
    foreach($component in @('x','y','z','vx','vy','vz')) {
        if($before.selected.$component -ne $after.selected.$component) {
            throw "Failed adaptive step changed selected-body $component."
        }
    }
    Scroll-Panel -720
    Capture '04-safe-failure'
    Scroll-Panel 2400
    Set-Field 'property_15' '1e-12'
    Set-Field 'property_16' '1e100'
    Set-Field 'property_12' '1e-8'
    Set-Field 'property_13' '1e-10'
    Set-Field 'property_14' '1e-10'
    Click-Widget 'step'
    if(-not [string]::IsNullOrEmpty((Read-State).numerical_error) -or (Read-State).time -le $before.time) {
        throw 'Corrected adaptive settings did not recover.'
    }
    Set-Field 'property_9' '0.01'
    Send-Key 73
    if((Read-State).numerics.integrator -ne 'Symplectic Euler') { throw 'Euler option was not retained.' }
    Click-Widget 'step'
    Capture '05-euler-retained'
    Send-Key 73
    if((Read-State).numerics.integrator -ne 'RK4') { throw 'RK4 option was not retained.' }
    Send-Key 73
    if((Read-State).numerics.integrator -ne 'Velocity Verlet') { throw 'Verlet option not available.' }
    Click-Widget 'step'
    Capture '06-verlet-diagnostics'
    Send-Key 80
    Start-Sleep -Milliseconds 800
    if(-not (Read-State).prediction -or -not [string]::IsNullOrEmpty((Read-State).prediction_error)) {
        throw 'Forecast failed with the selected solver.'
    }
    Capture '07-verlet-forecast'
    Click-Widget 'save'
    Set-Field 'scene_name' 'S4 numerical smoke'
    if((Read-State).dialog -eq 4) { Click-Widget 'dialog_primary' }
    if((Read-State).dirty) { throw 'Saving did not clear unsaved changes.' }
    Capture '08-saved-settings'
    Send-Key 73
    if((Read-State).numerics.integrator -ne 'Adaptive RK4') { throw 'Could not change method before reopening.' }
    Click-Widget 'load'
    Click-Widget 'saved_0'
    Click-Widget 'dialog_primary'
    if((Read-State).dialog -eq 6) { Click-Widget 'discard' }
    if(-not (Read-State).paused) { Click-Widget 'play' }
    $restored = Read-State
    if($restored.numerics.integrator -ne 'Velocity Verlet' -or $restored.dt -ne 0.01 -or
       $restored.numerics.adaptive.relative_tolerance -ne 1e-8) {
        throw 'Save and reopen did not preserve the method and numerical settings.'
    }
    Capture '09-reopened-settings'
    Write-Output 'Windows numerical UI smoke checks passed.'
} finally {
    if($process -and -not $process.HasExited) { Stop-Process -Id $process.Id }
    $env:ORBITSIMLITE_UI_STATE = $oldState
    $env:PATH = $oldPath
}
