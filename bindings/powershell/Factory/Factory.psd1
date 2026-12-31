@{
    RootModule = 'Factory.psm1'
    ModuleVersion = '0.4.2'
    GUID = '5f0c2a86-6d0b-4c8b-9a35-0c6f7c0b41d2'
    Author = 'levyn cabanero'
    CompanyName = 'Vern AllWorks LLC'
    Copyright = '(c) 2026 Vern AllWorks LLC. MIT License.'
    Description = 'Use programs written in Factory, a language for code that AI agents write'
    PowerShellVersion = '5.1'
    FunctionsToExport = @('Start-FactoryProgram', 'Invoke-FactoryFunction', 'Stop-FactoryProgram')
    CmdletsToExport = @()
    VariablesToExport = @()
    AliasesToExport = @()
    PrivateData = @{ PSData = @{ LicenseUri = 'https://github.com/Vern-AllWorks-LLC/factory/blob/main/LICENSE'; ProjectUri = 'https://github.com/Vern-AllWorks-LLC/factory' } }
}
