<#
.SYNOPSIS
  HulkPocket Windows developer entry point.

.EXAMPLE
  .\tools\dev.ps1 sdk            # fetch + verify pinned x86_context.h
  .\tools\dev.ps1 apk            # debug APK (GLES only, like main CI)
  .\tools\dev.ps1 apk-vk         # debug APK with Vulkan preview (experiment-vulkan-runtime CI)
  .\tools\dev.ps1 compile-db     # compile_commands.json for clangd (after an APK build)
  .\tools\dev.ps1 ci android-smoke xbe-startup-layout   # run workflows in WSL2
  .\tools\dev.ps1 test           # Python unit tests that run on Windows
  .\tools\dev.ps1 validate [--base REF]   # tests + workflows a push would run (WSL) + APK; records build/local-apk/<rev>
  .\tools\dev.ps1 doctor         # print tool versions
  .\tools\dev.ps1 rp6 status     # any tools/rp6.py command (install, run, compare, pull-xbe, ...)
  .\tools\dev.ps1 module-pc      # build HulkPocket-module.zip in WSL2 from game-data\default.xbe
  .\tools\dev.ps1 cycle [rp6 run options]   # apk-vk -> module-pc (if XBE present) -> install -> run -> compare
  .\tools\dev.ps1 disk           # free space and sizes of build/cache folders
#>
param(
    [Parameter(Position = 0)][string]$Command = 'help',
    [Parameter(Position = 1, ValueFromRemainingArguments = $true)][string[]]$Rest = @()
)
$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
$Distro = if ($env:HULK_WSL_DISTRO) { $env:HULK_WSL_DISTRO } else { 'Ubuntu-24.04' }
$Ndk = '28.2.13676358'

function Invoke-Checked([string]$Exe, [string[]]$Arguments) {
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Exe exited with $LASTEXITCODE" }
}

function Set-AndroidEnv {
    if (-not $env:ANDROID_HOME) { $env:ANDROID_HOME = Join-Path $env:LOCALAPPDATA 'Android\Sdk' }
    $env:ANDROID_NDK_HOME = Join-Path $env:ANDROID_HOME "ndk\$Ndk"
    # JDK 17 on Windows opens an AF_UNIX socket under the temp dir for NIO;
    # some temp paths make Gradle fail with "Unable to establish loopback connection".
    $tmp = Join-Path $env:USERPROFILE '.hulk-tmp'
    New-Item -ItemType Directory -Force $tmp | Out-Null
    if ($env:JAVA_TOOL_OPTIONS -notmatch 'jdk.net.unixdomain.tmpdir') {
        $env:JAVA_TOOL_OPTIONS = "$env:JAVA_TOOL_OPTIONS -Djdk.net.unixdomain.tmpdir=$tmp".Trim()
    }
    # Stable debug signing (same key as CI, see android/app/build.gradle).
    # Kept outside the repository; absent = default per-machine debug key.
    $keys = Join-Path $env:USERPROFILE '.hulk-keys'
    $store = Join-Path $keys 'hulkpocket-debug.keystore'
    $pass = Join-Path $keys 'hulkpocket-debug.password'
    if (-not $env:HULK_DEBUG_KEYSTORE -and (Test-Path $store) -and (Test-Path $pass)) {
        $env:HULK_DEBUG_KEYSTORE = $store
        $env:HULK_DEBUG_KEYSTORE_PASSWORD = (Get-Content -Raw $pass).Trim()
    }
}

function Get-WslPath([string]$WindowsPath) {
    $drive = $WindowsPath.Substring(0, 1).ToLower()
    return "/mnt/$drive" + ($WindowsPath.Substring(2) -replace '\\', '/')
}

