# Puts Python with numpy, scipy and Pillow together for the plug-ins (CI, needs any Python with pip on the PATH):
#   build-runtime.ps1 <folder>   ->  <folder>\runtime\python.exe, host.py, pep\, plugins\, GUIDE.md
param([Parameter(Mandatory)] [string] $Out)
$ErrorActionPreference = "Stop"
$python = "3.13.17"
$packages = "numpy==2.5.5", "scipy==1.18.1", "pillow==13.0.0"
$work = Join-Path ([IO.Path]::GetTempPath()) "pep-python"
Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force -Path $work, $Out | Out-Null
for ($i = 1; $i -le 4; $i++) {
  try { Invoke-WebRequest -Uri "https://api.nuget.org/v3-flatcontainer/python/$python/python.$python.nupkg" -OutFile "$work\python.zip" -UseBasicParsing; break }
  catch { Write-Host "Python attempt $i failed: $_"; if ($i -eq 4) { throw }; Start-Sleep -Seconds (5 * $i) }
}
Expand-Archive "$work\python.zip" -DestinationPath "$work\python" -Force
$runtime = Join-Path $Out "runtime"
Remove-Item -Recurse -Force $runtime -ErrorAction SilentlyContinue
Copy-Item -Recurse "$work\python\tools" $runtime
# What plug-ins have no use for.
foreach ($x in "include", "libs", "Lib\site-packages\pip*", "Lib\ensurepip", "Lib\venv", "Lib\idlelib", "Lib\turtledemo", "Lib\tkinter", "Lib\test") {
  Remove-Item -Recurse -Force (Join-Path $runtime $x) -ErrorAction SilentlyContinue
}
$site = Join-Path $runtime "Lib\site-packages"
python -m pip install --quiet --disable-pip-version-check --no-compile --no-deps --only-binary=:all: --platform win_amd64 --python-version 3.13 --target $site $packages
if ($LASTEXITCODE -ne 0) { throw "The Python packages could not be downloaded" }
Remove-Item -Recurse -Force (Join-Path $site "bin") -ErrorAction SilentlyContinue
Get-ChildItem $site -Recurse -Directory -Filter tests | Where-Object { $_.FullName -notmatch "_lib\\_testutils" } | Remove-Item -Recurse -Force
Get-ChildItem $site -Recurse -File -Include *.pyi, *.lib, *.a, *.h, *.pxd | Remove-Item -Force
foreach ($x in "host.py", "GUIDE.md", "pep", "plugins") {
  Remove-Item -Recurse -Force (Join-Path $Out $x) -ErrorAction SilentlyContinue
  Copy-Item -Recurse (Join-Path $PSScriptRoot $x) $Out
}
# Made ready here: the program's folder can't always be written to, and every start would take longer without.
& "$runtime\python.exe" -I -m compileall -q --invalidation-mode unchecked-hash -j 0 "$runtime\Lib" "$Out\pep"
if ($LASTEXITCODE -ne 0) { Write-Host "Some files could not be prepared (they are read as text)" }
& "$runtime\python.exe" -I -c "import numpy, scipy.ndimage, scipy.cluster.vq, scipy.signal, scipy.spatial, scipy.interpolate, PIL.ImageFont, sys; print('Python', sys.version.split()[0], 'numpy', numpy.__version__, 'scipy', scipy.__version__)"
if ($LASTEXITCODE -ne 0) { throw "Python for the plug-ins doesn't start" }
"{0:n0} MB" -f ((Get-ChildItem $Out -Recurse -File | Measure-Object Length -Sum).Sum / 1MB) | Out-Host
