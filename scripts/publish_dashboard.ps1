# Verifies the runs, then copies data/runs (JSONL + index.json) into dashboard/data for the static site.
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
python "$root\tools\import_runs.py"
if ($LASTEXITCODE -ne 0) { Write-Warning "some runs did not verify; they are flagged on the dashboard" }
New-Item -ItemType Directory -Force "$root\dashboard\data" | Out-Null
Get-ChildItem "$root\dashboard\data" -File | Remove-Item
Copy-Item "$root\data\runs\*.jsonl", "$root\data\runs\index.json" "$root\dashboard\data\"
"copied $((Get-ChildItem "$root\dashboard\data" -File).Count) files to dashboard/data"
