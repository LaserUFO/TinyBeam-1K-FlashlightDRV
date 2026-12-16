param(
    [string]$Source = "src\main.c"
)

$ErrorActionPreference = "Stop"

$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$GccBin = Join-Path $Root "tools\avr-gcc-16.1.0-x64-windows\bin"
$BuildDir = Join-Path $Root "build"
$Src = if ([System.IO.Path]::IsPathRooted($Source)) { $Source } else { Join-Path $Root $Source }
if (-not (Test-Path -LiteralPath $Src)) { throw "Source file not found: $Src" }

New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null

$BaseName = [System.IO.Path]::GetFileNameWithoutExtension($Src)
$OutBase = if ($BaseName -eq "main") { "firmware" } else { $BaseName }

$RelElf = "build\$OutBase.elf"
$Elf = Join-Path $BuildDir "$OutBase.elf"
$Hex = Join-Path $BuildDir "$OutBase.hex"
$Lss = Join-Path $BuildDir "$OutBase.lss"

$CFlags = @(
    "-mmcu=attiny13a",
    "-Os",
    "-std=gnu11",
    "-Wall",
    "-Wextra",
    "-ffunction-sections",
    "-fdata-sections",
    "-fshort-enums",
    "-flto",
    "-nostartfiles",
    "-Wl,--gc-sections"
)

Push-Location $Root
try {
    Write-Host "Compiling $Source..."
    & (Join-Path $GccBin "avr-gcc.exe") @CFlags $Src -o $RelElf
    if ($LASTEXITCODE -ne 0) { throw "avr-gcc failed" }

    & (Join-Path $GccBin "avr-objcopy.exe") -O ihex -R .eeprom $RelElf $Hex
    if ($LASTEXITCODE -ne 0) { throw "avr-objcopy failed" }

    & (Join-Path $GccBin "avr-objdump.exe") -h -S $RelElf | Out-File -FilePath $Lss -Encoding utf8

    Write-Host "=== SIZE REPORT (ATtiny13A limit: 1024 B Flash, 64 B SRAM) ==="
    & (Join-Path $GccBin "avr-size.exe") $RelElf
} finally {
    Pop-Location
}
