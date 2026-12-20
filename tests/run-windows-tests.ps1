# Runs all Windows tests against the binaries in one folder.
#   pwsh tests/run-windows-tests.ps1 -Dir build
# Prints GitHub Actions annotations (::error / ::notice) so results show up
# on the workflow run page. Exit code 0 = everything passed.
param([string]$Dir = "build")

$failed = $false
$name = Split-Path $Dir -Leaf
$temp = if ($env:RUNNER_TEMP) { $env:RUNNER_TEMP } else { $env:TEMP }

Write-Host "== Unit tests ($name)"
& (Join-Path $Dir "test_core.exe")
if ($LASTEXITCODE -ne 0) {
    Write-Host "::error title=unit tests ($name)::test_core.exe failed"
    $failed = $true
}

Write-Host "== App self-test ($name)"
$out = Join-Path $temp "selftest-$name.txt"
$p = Start-Process -FilePath (Join-Path $Dir "TabPowerShortcuts.exe") -ArgumentList @("--selftest", $out) -Wait -PassThru
$lines = @()
if (Test-Path $out) { $lines = Get-Content $out; $lines | ForEach-Object { Write-Host $_ } }
$fails = ($lines | Where-Object { $_ -like "FAIL*" }) -join "; "
$power = ($lines | Where-Object { $_ -like "info power*" -or $_ -like "info sleep*" }) -join "; "
if ($p.ExitCode -ne 0 -or -not (Test-Path $out)) {
    Write-Host "::error title=selftest ($name)::exit code $($p.ExitCode). $fails"
    $failed = $true
} else {
    Write-Host "::notice title=selftest ($name)::passed. $power"
}

# When CI stamps a version, the exe must carry it (file properties and app).
if ($env:TPS_VER_PATCH) {
    $verh = Get-Content (Join-Path $PSScriptRoot "..\src\version.h") -Raw
    $major = [regex]::Match($verh, '#define TPS_VER_MAJOR (\d+)').Groups[1].Value
    $minor = [regex]::Match($verh, '#define TPS_VER_MINOR (\d+)').Groups[1].Value
    $expected = "$major.$minor.$($env:TPS_VER_PATCH)"
    $vi = (Get-Item (Join-Path $Dir "TabPowerShortcuts.exe")).VersionInfo
    $numeric = "$($vi.FileMajorPart).$($vi.FileMinorPart).$($vi.FileBuildPart)"
    $inApp = [string]($lines | Select-Object -First 1)
    if ($vi.ProductVersion -ne $expected -or $numeric -ne $expected -or
        $inApp -notmatch [regex]::Escape(" $expected ")) {
        Write-Host "::error title=version ($name)::expected $expected; file says $($vi.ProductVersion) / $numeric; app says: $inApp"
        $failed = $true
    } else {
        Write-Host "::notice title=version ($name)::$expected"
    }
}

Write-Host "== Keyboard end-to-end test ($name)"
& (Join-Path $Dir "hooktest.exe")
$code = $LASTEXITCODE
if ($code -eq 2) {
    Write-Host "::warning title=hooktest ($name)::could not run on this runner (no interactive desktop)"
} elseif ($code -ne 0) {
    Write-Host "::error title=hooktest ($name)::keyboard end-to-end test failed (exit $code)"
    $failed = $true
}

if ($failed) { exit 1 }
exit 0
