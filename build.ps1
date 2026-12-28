<#
.SYNOPSIS
Build alang with the x64 or x86 MSVC tools from Visual Studio 2022.

.EXAMPLE
.\build.ps1 -Target test-compiler

.EXAMPLE
.\build.ps1 -Target all-tests -Architecture x86

.EXAMPLE
.\build.ps1 -Target current -SourceFile .\src\alang\thread.cpp
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet(
        "current",
        "library",
        "alang",
        "alang-release",
        "library-release",
        "test-value",
        "test-vm",
        "test-token",
        "test-parser",
        "test-compiler",
        "test-embed",
        "test-cli",
        "benchmark-fibonacci",
        "benchmark-fibonacci-immediates",
        "benchmark-integer-loop",
        "benchmark-value-payload",
        "all-tests"
    )]
    [string]$Target,

    [string]$SourceFile,

    [ValidateSet("x64", "x86")]
    [string]$Architecture = "x64",

    [ValidateSet("Default", "MT", "MTd", "MD", "MDd")]
    [string]$RuntimeLibrary = "Default"
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version Latest

$projectRoot = $PSScriptRoot
$sourceRoot = Join-Path $projectRoot "src"
$buildRoot = Join-Path $projectRoot "build"
if ($Architecture -eq "x86") {
    $buildRoot = Join-Path $buildRoot "x86"
}
if ($RuntimeLibrary -ne "Default") {
    $buildRoot = Join-Path $buildRoot $RuntimeLibrary
}
$librarySources = @(
    "alang\token.cpp",
    "alang\parser.cpp",
    "alang\compiler.cpp",
    "alang\bytecode.cpp",
    "alang\bytecode_file.cpp",
    "alang\compiled_unit.cpp",
    "alang\debug.cpp",
    "alang\value.cpp",
    "alang\value_map.cpp",
    "alang\gc.cpp",
    "alang\native.cpp",
    "alang\object.cpp",
    "alang\type.cpp",
    "alang\error.cpp",
    "alang\thread.cpp",
    "alang\stack.cpp",
    "alang\vm.cpp",
    "alang\string.cpp",
    "alang\loader.cpp",
    "alang\embed.cpp",
    "stdlib\array.cpp",
    "stdlib\bytes.cpp",
    "stdlib\io.cpp",
    "stdlib\math.cpp",
    "stdlib\os.cpp",
    "stdlib\range.cpp",
    "stdlib\time.cpp",
    "stdlib\stdlib.cpp"
)
$libraryObjects = $librarySources | ForEach-Object {
    [System.IO.Path]::ChangeExtension([System.IO.Path]::GetFileName($_), ".obj")
}
$builtTargets = @{}

