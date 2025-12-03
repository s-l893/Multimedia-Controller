# SIMPLE Media Bridge - No Complex Regex

Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;

public class VolumeAPI {
    [DllImport("user32.dll")]
    public static extern void keybd_event(byte bVk, byte bScan, uint dwFlags, uint dwExtraInfo);
    
    public const int VK_VOLUME_UP = 0xAF;
    public const int VK_VOLUME_DOWN = 0xAE;
    public const int VK_MEDIA_PLAY_PAUSE = 0xB3;
    public const int VK_MEDIA_NEXT_TRACK = 0xB0;
    public const int VK_MEDIA_PREV_TRACK = 0xB1;
}
"@

$global:currentVolume = 50

# Simple volume control - single step adjustments
function Set-VolumeQuick {
    param([int]$targetVolume)
    
    $diff = $targetVolume - $global:currentVolume
    
    if ([Math]::Abs($diff) -eq 0) { return }
    if ([Math]::Abs($diff) -gt 15) { return }
    
    Write-Host "Vol: $global:currentVolume -> $targetVolume"
    
    if ($diff -gt 0) {
        [VolumeAPI]::keybd_event([VolumeAPI]::VK_VOLUME_UP, 0, 0, 0)
        [VolumeAPI]::keybd_event([VolumeAPI]::VK_VOLUME_UP, 0, 2, 0)
        $global:currentVolume += 2
    } else {
        [VolumeAPI]::keybd_event([VolumeAPI]::VK_VOLUME_DOWN, 0, 0, 0)
        [VolumeAPI]::keybd_event([VolumeAPI]::VK_VOLUME_DOWN, 0, 2, 0)
        $global:currentVolume -= 2
    }
    
    $global:currentVolume = [Math]::Max(0, [Math]::Min(100, $global:currentVolume))
}

function Send-MediaKey {
    param([string]$key)
    
    switch ($key) {
        "PLAYPAUSE" { 
            [VolumeAPI]::keybd_event([VolumeAPI]::VK_MEDIA_PLAY_PAUSE, 0, 0, 0)
            [VolumeAPI]::keybd_event([VolumeAPI]::VK_MEDIA_PLAY_PAUSE, 0, 2, 0)
        }
        "NEXT" { 
            [VolumeAPI]::keybd_event([VolumeAPI]::VK_MEDIA_NEXT_TRACK, 0, 0, 0)
            [VolumeAPI]::keybd_event([VolumeAPI]::VK_MEDIA_NEXT_TRACK, 0, 2, 0)
        }
        "PREV" { 
            [VolumeAPI]::keybd_event([VolumeAPI]::VK_MEDIA_PREV_TRACK, 0, 0, 0)
            [VolumeAPI]::keybd_event([VolumeAPI]::VK_MEDIA_PREV_TRACK, 0, 2, 0)
        }
    }
    Write-Host "Media: $key"
}

# Simple media detection - no complex regex
function Get-PlayingMedia {
    # Spotify
    try {
        $spotify = Get-Process "Spotify" -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowTitle.Length -gt 10 }
        if ($spotify) {
            $title = $spotify[0].MainWindowTitle
            if ($title -and $title -ne "Spotify") {
                # Simple split on dash
                $parts = $title -split " - "
                if ($parts.Count -ge 2) {
                    return @{
                        Artist = $parts[0].Trim()
                        Title = $parts[1].Trim()
                        App = "Spotify"
                        Found = $true
                    }
                }
            }
        }
    } catch { }
    
    # Chrome/Edge for YouTube
    $browsers = @("chrome", "msedge", "firefox")
    foreach ($browser in $browsers) {
        try {
            $processes = Get-Process $browser -ErrorAction SilentlyContinue
            foreach ($proc in $processes) {
                $title = $proc.MainWindowTitle
                if ($title -and $title.Length -gt 10) {
                    # Skip boring tabs
                    if ($title.StartsWith("New Tab") -or $title.StartsWith("Google") -or $title.StartsWith("Bing")) {
                        continue
                    }
                    
                    # Simple YouTube detection
                    if ($title.Contains("YouTube")) {
                        $parts = $title -split " - "
                        if ($parts.Count -ge 2) {
                            return @{
                                Artist = $parts[0].Trim()
                                Title = $parts[1].Trim()
                                App = "YouTube"
                                Found = $true
                            }
                        }
                    }
                    
                    # Generic browser music
                    $parts = $title -split " - "
                    if ($parts.Count -ge 2) {
                        return @{
                            Artist = $parts[0].Trim()
                            Title = $parts[1].Trim()
                            App = $browser
                            Found = $true
                        }
                    }
                }
            }
        } catch { }
    }
    
    return @{ Found = $false }
}

