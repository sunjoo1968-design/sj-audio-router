#requires -Version 7.0
$ErrorActionPreference = 'Stop'
Push-Location $PSScriptRoot
try {
    cmake -S . -B build -G 'Visual Studio 17 2022' -A x64
    if ($LASTEXITCODE) { throw 'Configure failed' }
    cmake --build build --config Release --parallel 1 -- /nr:false
    if ($LASTEXITCODE) { throw 'Build failed' }
    ctest --test-dir build -C Release --output-on-failure
    if ($LASTEXITCODE) { throw 'Tests failed' }
    $stage = Join-Path $PSScriptRoot 'stage'
    cmake --install build --config Release --prefix $stage
    if ($LASTEXITCODE) { throw 'Install failed' }
    $base = 'plugins/sj-audio-router'
    $files = @('README.md','INSTALL.md',"$base/sj-audio-router.dll","$base/data/manifest.json")
    $manifest = Get-Content "$stage/$base/data/manifest.json" -Raw | ConvertFrom-Json
    if ($manifest.name -ne 'sj-audio-router' -or $manifest.os_arch -ne 'windows-x64') { throw 'Invalid manifest' }
    $hashes = foreach ($f in $files) { "$( (Get-FileHash "$stage/$f").Hash )  $f" }
    Set-Content "$stage/SHA256SUMS.txt" $hashes -Encoding utf8NoBOM
    $files += 'SHA256SUMS.txt'
    $name = "SJ-Audio-Router-v$($manifest.version)-OBS33-win64-test.zip"
    $tmp = Join-Path $PSScriptRoot "build/$([guid]::NewGuid()).zip"
    $zip = [IO.Compression.ZipFile]::Open($tmp,'Create')
    try {
        foreach ($f in $files) {
            [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip,"$stage/$f",$f)
        }
    } finally { $zip.Dispose() }
    $zip = [IO.Compression.ZipFile]::OpenRead($tmp)
    try {
        if (Compare-Object $files $zip.Entries.FullName) { throw 'Unexpected ZIP layout' }
        foreach ($entry in $zip.Entries) {
            $stream = $entry.Open()
            try { $hash = (Get-FileHash -InputStream $stream).Hash } finally { $stream.Dispose() }
            if ($hash -ne (Get-FileHash "$stage/$($entry.FullName)").Hash) { throw $entry.FullName }
        }
    } finally { $zip.Dispose() }
    Copy-Item -LiteralPath $tmp -Destination $name -Force
    Get-FileHash $name
} finally { Pop-Location }
