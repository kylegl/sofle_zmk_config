param(
    [string]$Port,
    [string]$Command = 'PING',
    [switch]$Arm,
    [switch]$ListPorts
)

$ErrorActionPreference = 'Stop'

if ($ListPorts) {
    if ($Arm -or $PSBoundParameters.ContainsKey('Port') -or $PSBoundParameters.ContainsKey('Command')) {
        throw '-ListPorts cannot be combined with -Port, -Command, or -Arm.'
    }
    [System.IO.Ports.SerialPort]::GetPortNames() | Sort-Object
    return
}

# Reject arbitrary serial bytes and out-of-range values before opening the port.
if ($Command -cne 'PING') {
    if (-not $Arm) {
        throw 'Actions require -Arm. Without -Arm, only PING is allowed.'
    }

    $parts = $Command -csplit ' '
    $bounds = @()
    switch -CaseSensitive ($parts[0]) {
        'TAP'         { $bounds = @(4, 115) }
        'CHORD'       { $bounds = @(1, 127, 4, 115, 1, 1000) }
        'MOVE'        { $bounds = @(-127, 127, -127, 127) }
        'CLICK'       { $bounds = @(1, 5) }
        'SCROLL'      { $bounds = @(-127, 127) }
        'RELEASE_ALL' { $bounds = @() }
        default       { throw 'Unknown command. Use PING, TAP, CHORD, MOVE, CLICK, SCROLL, or RELEASE_ALL.' }
    }

    if ($parts[0] -cin @('TAP','CLICK') -and $parts.Count -eq 3) { $bounds += @(1, 1000) }
    if ($parts[0] -ceq 'CHORD' -and $parts.Count -ge 5) { $bounds += @(0, 100) }
    if ($parts[0] -ceq 'CHORD' -and $parts.Count -eq 6) { $bounds += @(0, 100) }
    if ($parts.Count -ne (1 + $bounds.Count / 2)) {
        throw 'Wrong number of command arguments.'
    }
    for ($i = 1; $i -lt $parts.Count; $i++) {
        $value = 0
        if ($parts[$i] -cnotmatch '\A(?:0|[1-9][0-9]*|-[1-9][0-9]*)\z' -or
            -not [int]::TryParse($parts[$i], [ref]$value) -or
            $value -lt $bounds[($i - 1) * 2] -or $value -gt $bounds[($i - 1) * 2 + 1]) {
            throw 'Invalid command argument. Use decimal integers within the documented range.'
        }
    }
} elseif ($Arm) {
    throw '-Arm is only for an action command, not PING.'
}

if ($Port -cnotmatch '\ACOM[1-9][0-9]*\z') {
    throw 'Specify a COM port with -Port COMn (for example, COM3).'
}

function Send-UsbCommand {
    param([System.IO.Ports.SerialPort]$Serial, [string]$Request, [string]$Expected)

    $Serial.Write($Request + "`n")
    $reply = $Serial.ReadLine()
    if ($reply -cne $Expected) {
        throw "Response to '$Request' was '$reply', expected '$Expected'."
    }
    Write-Output $reply
}

$serial = $null
$armAttempted = $false
$failure = $null
try {
    $serial = [System.IO.Ports.SerialPort]::new($Port.ToUpperInvariant(), 115200, [System.IO.Ports.Parity]::None, 8, [System.IO.Ports.StopBits]::One)
    $serial.Handshake = [System.IO.Ports.Handshake]::None
    $serial.Encoding = [System.Text.Encoding]::ASCII
    $serial.NewLine = "`n"
    $serial.DtrEnable = $true
    $serial.ReadTimeout = 3000
    $serial.WriteTimeout = 1500
    $serial.Open()

    $serial.Write("PING`n")
    $pong = $serial.ReadLine()
    if ($pong -cne 'PONG SOFLE_USB_V1' -and $pong -cne 'PONG SOFLE_USB_V2') {
        throw "Response to 'PING' was '$pong', expected 'PONG SOFLE_USB_V1' or 'PONG SOFLE_USB_V2'."
    }
    Write-Output $pong
    if ($Arm) {
        $armAttempted = $true
        Send-UsbCommand $serial 'ARM' 'OK ARM'
        $verb = ($Command -split ' ', 2)[0]
        Send-UsbCommand $serial $Command ("OK " + $verb)
    }
} catch {
    $failure = $_
} finally {
    if ($armAttempted -and $null -ne $serial -and $serial.IsOpen) {
        foreach ($cleanup in @('RELEASE_ALL', 'DISARM')) {
            try {
                Send-UsbCommand $serial $cleanup ("OK " + $cleanup)
            } catch {
                if ($null -eq $failure) { $failure = $_ }
                else { Write-Warning "Cleanup $cleanup failed: $_" }
            }
        }
    }
    if ($null -ne $serial) {
        try {
            if ($serial.IsOpen) { $serial.Close() }
        } catch {
            if ($null -eq $failure) { $failure = $_ }
            else { Write-Warning "Serial close failed: $_" }
        } finally {
            $serial.Dispose()
        }
    }
}
if ($null -ne $failure) { throw $failure }
