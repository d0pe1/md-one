<#
.SYNOPSIS
  Clone the upstream FM-1 projects into references/ at their recorded SHAs.

.DESCRIPTION
  Reproduces the reference set documented in docs/REPOSITORY_MAP.md.

  By default each repo is checked out at the SHA this workspace was validated
  against, so the tree matches the documentation. Pass -Latest to track the
  default branches instead -- useful, but then the SHAs in REPOSITORY_MAP.md
  are stale and should be refreshed.

  ALWAYS run scripts/fix-line-endings.ps1 -Force afterwards: Git for Windows is
  configured with core.autocrlf=true at the system level here, which puts CRLF
  into shell scripts and breaks every POSIX build under WSL.

.EXAMPLE
  .\scripts\clone-references.ps1
  .\scripts\fix-line-endings.ps1 -Force
#>
[CmdletBinding()]
param([switch] $Latest)

$ErrorActionPreference = 'Stop'
$refs = Join-Path (Split-Path -Parent $PSScriptRoot) 'references'
New-Item -ItemType Directory -Force -Path $refs | Out-Null

# SHAs validated 2026-10-16; see docs/REPOSITORY_MAP.md
$repos = @(
    @{ n = 'fm1-emu';         u = 'https://github.com/joakimeriksson/fm1-emu'; sha = '7196a9f45bb19677b31d258a23a23dd09e0db9de' }
    @{ n = 'dinghy';          u = 'https://github.com/zvenson/dinghy';         sha = 'd44df7db09b98ccad2f1233b8f83f5f09c04829e' }
    @{ n = 'Felucca';         u = 'https://github.com/hugelton/Felucca';       sha = 'a53ecf428c29c780108fd70a31b71a32a6b5c313' }
    @{ n = 'FM-1-RE';         u = 'https://github.com/AL-255/FM-1-RE';         sha = 'ec832f281ca165a7d5e0722985f3acb1465046d5' }
    @{ n = 'lunar-modulator'; u = 'https://github.com/ip2k/lunar-modulator';   sha = 'bfa042446f36c8647efddc6d76b06753d2a5b612' }
    @{ n = 'hortator';        u = 'https://github.com/DeadActive/hortator';    sha = '7e3415971c5800b4a3ad0146a7d95615883d7d96' }
    @{ n = 'awesome-fm-1';    u = 'https://github.com/cicloid/awesome-fm-1';   sha = 'b31003409227464dd781f9a2f03d9d9b62b40d67' }
    # READ-ONLY REFERENCE, AND GPL-3.0. Cloned for its control surface. Nothing
    # from it may reach dsp/ -- that tree is MIT, and its freedom from GPL code
    # is the one licence property this project has to actively defend.
    # See docs/LICENSE_REGISTER.md.
    @{ n = 'JIANT';           u = 'https://github.com/juanjiant-bit/JIANT';    sha = 'dc8d025526eecdd89d0bdf0cc3669c22cbde1b71' }

    # THE THREE DUAL-CORE FIRMWARES. All GPL-3.0, all Felucca-lineage, all
    # running audio on cpu1 -- which is the one thing this project has not
    # done and the largest remaining lever (docs/MEASUREMENTS.md).
    #
    # firmware/ is GPL-3.0 and MAY borrow from these; dsp/ is MIT and must
    # not. The cpu1 bring-up is firmware/hal/ work, so it falls on the right
    # side of that line -- see docs/LICENSE_REGISTER.md before moving a line
    # of it.
    #
    # melodee    Kerem Kilic: found the start-up sequence on the device first.
    # sloop-fm1  isod89's SLOOP. Its DUALCORE.md is the only written account
    #            of splitting a real render across both cores on this chip,
    #            with MEASURED before/after figures. Read it before anything.
    # fm-106     PatttF: six voices across both cores, a different split.
    @{ n = 'melodee';         u = 'https://github.com/keremimo/melodee';      sha = '398ada1e09d864c12f3b778a43e45c7c2a8031b8' }
    @{ n = 'sloop-fm1';       u = 'https://github.com/isod89/sloop-fm1';      sha = 'd89364253b79a5c6002c0d90c5f16b3c3c16ea9d' }
    @{ n = 'fm-106';          u = 'https://github.com/PatttF/fm-106';         sha = 'db39e046e3efc817dc547b0ba9905a3afe9a4b37' }
)

foreach ($r in $repos) {
    $dest = Join-Path $refs $r.n
    if (Test-Path $dest) { Write-Host "exists  $($r.n)"; continue }

    Write-Host "clone   $($r.n)"
    # Shallow enough to reach the pinned SHA without fetching all history.
    git clone --depth 50 $r.u $dest 2>&1 | Out-Null

    if (-not $Latest) {
        Push-Location $dest
        try {
            git checkout -q $r.sha 2>$null
            if ($LASTEXITCODE -ne 0) {
                # the pin is older than our shallow window
                git fetch -q --unshallow 2>&1 | Out-Null
                git checkout -q $r.sha
            }
            Write-Host "        pinned at $($r.sha.Substring(0,7)) (detached)"
        } finally { Pop-Location }
    }
}

Write-Host "`nNow run:  .\scripts\fix-line-endings.ps1 -Force"
