param(
    [string]$Executable = (
        Join-Path $PSScriptRoot "..\build\bin\Release\WallpaperController.exe"
    )
)

$ErrorActionPreference = "Stop"
$executablePath = (Resolve-Path -LiteralPath $Executable).Path
$vswhere = Join-Path ${env:ProgramFiles(x86)} `
    "Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path -LiteralPath $vswhere)) {
    throw "vswhere.exe was not found."
}

$installation = & $vswhere -latest -products * `
    -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
    -property installationPath
if (-not $installation) {
    throw "Visual Studio C++ tools were not found."
}

$dumpbin = Get-ChildItem `
    -Path (Join-Path $installation "VC\Tools\MSVC") `
    -Filter dumpbin.exe -Recurse |
    Where-Object { $_.FullName -like "*\Hostx64\x64\dumpbin.exe" } |
    Select-Object -First 1
if ($null -eq $dumpbin) {
    throw "dumpbin.exe was not found."
}

$imports = (& $dumpbin.FullName /imports $executablePath) -join "`n"
$unsupportedImports = @(
    "GetDpiForWindow",
    "GetDpiForSystem",
    "AdjustWindowRectExForDpi",
    "SetProcessDpiAwarenessContext",
    "GetSystemTimePreciseAsFileTime",
    "SetThreadDescription",
    "GetThreadDescription",
    "GetThreadInformation",
    "GetCurrentThreadStackLimits",
    "WaitOnAddress",
    "WakeByAddressAll",
    "WakeByAddressSingle",
    "InitializeSynchronizationBarrier",
    "EnterSynchronizationBarrier",
    "DeleteSynchronizationBarrier",
    "SetDefaultDllDirectories",
    "AddDllDirectory",
    "RemoveDllDirectory",
    "GetTempPath2W",
    "CreateFile2"
)

foreach ($name in $unsupportedImports) {
    if ($imports -match "\b$([regex]::Escape($name))\b") {
        throw "Unsupported static import remains: $name"
    }
}

$headers = (& $dumpbin.FullName /headers $executablePath) -join "`n"
if ($headers -notmatch "6\.01\s+subsystem version") {
    throw "The PE subsystem version is not Windows 7 (6.01)."
}

Write-Host "Windows 7 compatibility checks passed: $executablePath"