Push-Location $Root
try {
    switch ($Command) {
        'sdk' { Invoke-Checked python @('-B', 'tools/fetch_sdk_context.py') }
        'apk' {
            Set-AndroidEnv
            Invoke-Checked python @('-B', 'tools/fetch_sdk_context.py')
            Invoke-Checked gradle @('-p', 'android', '--no-daemon', 'assembleDebug')
        }
        'apk-vk' {
            Set-AndroidEnv
            Invoke-Checked python @('-B', 'tools/fetch_sdk_context.py')
            Invoke-Checked gradle @('-p', 'android', '--no-daemon', '-PhulkVulkanPreview=true', 'assembleDebug')
        }
        'validate' {
            # Local-first validation (GitHub Actions is the final check):
            # Windows tests + publish-safety, the workflows a push of these
            # changes would run (tools/local_validate.py, plus branch-filtered
            # ones whose paths match), then the APK on Windows when android-apk
            # is selected. A clean tree records a publishable local APK.
            & $PSCommandPath test
            if ($LASTEXITCODE -ne 0) { throw 'tests failed' }
            $selection = & python @('-B', 'tools/local_validate.py') @Rest
            if ($LASTEXITCODE -ne 0) { throw 'workflow selection failed' }
            $wsl = @($selection | ForEach-Object { $n, $k = $_ -split ' '; if ($k -ne 'windows') { $n } })
            $apk = [bool]($selection | Where-Object { $_ -match ' windows$' })
            Write-Host ("Selected: " + ($selection -join ', '))
            if ($wsl.Count) {
                $repo = Get-WslPath $Root
                $workflowArgs = ($wsl | ForEach-Object { "'$_'" }) -join ' '
                Invoke-Checked wsl @('-d', $Distro, '--cd', $repo, '--', 'bash', '-lc', "python3 -B tools/run_ci_local.py $workflowArgs")
            }
            if (-not $apk) { Write-Host 'No APK-affecting change: APK not rebuilt.'; break }
            & $PSCommandPath apk-vk
            if ($LASTEXITCODE -ne 0) { throw 'APK build failed' }
            Set-AndroidEnv
            $apkPath = 'android/app/build/outputs/apk/debug/app-debug.apk'
            $signer = (& "$env:ANDROID_HOME\build-tools\35.0.0\apksigner.bat" verify --print-certs $apkPath | Select-String 'SHA-256 digest').ToString().Split(':')[-1].Trim()
            $hash = (Get-FileHash -Algorithm SHA256 $apkPath).Hash.ToLower()
            $rev = (git rev-parse --short HEAD).Trim()
            if (-not $env:HULK_DEBUG_KEYSTORE) { Write-Warning 'No stable debug key: this APK cannot update the installed one.' }
            if (git status --porcelain --untracked-files=no) {
                Write-Warning "Uncommitted changes: APK built for testing only (revision $rev would not match its module)."
                break
            }
            $out = Join-Path 'build/local-apk' $rev
            New-Item -ItemType Directory -Force $out | Out-Null
            Copy-Item $apkPath (Join-Path $out 'app-debug.apk') -Force
            @("revision=$(git rev-parse HEAD)", "sha256=$hash", "signer_sha256=$signer",
              "workflows=$($selection -join ', ')", "built=$(Get-Date -Format s)") |
                Set-Content -Encoding ascii (Join-Path $out 'validation.txt')
            Write-Host "Publishable local APK: $out\app-debug.apk sha256=$hash signer=$signer"
        }
        'compile-db' { Invoke-Checked python @('-B', 'tools/gen_compile_commands.py') }
        'test' {
            $env:PYTHONDONTWRITEBYTECODE = '1'
            Get-ChildItem tools -Filter 'test_*.py' |
                Where-Object Name -ne 'test_install_hulk_diagnostic.py' |  # POSIX-only (Termux)
                ForEach-Object { Invoke-Checked python @('-B', '-m', 'unittest', 'discover', '-s', 'tools', '-p', $_.Name) }
            Invoke-Checked python @('-B', 'tools/check_publish_safety.py', '--tree')
        }
        'ci' {
            $repo = Get-WslPath $Root
            $workflowArgs = ($Rest | ForEach-Object { "'$_'" }) -join ' '
            Invoke-Checked wsl @('-d', $Distro, '--cd', $repo, '--', 'bash', '-lc', "python3 -B tools/run_ci_local.py $workflowArgs")
        }
        'setup-wsl' {
            $repo = Get-WslPath $Root
            Invoke-Checked wsl @('-d', $Distro, '-u', 'root', '--cd', $repo, '--', 'bash', 'tools/setup_wsl.sh', ($Rest | Select-Object -First 1))
        }
        'rp6' { Invoke-Checked python (@('-B', 'tools/rp6.py') + $Rest) }
        'module-pc' {
            $repo = Get-WslPath $Root
            Invoke-Checked wsl @('-d', $Distro, '--cd', $repo, '--', 'bash', '-lc', 'python3 -B tools/pc_module.py')
        }
        'cycle' {
            # Edit -> build -> install -> run -> analyse loop. Stops at the first failing step.
            Set-AndroidEnv
            Invoke-Checked python @('-B', 'tools/fetch_sdk_context.py')
            Invoke-Checked gradle @('-p', 'android', '--no-daemon', '-PhulkVulkanPreview=true', 'assembleDebug')
            $runArgs = @('-B', 'tools/rp6.py', 'run', '--install')
            if (Test-Path 'game-data/default.xbe') {
                $repo = Get-WslPath $Root
                Invoke-Checked wsl @('-d', $Distro, '--cd', $repo, '--', 'bash', '-lc', 'python3 -B tools/pc_module.py')
                $runArgs += @('--module', 'build/pc-module/HulkPocket-module.zip')
            } else {
                Write-Host 'game-data\default.xbe absent: using the module already imported on the device (rp6 pull-xbe enables PC builds)'
            }
            & python ($runArgs + $Rest)
            exit $LASTEXITCODE
        }
        'disk' {
            $drive = Get-PSDrive C
            '{0,-28} {1:N1} GB free' -f 'C:', ($drive.Free / 1GB)
            foreach ($d in 'build', 'android/app/build', 'android/app/.cxx', "$env:USERPROFILE\.gradle\caches", "$env:USERPROFILE\.hulk-tmp") {
                if (Test-Path $d) { '{0,-28} {1:N2} GB' -f $d, ((Get-ChildItem $d -Recurse -File -ErrorAction SilentlyContinue | Measure-Object Length -Sum).Sum / 1GB) }
            }
            wsl -d $Distro -- bash -lc 'du -sh ~/hulk-ci ~/hulk-pc ~/Android 2>/dev/null'
        }
        'doctor' {
            foreach ($tool in 'git', 'gh', 'python', 'cmake', 'ninja', 'clang', 'clangd', 'java', 'gradle', 'adb', 'pyright-langserver') {
                $found = Get-Command $tool -ErrorAction SilentlyContinue
                '{0,-20} {1}' -f $tool, $(if ($found) { $found.Source } else { 'MISSING' })
            }
            '{0,-20} {1}' -f 'ANDROID_HOME', $env:ANDROID_HOME
            '{0,-20} {1}' -f 'ANDROID_NDK_HOME', $env:ANDROID_NDK_HOME
            '{0,-20} {1}' -f 'core.hooksPath', (git config core.hooksPath)
            '{0,-20} {1}' -f 'x86_context.h', (Test-Path 'android/app/src/main/cpp/sdk/cpu/x86_context.h')
            wsl -l -v
        }
        default { Get-Help $PSCommandPath -Detailed }
    }
} finally {
    Pop-Location
}
