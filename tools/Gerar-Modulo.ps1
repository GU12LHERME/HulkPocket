<#
.SYNOPSIS
  Gera build\pc-module\HulkPocket-module.zip compativel com o APK, em um unico comando.
.DESCRIPTION
  1. Localiza o APK mais recente (ou usa -Apk) e le a revisao embutida
     (BuildConfig.PREVIEW_REVISION), sem digitar o SHA.
  2. Atualiza o repositorio (fetch + pull --ff-only) e faz checkout exato dessa revisao.
  3. Localiza default.xbe (-Xbe, game-data\default.xbe ou rp6.py pull-xbe pelo ADB).
  4. Compila no WSL com tools/pc_module.py --expected-revision e confere module.json.
  5. Volta ao branch original e abre a pasta do modulo.
  O modulo e derivado do jogo: fica somente neste PC (build\ e game-data\ sao ignorados pelo git).
.EXAMPLE
  powershell -ExecutionPolicy Bypass -File C:\HulkPocket\tools\Gerar-Modulo.ps1
#>
param(
    [string]$Apk,
    [string]$Xbe,
    [string]$Branch = 'experiment-vulkan-runtime',
    [string]$Distro = 'Ubuntu-24.04'
)
$ErrorActionPreference = 'Stop'
$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $Root
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem

function Step([string]$m) { Write-Host "==> $m" -ForegroundColor Cyan }
function Git { $out = & git @args; if ($LASTEXITCODE) { throw "git $($args -join ' ') falhou" }; $out }
function Get-WslPath([string]$p) { '/mnt/' + $p.Substring(0, 1).ToLower() + ($p.Substring(2) -replace '\\', '/') }

# --- 1. APK e revisao embutida -------------------------------------------
function Find-Apk {
    $dl = Join-Path $HOME 'Downloads'
    $c = @()
    foreach ($d in @("$Root\build\ci-apk", "$Root\build\local-apk", "$Root\android\app\build\outputs\apk\debug")) {
        if (Test-Path $d) { $c += Get-ChildItem $d -Recurse -Filter 'app-debug.apk' -File }
    }
    if (Test-Path $dl) {
        $c += Get-ChildItem $dl -File | Where-Object { $_.Name -like 'HulkPocket*.zip' -or $_.Name -like 'HulkPocket*.apk' -or $_.Name -like 'app-debug*.apk' }
    }
    $c | Sort-Object LastWriteTime -Descending | Select-Object -First 1
}
function Get-ApkRevision([string]$path) {
    $latin1 = [Text.Encoding]::GetEncoding(28591)
    $outer = [IO.Compression.ZipFile]::OpenRead($path)
    try {
        $apk = $outer; $inner = $null
        if (-not ($outer.Entries | Where-Object { $_.FullName -match '^classes\d*\.dex$' })) {
            # Artefato do CI: zip que contem o .apk.
            $entry = $outer.Entries | Where-Object { $_.FullName -like '*.apk' } | Select-Object -First 1
            if (-not $entry) { throw "Nenhum APK dentro de $path" }
            $ms = New-Object IO.MemoryStream; $s = $entry.Open(); $s.CopyTo($ms); $s.Dispose(); $ms.Position = 0
            $inner = New-Object IO.Compression.ZipArchive($ms); $apk = $inner
        }
        $hits = @{}
        foreach ($e in $apk.Entries | Where-Object { $_.FullName -match '^classes\d*\.dex$' }) {
            $ms = New-Object IO.MemoryStream; $s = $e.Open(); $s.CopyTo($ms); $s.Dispose()
            # String de dex: tamanho 0x28 (40), 40 hex minusculos, terminador nulo.
            foreach ($m in [regex]::Matches($latin1.GetString($ms.ToArray()), "\x28([0-9a-f]{40})\x00")) { $hits[$m.Groups[1].Value] = 1 }
        }
        if ($inner) { $inner.Dispose() }
    } finally { $outer.Dispose() }
    if ($hits.Count -ne 1) { throw "Revisao do APK ambigua ou ausente ($($hits.Count) candidatas) em $path" }
    @($hits.Keys)[0]
}

