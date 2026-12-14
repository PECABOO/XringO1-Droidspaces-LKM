param(
    [Parameter(Mandatory = $true)][string]$DeviceSerial,
    [Parameter(Mandatory = $true)][string]$InitialBootId,
    [Parameter(Mandatory = $true)][string]$ArtifactDirectory,
    [int]$TimeoutSeconds = 180
)

$deadlineUtc = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
$newBootId = $null

while ([DateTime]::UtcNow -lt $deadlineUtc) {
    $bootOutput = & adb -s $DeviceSerial shell su -c 'cat /proc/sys/kernel/random/boot_id' 2>$null
    $adbExitCode = $LASTEXITCODE
    if ($adbExitCode -eq 0) {
        $currentBootId = ($bootOutput -join '').Trim()
        if ($currentBootId -and $currentBootId -ne $InitialBootId) {
            $newBootId = $currentBootId
            break
        }
    }
    Start-Sleep -Milliseconds 500
}

if (-not $newBootId) {
    Write-Output "No reboot detected; boot_id=$InitialBootId"
    exit 0
}

Write-Output "Reboot detected; old=$InitialBootId new=$newBootId"
$pstoreOutput = & adb -s $DeviceSerial shell su -c 'ls -1 /sys/fs/pstore' 2>$null
$pstoreExitCode = $LASTEXITCODE
if ($pstoreExitCode -ne 0) {
    Write-Output 'Unable to list pstore after reconnect.'
    exit 0
}

$pstoreNames = @($pstoreOutput | ForEach-Object { $_.Trim() } | Where-Object {
    $_ -match '^[A-Za-z0-9._-]+$'
})
if ($pstoreNames.Count -eq 0) {
    Write-Output 'Pstore is empty after reconnect.'
    exit 0
}

New-Item -ItemType Directory -Path $ArtifactDirectory -Force | Out-Null
foreach ($pstoreName in $pstoreNames) {
    $destinationPath = Join-Path $ArtifactDirectory "userns-$newBootId-$pstoreName"
    & adb -s $DeviceSerial pull "/sys/fs/pstore/$pstoreName" $destinationPath
    if ($LASTEXITCODE -eq 0) {
        Write-Output "Saved $destinationPath"
    }
}
