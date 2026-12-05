<#
.SYNOPSIS
  Gera build\pc-module\HulkPocket-module.zip compativel com o APK, em um unico comando.
.DESCRIPTION
  1. Localiza o APK mais recente (ou usa -Apk) e le a revisao embutida
     (BuildConfig.PREVIEW_REVISION), sem digitar o SHA.
     e a ABI do modulo (BuildConfig.MODULE_ABI), sem digitar o SHA.
  2. Atualiza o repositorio (fetch + pull --ff-only).
  3. Localiza default.xbe (-Xbe, game-data\default.xbe ou rp6.py pull-xbe pelo ADB).
  4. Reutiliza build\pc-module se a ABI e o XBE batem; senao compila no WSL
     (pc_module.py --expected-abi na revisao atual, ou --expected-revision na do APK).
  5. Abre a pasta do modulo.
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
# git.exe explicitly: a function named "git"/"Git" would call itself (CallDepthOverflow).
function Invoke-Git { $out = & git.exe @args; if ($LASTEXITCODE) { throw "git $($args -join ' ') falhou" }; $out }
function Get-WslPath([string]$p) { '/mnt/' + $p.Substring(0, 1).ToLower() + ($p.Substring(2) -replace '\\', '/') }

# --- 1. APK e revisao embutida (tools/find_apk.py) ------------------------
# Prefere o download mais recente do CI e a revisao mais proxima do topo do
# branch; ignora APKs fora do branch e pergunta quando ha ambiguidade.
Step 'Localizando o APK'
Invoke-Git fetch origin | Out-Null
$findArgs = @('-B', 'tools\find_apk.py', '--ref', "origin/$Branch")
if ($Apk) { $findArgs += @('--apk', $Apk) }
$found = & python @findArgs
if ($LASTEXITCODE) { throw 'Selecao do APK falhou (veja a mensagem acima).' }
$sel = ($found | Select-Object -Last 1) | ConvertFrom-Json
$apkFile = Get-Item $sel.path
$rev = $sel.revision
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
$abi = $sel.abi
Write-Host "APK: $($apkFile.FullName)"
Write-Host "Revisao do APK: $rev"
Write-Host "ABI do modulo no APK: $(if ($abi) { $abi } else { 'ausente (APK antigo: exige a mesma revisao)' })"

# --- 2. Repositorio atualizado --------------------------------------------
Step 'Atualizando o repositorio'
if (Invoke-Git status --porcelain --untracked-files=no) { throw 'Ha alteracoes locais nao commitadas; nada foi alterado. Faca commit ou stash e rode de novo.' }
$original = (Invoke-Git rev-parse --abbrev-ref HEAD) | Select-Object -First 1
Invoke-Git cat-file -e "$rev^{commit}" | Out-Null
& git.exe merge-base --is-ancestor $rev "origin/$Branch"
if ($LASTEXITCODE) { throw "A revisao $rev nao pertence a origin/$Branch" }
if ($original -eq $Branch) { Invoke-Git pull --ff-only | Out-Null }

# --- 3. default.xbe --------------------------------------------------------
Step 'Localizando default.xbe'
$xbePath = if ($Xbe) { $Xbe } else { Join-Path $Root 'game-data\default.xbe' }
if (-not (Test-Path $xbePath) -and -not $Xbe) {
    Write-Host 'game-data\default.xbe ausente: copiando do RP6 via ADB (rp6.py pull-xbe)'
    & python -B tools\rp6.py pull-xbe
    if ($LASTEXITCODE) { throw 'pull-xbe falhou. Conecte o RP6 com depuracao USB ou use -Xbe CAMINHO.' }
}
if (-not (Test-Path $xbePath)) { throw "default.xbe nao encontrado: $xbePath" }
$xbePath = (Resolve-Path $xbePath).Path
$xbeSha = (Get-FileHash $xbePath -Algorithm SHA256).Hash.ToLower()
Write-Host "XBE: $xbePath"

# --- 4. Reutilizar ou compilar ---------------------------------------------
$zip = Join-Path $Root 'build\pc-module\HulkPocket-module.zip'
$metaFile = Join-Path $Root 'build\pc-module\module.json'
function Test-Reusable {
    if (-not $abi -or -not (Test-Path $zip) -or -not (Test-Path $metaFile)) { return $false }
    $m = Get-Content $metaFile -Raw | ConvertFrom-Json
    if ($m.xbe_sha256 -ne $xbeSha) { return $false }
    if ($m.module_abi) { return $m.module_abi -eq $abi }
    # Modulo format 1: aceito pelo APK somente se a revisao estiver na lista verificada.
    $store = Get-Content (Join-Path $Root 'native\hulk_module_abi.properties') -Raw
    $legacy = if ($store -match '(?m)^legacy_revisions=(.*)$') { $Matches[1].Trim().Split(',') } else { @() }
    $current = if ($store -match '(?m)^module_abi=([0-9a-f]{64})') { $Matches[1] } else { '' }
    return ($current -eq $abi) -and ($legacy -contains $m.revision)
}
if (Test-Reusable) {
    Step 'Modulo existente compativel com o APK: reutilizado, sem recompilar'
} else {
    $restore = $null
    $treeAbi = if ($abi) { (& python -B tools\module_abi.py --print | Select-Object -Last 1) } else { '' }
    if ($abi -and $treeAbi -eq $abi) {
        $check = "--expected-abi $abi"           # mesma ABI: compila na revisao atual, cache reaproveitado
    } else {
        if ($abi) { Write-Host "ABI da arvore atual difere do APK: usando a revisao $($rev.Substring(0,7)) do APK" }
        $check = "--expected-revision $rev"
        if ((Invoke-Git rev-parse HEAD) -ne $rev) {
            $restore = if ($original -eq 'HEAD') { (Invoke-Git rev-parse HEAD) } else { $original }
            Invoke-Git checkout --quiet --detach $rev | Out-Null
        }
    }
    try {
        Step "Compilando o modulo no WSL ($Distro)"
        $cmd = "python3 -B tools/pc_module.py --xbe '$(Get-WslPath $xbePath)' $check"
        & wsl -d $Distro --cd (Get-WslPath $Root) -- bash -lc $cmd
        if ($LASTEXITCODE) { throw "pc_module.py falhou (codigo $LASTEXITCODE)" }
    } finally {
        if ($restore) { Invoke-Git checkout --quiet $restore | Out-Null }
    }
    $m = Get-Content $metaFile -Raw | ConvertFrom-Json
    $ok = (Test-Path $zip) -and $m.xbe_sha256 -eq $xbeSha -and $(if ($abi) { $m.module_abi -eq $abi } else { $m.revision -eq $rev })
    if (-not $ok) { throw "Modulo gerado nao corresponde ao APK (revisao $($m.revision), ABI $($m.module_abi))" }
}

# --- 5. Resultado ---------------------------------------------------------
$hash = (Get-FileHash $zip -Algorithm SHA256).Hash.ToLower()
Step 'Modulo pronto (somente local)'
Write-Host "Modulo : $zip"
Write-Host "SHA-256: $hash"
Write-Host "APK e modulo compativeis ($(if ($abi) { "ABI $($abi.Substring(0,12))" } else { "revisao $rev" }))"
Write-Host "Se este modulo ja estiver importado no RP6, basta atualizar o APK (adb install -r preserva modulo e saves)."
Write-Host "Instalar: python tools\rp6.py run --install --apk `"$($apkFile.FullName)`" --module `"$zip`" --direct"
Start-Process explorer.exe "/select,`"$zip`""
