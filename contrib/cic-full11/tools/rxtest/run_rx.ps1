param([string]$elf, [string]$seeds = '1', [string]$modes = '000,100,110,111,010,101', [int]$msgs = 40, [int]$maxlen = 60000, [int]$corrupt = 0)
$p = New-Object System.CodeDom.Compiler.CompilerParameters; $p.CompilerOptions = '/optimize+'; $p.GenerateInMemory = $true
$null = $p.ReferencedAssemblies.Add('System.dll'); $null = $p.ReferencedAssemblies.Add('System.Core.dll')
Add-Type -TypeDefinition ([IO.File]::ReadAllText("$PSScriptRoot\rxemu.cs")) -CompilerParameters $p
foreach ($s in $seeds.Split(',')) { foreach ($m in $modes.Split(',')) {
    [Rx]::Run($elf, [uint32]$s, [int]$m.Substring(0, 1), [int]$m.Substring(1, 1), [int]$m.Substring(2, 1), $msgs, $maxlen, $corrupt) } }
