$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
& "$PSScriptRoot\build\local-runtime\Scripts\python.exe" "$PSScriptRoot\scripts\local_web.py" start
