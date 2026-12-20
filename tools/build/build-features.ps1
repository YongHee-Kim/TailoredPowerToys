<#
.SYNOPSIS
Build the runner plus only the PowerToys features you pick.

.DESCRIPTION
Features come from PowerToys.slnx: each folder under src\modules is a feature (each utility under
src\modules\MouseUtils is its own), and src\settings-ui is the "Settings" feature. Test and sample
projects are left out.

The script writes PowerToys.custom.slnx in the repository root, holding the runner, the selected
features and the projects they reference, then restores and builds it. It also writes
PowerToys.FeatureSelection.txt next to PowerToys.exe, so the runner skips the modules that were not
built instead of reporting them as load failures.

The .NET SDK from global.json is needed only when a selected project is a C# project.

.PARAMETER Features
Features to build, comma separated. Run with -List to see the names.

.PARAMETER List
List the features and whether each needs the .NET SDK, then exit.

.PARAMETER GenerateOnly
Write PowerToys.custom.slnx without building, for example to build it in Visual Studio.

.PARAMETER Platform
Target platform: x64 or arm64. Detected from the host when omitted.

.PARAMETER Configuration
Build configuration. Default: Debug.

.EXAMPLE
.\tools\build\build-features.ps1 -List

.EXAMPLE
.\tools\build\build-features.ps1 -Features AlwaysOnTop,CropAndLock

.EXAMPLE
.\tools\build\build-features.ps1 -Features FancyZones,Settings -Configuration Release

.NOTES
Any remaining arguments are forwarded to MSBuild.
Outputs from earlier builds are not removed, so a module built before stays loadable.
#>

# No positional binding, so MSBuild arguments such as /p:Name=Value all reach $ExtraArgs.
[CmdletBinding(PositionalBinding = $false)]
param (
    [string[]]$Features = @(),
    [switch]$List,
    [switch]$GenerateOnly,
    [string]$Platform = '',
    [string]$Configuration = 'Debug',
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$ExtraArgs
)

$ErrorActionPreference = 'Stop'

$repoRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$solutionPath = Join-Path $repoRoot 'PowerToys.slnx'
$customSolutionPath = Join-Path $repoRoot 'PowerToys.custom.slnx'

$displayNames = @{
    'alwaysontop'   = 'Always On Top'
    'awake'         = 'Awake'
    'cmdpal'        = 'Command Palette'
    'colorPicker'   = 'Color Picker'
    'launcher'      = 'PowerToys Run'
    'MeasureTool'   = 'Screen Ruler'
    'poweraccent'   = 'Quick Accent'
    'PowerOCR'      = 'Text Extractor'
    'previewpane'   = 'File Explorer add-ons'
    'Settings'      = 'Settings app and Quick Access'
}

