param([string]$a,[string]$b,[string[]]$files,[int[]]$modes=@(0),[int[]]$corrupt=@(0))
$p = New-Object System.CodeDom.Compiler.CompilerParameters; $p.CompilerOptions = '/optimize+'; $p.GenerateInMemory = $true; $null=$p.ReferencedAssemblies.Add('System.dll'); $null=$p.ReferencedAssemblies.Add('System.Core.dll')
Add-Type -TypeDefinition ([IO.File]::ReadAllText("$PSScriptRoot\decemu.cs")) -CompilerParameters $p
foreach($f in $files){foreach($m in $modes){foreach($c in $corrupt){ [Dec]::Run($a,$b,$f,$m,$c,$false) }}}
"TOTAL pictures $([Dec]::frames), refused NALs $([Dec]::errors), DIFFERENT $([Dec]::bad), instructions $([Dec]::steps[0]) -> $([Dec]::steps[1])"
