# tests/windows/run-tests.ps1: the core library's tests on Windows. `nix build .#core-tests-windows` puts it beside the test
# programs; copy that directory to a Windows machine and run it there:
#   powershell -NoProfile -ExecutionPolicy Bypass -File run-tests.ps1
$ErrorActionPreference = 'Continue'
$failed = 0
function Row([bool]$ok, [string]$what) { if ($ok) { "ok    $what" } else { "FAIL  $what"; $script:failed++ } }

foreach ($each in @('tst_installer_core.exe', 'INSTALLER_CORE_TESTS_OK'), @('tst_no_tables.exe', 'NO_TABLES_OK'), @('tst_route_lease.exe', 'ROUTE_LEASE_TESTS_OK')) {
    $said = & (Join-Path $PSScriptRoot $each[0]) 2>&1 | Out-String
    $code = $LASTEXITCODE
    $said.TrimEnd()
    Row ($code -eq 0 -and $said.Contains($each[1])) "$($each[0]) (exit code $code)"
    if ($said.Contains('NOT TESTED')) { Row $false 'nothing is left out (a symbolic link needs the right to make one, or developer mode)' }
}
$here = & (Join-Path $PSScriptRoot 'tst_installer_core.exe') '--look-alike-tables'
$there = (Get-Content -LiteralPath (Join-Path $PSScriptRoot 'look-alike-tables.txt') -TotalCount 1)
Row ($here -match '^[0-9a-f]{64}$' -and $here -eq $there) "ICU's look-alike tables are those of the Linux build: $here"

# A table without entries in the folder that ICU_DATA names changes nothing.
$planted = Join-Path $PSScriptRoot 'planted'
$control = & (Join-Path $PSScriptRoot 'tst_installer_core.exe') '--planted-table-counts' $planted
Row ($control -eq 'PLANTED_TABLE_COUNTS') "control: ICU itself takes the planted table: $control"
$env:ICU_DATA = $planted
$said = & (Join-Path $PSScriptRoot 'tst_installer_core.exe') 2>&1 | Out-String
Row ($LASTEXITCODE -eq 0 -and $said.Contains('INSTALLER_CORE_TESTS_OK')) 'the tests pass with the planted table'
$here = & (Join-Path $PSScriptRoot 'tst_installer_core.exe') '--look-alike-tables'
Row ($here -eq $there) 'the planted table is not used'
if ($failed -eq 0) { 'PASSED'; exit 0 }
"FAILED: $failed"; exit 1
