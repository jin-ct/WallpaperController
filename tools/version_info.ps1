param(
    [Parameter(Mandatory = $true)]
    [string]$Path
)

Add-Type -AssemblyName System.Drawing
$item = Get-Item -LiteralPath $Path
$version = $item.VersionInfo
[pscustomobject]@{
    FileVersion = $version.FileVersion
    ProductVersion = $version.ProductVersion
    CompanyName = $version.CompanyName
    FileDescription = $version.FileDescription
    ProductName = $version.ProductName
    LegalCopyright = $version.LegalCopyright
    IconPresent = $null -ne [System.Drawing.Icon]::ExtractAssociatedIcon($item.FullName)
} | Format-List