# CHANGE THIS TO YOUR ESP32 PORT!
$COMPort = "COM8"
$BaudRate = 9600

Write-Host "=== Simple Media Bridge ==="
Write-Host "Port: $COMPort | Baud: $BaudRate"

# Check available ports
$availablePorts = [System.IO.Ports.SerialPort]::GetPortNames()
Write-Host "Available ports: $($availablePorts -join ', ')"

if ($availablePorts -notcontains $COMPort) {
    Write-Host "ERROR: Port $COMPort not found!"
    Write-Host "Change the COMPort variable to one of: $($availablePorts -join ', ')"
    Read-Host "Press Enter to exit"
    exit
}

try {
    $port = New-Object System.IO.Ports.SerialPort($COMPort, $BaudRate)
    $port.ReadTimeout = 100
    $port.WriteTimeout = 1000
    $port.Open()
    Write-Host "Connected!"
    
    $lastSentData = ""
    $lastVolumeUpdate = Get-Date
    
    while ($true) {
        # Handle ESP32 commands
        while ($port.BytesToRead -gt 0) {
            try {
                $command = $port.ReadLine().Trim()
                if ($command) {
                    if ($command.StartsWith("VOLUME_SET:")) {
                        $vol = [int]$command.Substring(11)
                        if ($vol -ge 0 -and $vol -le 100) {
                            $now = Get-Date
                            if (($now - $lastVolumeUpdate).TotalMilliseconds -gt 50) {
                                Set-VolumeQuick -targetVolume $vol
                                $lastVolumeUpdate = $now
                            }
                        }
                    }
                    elseif ($command.StartsWith("CMD:")) {
                        Send-MediaKey -key $command.Substring(4)
                    }
                }
            } catch [System.TimeoutException] { 
                break
            } catch { }
        }
        
        # Get media info
        $media = Get-PlayingMedia
        
        if ($media.Found) {
            $artist = $media.Artist -replace '[^\w\s\-\.]', ''
            $title = $media.Title -replace '[^\w\s\-\.]', ''
            
            if ($artist.Length -gt 25) { $artist = $artist.Substring(0, 22) + "..." }
            if ($title.Length -gt 25) { $title = $title.Substring(0, 22) + "..." }
            
            $dataToSend = "$artist|$title|Playing"
        } else {
            $dataToSend = "No media playing"
        }
        
        # Send to ESP32
        if ($dataToSend -ne $lastSentData) {
            try {
                $port.WriteLine($dataToSend)
                Write-Host "-> $dataToSend"
                $lastSentData = $dataToSend
            } catch { }
        }
        
        Start-Sleep -Milliseconds 200
    }
}
catch {
    Write-Host "ERROR: $($_.Exception.Message)"
    Write-Host ""
    Write-Host "Try these fixes:"
    Write-Host "1. Run PowerShell as Administrator"
    Write-Host "2. Close Arduino IDE"
    Write-Host "3. Check COM port in Device Manager"
    Write-Host "4. Make sure ESP32 is connected"
    Read-Host "Press Enter to exit"
}
finally {
    if ($port -and $port.IsOpen) { $port.Close() }
}