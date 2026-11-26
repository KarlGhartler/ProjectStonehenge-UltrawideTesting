# Print Project Stonehenge telemetry packets (docs/port/telemetry.md). Only listens.
# Usage: powershell -ExecutionPolicy Bypass -File tools\telemetry_listen.ps1 [-Port 20404]
param([int]$Port = 20404)
$udp = New-Object System.Net.Sockets.UdpClient($Port)
$ep = New-Object System.Net.IPEndPoint([System.Net.IPAddress]::Any, 0)
Write-Host "listening on UDP $Port ... (Ctrl+C stops)"
$prev = $null; $last = [DateTime]::MinValue
try {
  while ($true) {
    $bytes = $udp.Receive([ref]$ep)
    $d = [System.Text.Encoding]::UTF8.GetString($bytes) | ConvertFrom-Json
    if ($prev) {
      $ev = @()
      foreach ($k in 'Missiles','Bombs','Specials','Hits') { if ($d.$k -ne $prev.$k) { $ev += $k.ToUpper() } }
      if ($d.Hits -ne $prev.Hits) { $ev += "dmg=$($d.HitDamage) flags=$($d.HitFlags) DamagePct=$([math]::Round($d.DamagePct))" }
      foreach ($k in 'GunFiring','StallWarning','AfterburnerOn','MissileAlert','WingMoving') { if ($d.$k -ne $prev.$k) { $ev += "$k=$($d.$k)" } }
      if ($ev.Count) { Write-Host ("  [{0}] {1}" -f $d.Tick, ($ev -join '  ')) -ForegroundColor Yellow }
    }
    if (-not $prev -or $d.AircraftId -ne $prev.AircraftId) { Write-Host ("aircraft {0} {1} -> SimShaker {2}" -f $d.AircraftId, $d.AircraftName, $d.DcsName) -ForegroundColor Cyan }
    if (([DateTime]::Now - $last).TotalMilliseconds -gt 250) {
      $last = [DateTime]::Now
      Write-Host ("seq {0} run={1} ctl={2} spd {3:N0} km/h alt {4:N0} m thr {5:N2} ab {6:N2} G {7:N1} stall {8:N2} dmg {9:N0}% ammo {10} msl {11} sp {12}" -f `
        $d.Seq,$d.Running,$d.InControl,$d.SpeedKmh,$d.AltitudeM,$d.Throttle,$d.Afterburner,$d.GLoad,$d.Stall,$d.DamagePct,$d.GunAmmo,$d.MissilesLeft,$d.SpecialsLeft)
    }
    $prev = $d
  }
} finally { $udp.Close() }
