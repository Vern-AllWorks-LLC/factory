# Use Factory programs from PowerShell 5.1 or later. Needs `factory` on the
# PATH, or its path in $env:FACTORY.
# Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
Set-StrictMode -Version 3
$Utf8 = New-Object System.Text.UTF8Encoding $false

function ConvertTo-FactoryJson($Value) {
    if ($null -eq $Value) { return 'null' }
    # -InputObject keeps a list of one item a list.
    ConvertTo-Json -InputObject $Value -Depth 100 -Compress
}

function Send-FactoryLine($Program, [string[]] $Fields) {
    $bytes = $Utf8.GetBytes(($Fields -join "`t") + "`n")
    $Program.Input.Write($bytes, 0, $bytes.Length)
    $Program.Input.Flush()
}

<#
.SYNOPSIS
Start a Factory program.
.PARAMETER Path
The .fact file.
.PARAMETER HostFunction
The functions that the program declares as foreign, by name. Each gets an
object with the arguments. What it throws becomes an Err.
.EXAMPLE
$shop = Start-FactoryProgram shop.fact -HostFunction @{ price = { param($a) 25 } }
Invoke-FactoryFunction $shop total @{ lines = @(@{ sku = 'bolt'; count = 4 }) }
Stop-FactoryProgram $shop
#>
function Start-FactoryProgram {
    [CmdletBinding()]
    param([Parameter(Mandatory, Position = 0)] [string] $Path, [hashtable] $HostFunction = @{})
    $full = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Path)
    if ($full.Contains('"')) { throw 'the path contains a quotation mark' }
    $info = New-Object System.Diagnostics.ProcessStartInfo
    $info.FileName = if ($env:FACTORY) { $env:FACTORY } else { (Get-Command factory -CommandType Application -ErrorAction Stop | Select-Object -First 1).Source }
    $info.Arguments = 'serve "' + $full + '"'
    $info.UseShellExecute = $false
    $info.RedirectStandardInput = $true
    $info.RedirectStandardOutput = $true
    $info.StandardOutputEncoding = $Utf8
    $process = [System.Diagnostics.Process]::Start($info)
    $program = [pscustomobject]@{
        PSTypeName = 'Factory.Program'
        Process = $process
        Input = $process.StandardInput.BaseStream
        HostFunction = $HostFunction
        Schema = $null
    }
    $kind, $text = $process.StandardOutput.ReadLine() -split "`t", 2
    if ($kind -ne 'ready') {
        Stop-FactoryProgram $program
        throw "the program has errors: $text"
    }
    $program.Schema = ConvertFrom-Json $text
    $program
}

<#
.SYNOPSIS
Call a function of a Factory program, and return its result.
.PARAMETER Argument
The arguments by name.
.PARAMETER Option
Authority and limits for this call, such as @{ allow_read = '.' }. See factory.h.
.PARAMETER Answer
Return the whole answer, with output and steps.
.NOTES
A fault is thrown. Its FullyQualifiedErrorId starts with the kind of fault.
#>
function Invoke-FactoryFunction {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory, Position = 0)] $Program,
        [Parameter(Mandatory, Position = 1)] [string] $Function,
        [Parameter(Position = 2)] [hashtable] $Argument = @{},
        [hashtable] $Option = @{},
        [switch] $Answer
    )
    if ($Function -notmatch '^[a-z_][a-z0-9_]*$') { throw "``$Function`` is not the name of a function" }
    Send-FactoryLine $Program @('call', $Function, (ConvertTo-FactoryJson $Argument), (ConvertTo-FactoryJson $Option))
    while ($null -ne ($line = $Program.Process.StandardOutput.ReadLine())) {
        $field = $line -split "`t"
        if ($field[0] -eq 'result') {
            $all = ConvertFrom-Json $field[2]
            if ($Answer) { return $all }
            # The comma keeps a list whole on its way out.
            if ($all.result -is [array]) { return , $all.result }
            return $all.result
        }
        if ($field[0] -eq 'fault') {
            $message = ConvertFrom-Json $field[2]
            $exception = New-Object System.InvalidOperationException "$($field[1]): $message"
            $exception.Data['Answer'] = $field[3]
            $PSCmdlet.ThrowTerminatingError((New-Object System.Management.Automation.ErrorRecord $exception, $field[1], 'InvalidResult', $Function))
        }
        if ($field[0] -eq 'foreign') {
            try {
                $code = $Program.HostFunction[$field[1]]
                if ($null -eq $code) { throw "the host has no function ``$($field[1])``" }
                $value = & $code (ConvertFrom-Json $field[2])
                $reply = @('ok', (ConvertTo-FactoryJson $value))
            } catch {
                $reply = @('error', (ConvertTo-FactoryJson ([string] $_.Exception.Message)))
            }
            Send-FactoryLine $Program $reply
        }
    }
    throw 'factory ended'
}

<#
.SYNOPSIS
End a Factory program.
#>
function Stop-FactoryProgram {
    [CmdletBinding()]
    param([Parameter(Mandatory, Position = 0)] $Program)
    try { $Program.Input.Close() } catch { Write-Verbose "it had ended already: $_" }
    if (-not $Program.Process.WaitForExit(5000)) { $Program.Process.Kill() }
    $Program.Process.Dispose()
}

Export-ModuleMember -Function Start-FactoryProgram, Invoke-FactoryFunction, Stop-FactoryProgram