function ConvertTo-ProjectKey {
    param ([string]$Path, [string]$BaseDirectory)

    $expanded = $Path -replace '\$\((RepoRoot|SolutionDir)\)', "$repoRoot\"
    $expanded = $expanded -replace '\$\(MSBuildThisFileDirectory\)', "$BaseDirectory\"
    if (-not [System.IO.Path]::IsPathRooted($expanded)) {
        $expanded = Join-Path $BaseDirectory $expanded
    }
    $full = [System.IO.Path]::GetFullPath($expanded)
    if (-not $full.StartsWith("$repoRoot\", [System.StringComparison]::OrdinalIgnoreCase)) {
        return $null
    }
    return $full.Substring($repoRoot.Length + 1).Replace('\', '/')
}

# ProjectReference items of a project, including the ones it gets from .props files in the repo.
function Get-ReferencedProjects {
    param ([string]$ProjectKey)

    $projectFile = Join-Path $repoRoot $ProjectKey
    $projectDirectory = Split-Path $projectFile -Parent
    $pending = [System.Collections.Generic.Queue[string]]::new()
    $pending.Enqueue($projectFile)
    $seen = @{}

    while ($pending.Count -gt 0) {
        $file = $pending.Dequeue()
        if ($seen.ContainsKey($file)) { continue }
        $seen[$file] = $true

        [xml]$xml = Get-Content -LiteralPath $file -Raw
        foreach ($node in $xml.SelectNodes("//*[local-name()='ProjectReference'][@Include]")) {
            $key = ConvertTo-ProjectKey $node.Include $projectDirectory
            if ($key) { $key }
        }
        foreach ($node in $xml.SelectNodes("//*[local-name()='Import'][@Project]")) {
            $key = ConvertTo-ProjectKey $node.Project (Split-Path $file -Parent)
            # Paths that still hold other MSBuild properties point outside the repo's own .props files.
            if ($key -and $key -notmatch '\$\(' -and (Test-Path -LiteralPath (Join-Path $repoRoot $key) -PathType Leaf)) {
                $pending.Enqueue((Join-Path $repoRoot $key))
            }
        }
    }
}

function Get-FeatureName {
    param ([string]$ProjectKey)

    if ($ProjectKey -match '^src/settings-ui/') { return 'Settings' }
    if ($ProjectKey -match '^src/modules/MouseUtils/([^/.]+)') { return $Matches[1] }
    if ($ProjectKey -match '^src/modules/([^/]+)/') { return $Matches[1] }
    return $null
}

function Test-IsTestOrSample {
    param ([string]$ProjectKey)

    $name = [System.IO.Path]::GetFileNameWithoutExtension($ProjectKey)
    return $name -match '(Tests?|TestHelper)$|UnitTests?|UITest|Fuzz' -or
        $ProjectKey -match '/(Tests|UITests)/|/ExtensionTemplate/|/SamplePagesExtension/|/ProcessMonitorExtension/'
}

[xml]$solution = Get-Content -LiteralPath $solutionPath -Raw

# Project key -> build-order dependencies declared in the solution.
$solutionProjects = @{}
foreach ($node in $solution.SelectNodes('//Project[@Path]')) {
    $solutionProjects[$node.Path] = @($node.SelectNodes('BuildDependency') | ForEach-Object { $_.Project })
}

$featureProjects = @{}
foreach ($key in $solutionProjects.Keys) {
    $feature = Get-FeatureName $key
    if ($feature -and -not (Test-IsTestOrSample $key)) {
        if (-not $featureProjects.ContainsKey($feature)) { $featureProjects[$feature] = @() }
        $featureProjects[$feature] += $key
    }
}

function Get-ProjectClosure {
    param ([string[]]$Roots)

    $closure = @{}
    $pending = [System.Collections.Generic.Queue[string]]::new()
    foreach ($root in $Roots) { $pending.Enqueue($root) }

    while ($pending.Count -gt 0) {
        $key = $pending.Dequeue()
        if ($closure.ContainsKey($key)) { continue }
        if (-not (Test-Path -LiteralPath (Join-Path $repoRoot $key) -PathType Leaf)) {
            throw "Referenced project not found: $key"
        }
        $closure[$key] = $true

        $dependencies = @(Get-ReferencedProjects $key)
        if ($solutionProjects.ContainsKey($key)) {
            $declared = $solutionProjects[$key]
            # The solution makes the runner wait for many modules. Those are features, not requirements.
            if ($key -eq 'src/runner/runner.vcxproj') {
                $declared = @($declared | Where-Object { $_ -notlike 'src/modules/*' })
            }
            $dependencies += $declared
        }
        foreach ($dependency in $dependencies) { $pending.Enqueue($dependency) }
    }

    return @($closure.Keys)
}

function Test-NeedsDotnet {
    param ([string[]]$Projects)

    return @($Projects | Where-Object { $_ -like '*.csproj' }).Count -gt 0
}

if ($List) {
    $featureProjects.Keys | Sort-Object | ForEach-Object {
        [pscustomobject]@{
            Feature     = $_
            Description = $displayNames[$_]
            'Needs .NET' = if (Test-NeedsDotnet (Get-ProjectClosure $featureProjects[$_])) { 'yes' } else { '' }
        }
    } | Format-Table -AutoSize
    exit 0
}

# "powershell -File" passes "a,b" as one string.
$requested = @($Features | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })
if ($requested.Count -eq 0) {
    Write-Host 'Nothing selected. Use -Features <name>[,<name>...], or -List to see the names.'
    exit 1
}

$unknown = @($requested | Where-Object { -not $featureProjects.ContainsKey($_) })
if ($unknown.Count -gt 0) {
    Write-Host "Unknown feature(s): $($unknown -join ', '). Use -List to see the names."
    exit 1
}

# The runner and what it depends on are always built.
$roots = @('src/runner/runner.vcxproj')
foreach ($feature in $requested) { $roots += $featureProjects[$feature] }
$projects = Get-ProjectClosure $roots

if ((Test-NeedsDotnet $projects) -and -not $GenerateOnly) {
    $sdkVersion = (Get-Content -LiteralPath (Join-Path $repoRoot 'global.json') -Raw | ConvertFrom-Json).sdk.version
    $installed = @()
    if (Get-Command dotnet -ErrorAction SilentlyContinue) {
        $installed = @(& dotnet --list-sdks | ForEach-Object { ($_ -split ' ')[0] })
    }
    if ($installed -notcontains $sdkVersion) {
        $managed = @($requested | Where-Object { Test-NeedsDotnet (Get-ProjectClosure $featureProjects[$_]) })
        Write-Host ".NET SDK $sdkVersion (from global.json) is not installed, and these features need it: $($managed -join ', ')."
        exit 1
    }
}

# Keep the parts of PowerToys.slnx that belong to the selected projects.
$selected = @{}
foreach ($key in $projects) { $selected[$key] = $true }

foreach ($node in @($solution.SelectNodes('//Project[@Path]'))) {
    if (-not $selected.ContainsKey($node.Path)) {
        [void]$node.ParentNode.RemoveChild($node)
    }
}
foreach ($node in @($solution.SelectNodes('//BuildDependency'))) {
    if (-not $selected.ContainsKey($node.Project)) {
        [void]$node.ParentNode.RemoveChild($node)
    }
}
foreach ($node in @($solution.SelectNodes('//File'))) {
    [void]$node.ParentNode.RemoveChild($node)
}
foreach ($node in @($solution.SelectNodes('//Folder'))) {
    if (-not $node.SelectSingleNode('Project')) {
        [void]$node.ParentNode.RemoveChild($node)
    }
}
$solution.Save($customSolutionPath)
Write-Host "[FEATURES] $($requested -join ', '): $($projects.Count) projects in $customSolutionPath"

if (-not $Platform) {
    . "$PSScriptRoot\build-common.ps1"
    $Platform = Get-DefaultPlatform
}

$outputDirectory = Join-Path $repoRoot "$Platform\$Configuration"
New-Item -ItemType Directory -Path $outputDirectory -Force | Out-Null
Set-Content -LiteralPath (Join-Path $outputDirectory 'PowerToys.FeatureSelection.txt') -Value ($requested -join [Environment]::NewLine)

if ($GenerateOnly) { exit 0 }

Set-Variable -Name RepoRoot -Value $repoRoot -Scope Script -Force
. "$PSScriptRoot\build-common.ps1"
# The helpers report failures with Write-Error and then exit with MSBuild's code.
$ErrorActionPreference = 'Continue'
if (-not (Ensure-VsDevEnvironment)) { exit 1 }

RestoreThenBuild $customSolutionPath ($ExtraArgs -join ' ') $Platform $Configuration

Write-Host "[FEATURES] Built into $outputDirectory"
