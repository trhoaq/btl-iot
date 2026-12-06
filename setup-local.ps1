$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
if (!(Get-Command npm -ErrorAction SilentlyContinue)) { throw 'Node.js and npm are required to build the React web app.' }
Push-Location 'web'
try {
    npm ci --no-audit --no-fund
    if ($LASTEXITCODE -ne 0) { throw 'React dependency installation failed.' }
    npm run build
    if ($LASTEXITCODE -ne 0) { throw 'React build failed.' }
} finally { Pop-Location }
New-Item -ItemType Directory -Force 'build/tools' | Out-Null
if (!(Test-Path 'build/local-runtime/Scripts/python.exe')) {
    python -m venv build/local-runtime
    if ($LASTEXITCODE -ne 0) { throw 'Python 3.11+ is required.' }
}
& 'build/local-runtime/Scripts/python.exe' -m pip --isolated install --no-cache-dir --keyring-provider disabled --index-url https://pypi.org/simple -r services/requirements-local.txt
if ($LASTEXITCODE -ne 0) { throw 'Python package installation failed.' }
if (!(Test-Path 'build/tools/cloudflared.exe')) {
    Invoke-WebRequest 'https://github.com/cloudflare/cloudflared/releases/download/2026.12.0/cloudflared-windows-amd64.exe' -OutFile 'build/tools/cloudflared.exe'
}
if (!(Test-Path 'build/tools/pgsql/bin/pg_ctl.exe')) {
    Invoke-WebRequest 'https://get.enterprisedb.com/postgresql/postgresql-17.12-1-windows-x64-binaries.zip' -OutFile 'build/tools/postgres.zip'
    @'
from pathlib import Path
from zipfile import ZipFile
with ZipFile('build/tools/postgres.zip') as archive:
    for item in archive.infolist():
        if item.filename.startswith(('pgsql/bin/', 'pgsql/lib/', 'pgsql/share/')):
            target = (Path('build/tools') / item.filename).resolve()
            if not target.is_relative_to(Path('build/tools').resolve()):
                raise ValueError('Invalid archive path')
            archive.extract(item, 'build/tools')
'@ | & 'build/local-runtime/Scripts/python.exe' -
    if ($LASTEXITCODE -ne 0) { throw 'PostgreSQL extraction failed.' }
}
Write-Host 'Ready. Run .\start-web.ps1'
