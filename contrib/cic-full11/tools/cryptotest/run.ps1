# powershell -File run.ps1 <part> <parts> [elf]
param([int]$part, [int]$parts, [string]$elf = "$PSScriptRoot\test.elf")
$p = New-Object System.CodeDom.Compiler.CompilerParameters; $p.CompilerOptions = '/optimize+'; $p.GenerateInMemory = $true; $p.ReferencedAssemblies.Add('System.dll') | Out-Null; $p.ReferencedAssemblies.Add('System.Core.dll') | Out-Null
Add-Type -TypeDefinition ([IO.File]::ReadAllText("$PSScriptRoot\sh4emu.cs")) -CompilerParameters $p
$null = [Test]::Main1($elf, "$PSScriptRoot\syms.txt", $part, $parts)