# bumps the version in ../VERSION when the program's source has changed since
# the last build, and leaves it alone otherwise.
#
# Rules, from the repository-wide conventions:
#   - the version is two numbers (1.0) and moves its second digit;
#   - a docs-only or build-tooling-only edit does not bump;
#   - the first release of a project stays at 1.0, so nothing bumps until a tag
#     exists (this repository has no tags until 1.0 ships);
#   - -KeepVersion rebuilds the number that is there, -Version sets it outright.
param(
  [switch]$KeepVersion,
  [string]$SetVersion
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$versionFile = Join-Path $root "VERSION"
$stampFile = Join-Path $root ".version-stamp"

function Get-Fingerprint {
  $paths = @(
    (Join-Path $root "win\src"),
    (Join-Path $root "android\app\src\main"),
    (Join-Path $root "server")
  )
  $files = @()
  foreach ($p in $paths) {
    if (Test-Path $p) {
      $files += Get-ChildItem -Path $p -Recurse -File -Force |
        Where-Object { $_.FullName -notmatch '\\build\\' }
    }
  }
  $files = $files | Sort-Object FullName
  $sb = New-Object System.Text.StringBuilder
  foreach ($f in $files) {
    $hash = (Get-FileHash -Path $f.FullName -Algorithm SHA256).Hash
    [void]$sb.Append($f.FullName.ToLower()).Append('|').Append($hash).Append("`n")
  }
  $bytes = [System.Text.Encoding]::UTF8.GetBytes($sb.ToString())
  $sha = [System.Security.Cryptography.SHA256]::Create()
  return ([System.BitConverter]::ToString($sha.ComputeHash($bytes)) -replace '-', '').ToLower()
}

$current = (Get-Content $versionFile -Raw).Trim()

if ($SetVersion) {
  Set-Content -Path $versionFile -Value $SetVersion -NoNewline
  Add-Content -Path $versionFile -Value "`n"
  Add-Content -Path $stampFile -Value (Get-Fingerprint) -NoNewline
  Write-Output $SetVersion
  exit 0
}

if ($KeepVersion) {
  Add-Content -Path $stampFile -Value (Get-Fingerprint) -NoNewline
  Write-Output $current
  exit 0
}

# Nothing to bump from until the first release exists.
$tagged = $false
try {
  Push-Location $root
  $tags = & git tag 2>$null
  $tagged = ($LASTEXITCODE -eq 0) -and ($tags -ne $null) -and ($tags.Count -gt 0)
  Pop-Location
} catch {
  $tagged = $false
}

$fingerprint = Get-Fingerprint
$previous = ""
if (Test-Path $stampFile) { $previous = (Get-Content $stampFile -Raw).Trim() }

if (-not $tagged -or $previous -eq $fingerprint) {
  Set-Content -Path $stampFile -Value $fingerprint -NoNewline
  Write-Output $current
  exit 0
}

$parts = $current.Split('.')
if ($parts.Count -lt 2) { $parts = @($current, '0') }
$major = [int]$parts[0]
$minor = [int]$parts[1] + 1
$next = "$major.$minor"
Set-Content -Path $versionFile -Value $next -NoNewline
Add-Content -Path $versionFile -Value "`n"
Set-Content -Path $stampFile -Value $fingerprint -NoNewline
Write-Output $next
