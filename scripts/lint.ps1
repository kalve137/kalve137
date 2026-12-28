# SPDX-FileCopyrightText: 2026 Danius Kalvaitis
# SPDX-License-Identifier: GPL-3.0-or-later

#Requires -Version 7
param(
    [switch]$Fix,
    [string[]]$Files,
    [string]$Preset = 'windows-debug',
    [int]$Jobs = [Environment]::ProcessorCount
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'llvm.ps1')

$clangTidy = Find-LlvmTool 'clang-tidy'
$buildDir = Join-Path $repoRoot "build\$Preset"
$database = Join-Path $buildDir 'compile_commands.json'
if (-not (Test-Path $database)) {
    throw "No compile_commands.json in $buildDir. Configure first: cmake --preset $Preset"
}

$commands = (Get-Content $database -Raw | ConvertFrom-Json).file | ForEach-Object { [IO.Path]::GetFullPath($_) }
$wanted = Get-CppSources $Files 'src', 'tests' | Sort-Object -Unique
$elsewhere = @()
if (-not $Files) {
    $wanted = $wanted | Where-Object { $_ -like '*.cpp' }
    $elsewhere = @($wanted | Where-Object { $_ -match '_(linux|mac|posix)\.cpp$' -and $_ -notin $commands })
}
$units = @($wanted | Where-Object { $_ -in $commands })
$failures = [ordered]@{}
foreach ($file in $wanted | Where-Object { $_ -notin $commands -and $_ -notin $elsewhere }) {
    $failures[$file] = if ($file -like '*.h') {
        'A header has no compile command. Lint a source that includes it.'
    } else {
        "No compile command in $database. Configure again: cmake --preset $Preset"
    }
}

$throttle = if ($Fix) { 1 } else { $Jobs }
$fixArgs = if ($Fix) { @('--fix') } else { @() }
Write-Host "clang-tidy on $($units.Count) files, $throttle at a time"

$ignorePch = '--extra-arg=/Y-'
$results = $units | ForEach-Object -ThrottleLimit $throttle -Parallel {
    $lines = & $using:clangTidy -p $using:buildDir --quiet $using:ignorePch @using:fixArgs $_ 2>&1 | ForEach-Object { "$_" }
    [pscustomobject]@{ File = $_; ExitCode = $LASTEXITCODE; Lines = @($lines) }
}

$diagnostics = [ordered]@{}
foreach ($result in $results) {
    $current = $null
    foreach ($line in $result.Lines) {
        if ($line -match '^\S.*:\d+:\d+: (warning|error):') {
            $current = $line
            if (-not $diagnostics.Contains($current)) {
                $diagnostics[$current] = [Collections.Generic.List[string]]::new()
            }
        } elseif ($current -and $line -notmatch '^\d+ warnings? generated|^Suppressed \d+ warnings|^Use -header-filter') {
            $diagnostics[$current].Add($line)
        }
    }
    $unchecked = -not $current -or $result.Lines -match '\[clang-diagnostic-error'
    if ($result.ExitCode -notin 0, 1 -or ($result.ExitCode -eq 1 -and $unchecked)) {
        $reason = if ($current) { 'See its errors above.' } else { $result.Lines -join "`n" }
        $failures[$result.File] = "clang-tidy exited with $($result.ExitCode). $reason"
    }
}

foreach ($key in $diagnostics.Keys) {
    Write-Host $key
    $diagnostics[$key] | Where-Object { $_ } | ForEach-Object { Write-Host $_ }
}
foreach ($file in $failures.Keys) {
    Write-Host "Not checked: $file`n$($failures[$file])"
}
foreach ($file in $elsewhere) {
    Write-Host "Not checked, built on another system: $file"
}
if ($diagnostics.Count -gt 0 -or $failures.Count -gt 0) {
    Write-Host "$($diagnostics.Count) findings, $($failures.Count) files not checked."
    exit 1
}
if ($elsewhere) {
    Write-Host "Nothing found in the $($units.Count) files checked."
    return
}
Write-Host 'No findings.'
