function Open-QiewerWritableRegistryKey([string]$Path, [switch]$Create) {
    $provider = $null
    $drive = $null
    $nativePath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath(
        $Path, [ref]$provider, [ref]$drive)
    $hiveName, $subkey = $nativePath -split '\\', 2
    if ($provider.Name -ne 'Registry' -or [string]::IsNullOrWhiteSpace($subkey)) {
        throw "A registry subkey is required: $Path"
    }

    $hive = switch ($hiveName) {
        'HKEY_LOCAL_MACHINE' { [Microsoft.Win32.RegistryHive]::LocalMachine }
        'HKEY_CURRENT_USER' { [Microsoft.Win32.RegistryHive]::CurrentUser }
        'HKEY_CLASSES_ROOT' { [Microsoft.Win32.RegistryHive]::ClassesRoot }
        'HKEY_USERS' { [Microsoft.Win32.RegistryHive]::Users }
        'HKEY_CURRENT_CONFIG' { [Microsoft.Win32.RegistryHive]::CurrentConfig }
        default { throw "Unsupported registry hive: $Path" }
    }
    $base = [Microsoft.Win32.RegistryKey]::OpenBaseKey($hive,
        [Microsoft.Win32.RegistryView]::Default)
    try {
        # Get-Item returns a read-only handle. CreateSubKey also opens an
        # existing key without resetting its values or child keys.
        $key = if ($Create) { $base.CreateSubKey($subkey) } else { $base.OpenSubKey($subkey, $true) }
        if ($null -eq $key) { throw "Could not open writable registry key: $Path" }
        return $key
    } finally {
        $base.Close()
    }
}