function Enter-Vs2022Environment {
    if ((Get-Command "cl.exe" -ErrorAction SilentlyContinue) -and $env:VSCMD_ARG_TGT_ARCH -eq $Architecture) {
        return
    }

    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) {
        throw "vswhere.exe was not found. Install Visual Studio Installer and the C++ desktop workload."
    }

    [string]$installationPath = & $vswhere `
        -latest `
        -version "[17.0,18.0)" `
        -products "*" `
        -requires "Microsoft.VisualStudio.Component.VC.Tools.x86.x64" `
        -property installationPath
    if ($LASTEXITCODE -ne 0 -or [string]::IsNullOrWhiteSpace($installationPath)) {
        throw "Visual Studio 2022 with the MSVC x64/x86 tools was not found."
    }

    $devShell = Join-Path $installationPath.Trim() "Common7\Tools\Launch-VsDevShell.ps1"
    if (-not (Test-Path -LiteralPath $devShell -PathType Leaf)) {
        throw "Visual Studio Developer PowerShell was not found at '$devShell'."
    }

    $targetArch = if ($Architecture -eq "x64") { "amd64" } else { "x86" }
    . $devShell `
        -VsInstallationPath $installationPath.Trim() `
        -Arch $targetArch `
        -HostArch amd64 `
        -SkipAutomaticLocation
    if (-not (Get-Command "cl.exe" -ErrorAction SilentlyContinue)) {
        throw "Visual Studio Developer PowerShell did not add cl.exe to PATH."
    }
    if ($env:VSCMD_ARG_TGT_ARCH -ne $Architecture) {
        throw "Visual Studio Developer PowerShell did not select the requested '$Architecture' target."
    }
}

function Invoke-Native {
    param(
        [Parameter(Mandatory = $true)]
        [string]$FilePath,

        [Parameter(Mandatory = $true)]
        [string[]]$ArgumentList
    )

    & $FilePath @ArgumentList
    if ($LASTEXITCODE -ne 0) {
        throw "$FilePath failed with exit code $LASTEXITCODE."
    }
}

function Get-CommonCompilerArguments {
    param([switch]$Release)

    $arguments = @(
        "/nologo",
        "/std:c++17",
        "/EHsc",
        "/utf-8",
        "/W4",
        "/D_CRT_SECURE_NO_WARNINGS",
        "/I$sourceRoot"
    )
    if ($RuntimeLibrary -ne "Default") {
        $arguments += "/$RuntimeLibrary"
    }
    if ($Release) {
        $arguments += @("/O2", "/DNDEBUG")
    } else {
        $arguments += @("/Zi", "/Od")
    }
    return $arguments
}

function Build-Library {
    param([switch]$Release)

    $key = if ($Release) { "library-release" } else { "library" }
    if ($builtTargets.ContainsKey($key)) {
        return
    }

    $arguments = @(Get-CommonCompilerArguments -Release:$Release)
    $arguments += "/c"
    $arguments += @($librarySources | ForEach-Object { Join-Path $sourceRoot $_ })
    Invoke-Native "cl.exe" $arguments

    $libraryName = if ($Release) { "alang_release.lib" } else { "alang.lib" }
    $arguments = @("/nologo", "/OUT:$libraryName") + $libraryObjects
    Invoke-Native "lib.exe" $arguments
    $builtTargets[$key] = $true
}

function Build-Alang {
    param([switch]$Release)

    $key = if ($Release) { "alang-release" } else { "alang" }
    if ($builtTargets.ContainsKey($key)) {
        return
    }

    Build-Library -Release:$Release
    $arguments = @(Get-CommonCompilerArguments -Release:$Release)
    $executable = if ($Release) { "alang_release.exe" } else { "alang.exe" }
    $library = if ($Release) { "alang_release.lib" } else { "alang.lib" }
    $arguments += @(
        "/Fd$($key.Replace('-', '_')).pdb",
        "/Fe$executable",
        (Join-Path $sourceRoot "al\main.cpp"),
        (Join-Path $sourceRoot "al\repl.cpp"),
        $library
    )
    Invoke-Native "cl.exe" $arguments
    $builtTargets[$key] = $true
}

function Build-Test {
    param([Parameter(Mandatory = $true)][string]$Name)

    if ($Name -eq "cli") {
        Build-Alang
    } else {
        Build-Library
    }

    $arguments = @(Get-CommonCompilerArguments)
    $arguments += @(
        "/Fdtest_$Name.pdb",
        "/Fetest_$Name.exe",
        (Join-Path $projectRoot "tests\test_$Name.cpp")
    )
    if ($Name -eq "compiler") {
        $arguments += (Join-Path $projectRoot "tests\test_aux.cpp")
    }
    if ($Name -eq "cli") {
        $arguments += (Join-Path $projectRoot "tests\subprocess.cpp")
    } else {
        $arguments += "alang.lib"
    }
    Invoke-Native "cl.exe" $arguments
}

function Build-BenchmarkFibonacci {
    Build-Library -Release
    $arguments = @(Get-CommonCompilerArguments -Release)
    $arguments += @(
        "/Febenchmark_fibonacci.exe",
        (Join-Path $projectRoot "benchmarks\benchmark_fibonacci.cpp"),
        "alang_release.lib"
    )
    Invoke-Native "cl.exe" $arguments
}

function Build-BenchmarkFibonacciImmediates {
    Build-Library -Release
    $arguments = @(Get-CommonCompilerArguments -Release)
    $arguments += @(
        "/Febenchmark_fibonacci_immediates.exe",
        (Join-Path $projectRoot "benchmarks\benchmark_fibonacci_immediates.cpp"),
        "alang_release.lib"
    )
    Invoke-Native "cl.exe" $arguments
}

function Build-BenchmarkIntegerLoop {
    Build-Library -Release
    $arguments = @(Get-CommonCompilerArguments -Release)
    $arguments += @(
        "/Febenchmark_integer_loop.exe",
        (Join-Path $projectRoot "benchmarks\benchmark_integer_loop.cpp"),
        "alang_release.lib"
    )
    Invoke-Native "cl.exe" $arguments
}

function Build-BenchmarkValuePayload {
    $arguments = @(Get-CommonCompilerArguments -Release)
    $arguments += @(
        "/Febenchmark_value_payload.exe",
        (Join-Path $projectRoot "benchmarks\benchmark_value_payload.cpp")
    )
    Invoke-Native "cl.exe" $arguments
}

Enter-Vs2022Environment
New-Item -ItemType Directory -Force -Path $buildRoot | Out-Null

Push-Location $buildRoot
try {
    switch ($Target) {
        "current" {
            if ([string]::IsNullOrWhiteSpace($SourceFile)) {
                throw "-SourceFile is required for the 'current' target."
            }
            if (-not [System.IO.Path]::IsPathRooted($SourceFile)) {
                $SourceFile = Join-Path $projectRoot $SourceFile
            }
            $arguments = @(Get-CommonCompilerArguments)
            $arguments += @("/c", [System.IO.Path]::GetFullPath($SourceFile))
            Invoke-Native "cl.exe" $arguments
        }
        "library" { Build-Library }
        "alang" { Build-Alang }
        "alang-release" { Build-Alang -Release }
        "library-release" { Build-Library -Release }
        "test-value" { Build-Test "value" }
        "test-vm" { Build-Test "vm" }
        "test-token" { Build-Test "token" }
        "test-parser" { Build-Test "parser" }
        "test-compiler" { Build-Test "compiler" }
        "test-embed" { Build-Test "embed" }
        "test-cli" { Build-Test "cli" }
        "benchmark-fibonacci" { Build-BenchmarkFibonacci }
        "benchmark-fibonacci-immediates" { Build-BenchmarkFibonacciImmediates }
        "benchmark-integer-loop" { Build-BenchmarkIntegerLoop }
        "benchmark-value-payload" { Build-BenchmarkValuePayload }
        "all-tests" {
            Build-Test "value"
            Build-Test "vm"
            Build-Test "token"
            Build-Test "parser"
            Build-Test "compiler"
            Build-Test "embed"
            Build-Test "cli"
        }
    }
} finally {
    Pop-Location
}
