$ErrorActionPreference = 'Stop'

$vsRoot = 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools'
$vcRoot = Join-Path $vsRoot 'VC'
$vcToolsRoot = Join-Path $vcRoot 'Tools\MSVC'
$vcTools = Get-ChildItem -LiteralPath $vcToolsRoot -Directory | Sort-Object Name -Descending | Select-Object -First 1
if (-not $vcTools) { throw "MSVC toolset was not found under $vcToolsRoot" }

$sdkRoot = 'C:\Program Files (x86)\Windows Kits\10'
$sdkIncludeRoot = Join-Path $sdkRoot 'Include'
$sdkVersionDirectory = Get-ChildItem -LiteralPath $sdkIncludeRoot -Directory | Sort-Object Name -Descending | Where-Object {
    (Test-Path (Join-Path $_.FullName 'ucrt')) -and (Test-Path (Join-Path $_.FullName 'um'))
} | Select-Object -First 1
if (-not $sdkVersionDirectory) { throw "Windows SDK was not found under $sdkIncludeRoot" }
$sdkVersion = $sdkVersionDirectory.Name

$vcToolsPath = $vcTools.FullName
$sdkVersionRoot = Join-Path $sdkRoot $sdkVersion
$cmakeBin = Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin'
$compilerBin = Join-Path $vcToolsPath 'bin\Hostx64\x64'
$sdkBin = Join-Path $sdkRoot "bin\$sdkVersion\x64"

$machinePath = [Environment]::GetEnvironmentVariable('Path', 'Machine')
$pathParts = @($machinePath -split ';' | Where-Object { $_ })
foreach ($entry in @($compilerBin, $cmakeBin, $sdkBin)) {
    if ($pathParts -notcontains $entry) { $pathParts += $entry }
}
[Environment]::SetEnvironmentVariable('Path', ($pathParts -join ';'), 'Machine')

$include = @(
    (Join-Path $vcToolsPath 'include'),
    (Join-Path $sdkVersionRoot 'ucrt'),
    (Join-Path $sdkVersionRoot 'shared'),
    (Join-Path $sdkVersionRoot 'um'),
    (Join-Path $sdkVersionRoot 'winrt')
) -join ';'
$lib = @(
    (Join-Path $vcToolsPath 'lib\x64'),
    (Join-Path $sdkVersionRoot 'ucrt\x64'),
    (Join-Path $sdkVersionRoot 'um\x64')
) -join ';'
$libPath = @(
    (Join-Path $vcToolsPath 'lib\x64'),
    (Join-Path $sdkVersionRoot 'References\CommonConfiguration\Neutral')
) -join ';'

$machineVariables = [ordered]@{
    'VSINSTALLDIR' = "$vsRoot\"
    'VCINSTALLDIR' = "$vcRoot\"
    'VCToolsInstallDir' = "$vcToolsPath\"
    'VCToolsVersion' = $vcTools.Name
    'WindowsSdkDir' = "$sdkRoot\"
    'WindowsSDKVersion' = "$sdkVersion\"
    'UCRTVersion' = "$sdkVersion\"
    'INCLUDE' = $include
    'LIB' = $lib
    'LIBPATH' = $libPath
    'CC' = 'cl.exe'
    'CXX' = 'cl.exe'
}
foreach ($item in $machineVariables.GetEnumerator()) {
    [Environment]::SetEnvironmentVariable($item.Key, $item.Value, 'Machine')
}

Write-Output "Machine C++ environment configured."
Write-Output "MSVC: $vcToolsPath"
Write-Output "Windows SDK: $sdkVersion"
Write-Output "CMake: $cmakeBin"
