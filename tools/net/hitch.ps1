# Freezes the game now and then, like a PC hitching: suspends gamemd-spawn for -Len seconds, on
# average every -Every seconds, until the game exits (or -Duration seconds pass).
param([double]$Every = 25, [double]$Len = 3, [double]$Duration = 1500, [int]$Seed = 1)

Add-Type -Namespace Net -Name Proc -MemberDefinition @'
[DllImport("ntdll.dll")] public static extern int NtSuspendProcess(System.IntPtr h);
[DllImport("ntdll.dll")] public static extern int NtResumeProcess(System.IntPtr h);
'@
$rng = New-Object System.Random $Seed
$start = Get-Date
$game = $null
while (-not $game -and ((Get-Date) - $start).TotalSeconds -lt 120) { Start-Sleep -Milliseconds 500; $game = Get-Process gamemd-spawn -ErrorAction SilentlyContinue | Select-Object -First 1 }
if (-not $game) { "no game"; exit 1 }
Start-Sleep 20  # let it load in
while (-not $game.HasExited -and ((Get-Date) - $start).TotalSeconds -lt $Duration) {
	$wait = -[Math]::Log(1 - $rng.NextDouble()) * $Every
	Start-Sleep -Milliseconds ([int]($wait * 1000))
	if ($game.HasExited) { break }
	"{0:HH:mm:ss.fff} freeze {1:N1} s" -f (Get-Date), $Len
	[void][Net.Proc]::NtSuspendProcess($game.Handle)
	Start-Sleep -Milliseconds ([int]($Len * 1000))
	[void][Net.Proc]::NtResumeProcess($game.Handle)
}
"done"
