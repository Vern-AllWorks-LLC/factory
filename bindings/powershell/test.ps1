# Usage: $env:FACTORY = 'path/to/factory'; ./bindings/powershell/test.ps1
# Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
$ErrorActionPreference = 'Stop'
$root = Split-Path (Split-Path $PSScriptRoot)
Import-Module (Join-Path $PSScriptRoot 'Factory/Factory.psd1') -Force
function Expect($What, $Got, $Want) { if ("$Got" -cne "$Want") { Write-Output "FAIL powershell ${What}: $Got, wanted $Want"; exit 1 } }
$smile = [char]::ConvertFromUtf32(0x1F642)

$shop = Start-FactoryProgram "$root/tests/embed/shop.fact" -HostFunction @{
    price = { param($a) if ($a.sku -eq 'bolt') { 25 } else { throw "no such item ""$smile""" } }
}
Expect 'result' (Invoke-FactoryFunction $shop divide @{ a = 7; b = 2 }) 3
try { Invoke-FactoryFunction $shop divide @{ a = 7; b = 0 }; Expect 'fault' 'passed' 'thrown' } catch { Expect 'fault' ($_.FullyQualifiedErrorId -split ',')[0] 'requires_failed' }
Expect 'host' (Invoke-FactoryFunction $shop total @{ lines = @(@{ sku = 'bolt'; count = 4 }) }).Ok 100
Expect 'host error' (Invoke-FactoryFunction $shop total @{ lines = @(@{ sku = 'x'; count = 4 }) }).Err "no such item ""$smile"""
Expect 'a list of one' (Invoke-FactoryFunction $shop total_at_once @{ lines = @(@{ sku = 'bolt'; count = 1 }) }).Count 1
$answer = Invoke-FactoryFunction $shop greet @{ name = $smile } -Answer
Expect 'text' $answer.result "HELLO $smile!"
Expect 'output' $answer.stdout "greeting $smile`n"
$text = (Invoke-FactoryFunction $shop read @{ path = 'money.fact' } -Option @{ allow_read = "$root/tests/embed" }).Ok
Expect 'options' $text.Contains('shout') $true
Expect 'schema' (@($shop.Schema | Where-Object { $_.name -eq 'divide' }).Count) 1
Stop-FactoryProgram $shop
try { Start-FactoryProgram "$root/tests/embed/api_test.c" | Out-Null; Expect 'errors' 'passed' 'thrown' } catch { Expect 'errors' $_.Exception.Message.StartsWith('the program has errors') $true }
Write-Output 'powershell: all passed'