Step 'Localizando o APK'
$apkFile = if ($Apk) { Get-Item $Apk } else { Find-Apk }
if (-not $apkFile) { throw 'APK nao encontrado. Baixe o artefato do CI para Downloads ou use -Apk CAMINHO.' }
$rev = Get-ApkRevision $apkFile.FullName
if ($apkFile.Extension -eq '.zip') {
    # Artefato do CI: extrai o .apk para build\ci-apk\<rev>\ (ignorado pelo git).
    $dest = Join-Path $Root "build\ci-apk\$($rev.Substring(0, 7))"
    New-Item -ItemType Directory -Force $dest | Out-Null
    $z = [IO.Compression.ZipFile]::OpenRead($apkFile.FullName)
    try {
        $e = $z.Entries | Where-Object { $_.FullName -like '*.apk' } | Select-Object -First 1
        [IO.Compression.ZipFileExtensions]::ExtractToFile($e, (Join-Path $dest 'app-debug.apk'), $true)
    } finally { $z.Dispose() }
    $apkFile = Get-Item (Join-Path $dest 'app-debug.apk')
}
Write-Host "APK: $($apkFile.FullName)"
Write-Host "Revisao do APK: $rev"

# --- 2. Repositorio na revisao exata do APK -------------------------------
Step 'Atualizando o repositorio'
if (Git status --porcelain --untracked-files=no) { throw 'Ha alteracoes locais nao commitadas; nada foi alterado. Faca commit ou stash e rode de novo.' }
$original = (Git rev-parse --abbrev-ref HEAD) | Select-Object -First 1
Git fetch origin | Out-Null
Git cat-file -e "$rev^{commit}" | Out-Null
& git merge-base --is-ancestor $rev "origin/$Branch"
if ($LASTEXITCODE) { throw "A revisao $rev nao pertence a origin/$Branch" }
if ($original -eq $Branch) { Git pull --ff-only | Out-Null }

$restore = $null
if ((Git rev-parse HEAD) -ne $rev) {
    $restore = if ($original -eq 'HEAD') { (Git rev-parse HEAD) } else { $original }
    Git checkout --quiet --detach $rev | Out-Null
}
try {
    # --- 3. default.xbe ----------------------------------------------------
    Step 'Localizando default.xbe'
    $xbePath = if ($Xbe) { $Xbe } else { Join-Path $Root 'game-data\default.xbe' }
    if (-not (Test-Path $xbePath) -and -not $Xbe) {
        Write-Host 'game-data\default.xbe ausente: copiando do RP6 via ADB (rp6.py pull-xbe)'
        & python -B tools\rp6.py pull-xbe
        if ($LASTEXITCODE) { throw 'pull-xbe falhou. Conecte o RP6 com depuracao USB ou use -Xbe CAMINHO.' }
    }
    if (-not (Test-Path $xbePath)) { throw "default.xbe nao encontrado: $xbePath" }
    $xbePath = (Resolve-Path $xbePath).Path
    Write-Host "XBE: $xbePath"

    # --- 4. Compilacao no WSL ---------------------------------------------
    Step "Compilando o modulo no WSL ($Distro)"
    $cmd = "python3 -B tools/pc_module.py --xbe '$(Get-WslPath $xbePath)' --expected-revision $rev"
    & wsl -d $Distro --cd (Get-WslPath $Root) -- bash -lc $cmd
    if ($LASTEXITCODE) { throw "pc_module.py falhou (codigo $LASTEXITCODE)" }

    $zip = Join-Path $Root 'build\pc-module\HulkPocket-module.zip'
    $meta = Get-Content (Join-Path $Root 'build\pc-module\module.json') -Raw | ConvertFrom-Json
    if (-not (Test-Path $zip) -or $meta.revision -ne $rev) { throw "Modulo ausente ou de outra revisao ($($meta.revision))" }
} finally {
    if ($restore) { Git checkout --quiet $restore | Out-Null }
}

# --- 5. Resultado ---------------------------------------------------------
$hash = (Get-FileHash $zip -Algorithm SHA256).Hash.ToLower()
Step 'Modulo pronto (somente local)'
Write-Host "Modulo : $zip"
Write-Host "SHA-256: $hash"
Write-Host "APK e modulo: revisao $rev (compativeis)"
Write-Host "Instalar: python tools\rp6.py run --install --apk `"$($apkFile.FullName)`" --module `"$zip`" --direct"
Start-Process explorer.exe "/select,`"$zip`""
