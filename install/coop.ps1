<#
  Installs, updates and starts the co-op mod for Alien: Isolation (Steam's and Epic's version).

      Install.cmd               copies the mod next to the game's AI.exe and puts a shortcut on the desktop
      coop\coop_play.cmd        what that shortcut runs: gets a newer build if there is one, then starts the game in co-op
      coop\Uninstall.cmd        takes the mod out again; the game's own files were never changed

  By hand:  powershell -ExecutionPolicy Bypass -File coop.ps1 -Install | -Play | -Update | -Remove  [-Game "<the folder with AI.exe>"]
  It needs nothing but the PowerShell that comes with Windows.
#>
param(
    [switch]$Install, [switch]$Play, [switch]$Update, [switch]$Remove,
    [string]$Game,
    [ValidateSet('', 'yes', 'no')][string]$Reports = ''   # the telemetry edition: the answer to its question, without being asked
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
Add-Type -AssemblyName Microsoft.VisualBasic              # for Move-Over
Add-Type -AssemblyName System.IO.Compression.FileSystem
try { [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12 } catch { }

$Releases = 'https://github.com/Lannom-Studios/alien-isolation-coop/releases'
if ($env:COOP_RELEASES) { $Releases = $env:COOP_RELEASES }    # (the tests' own)
$SteamGame = '214490'                                     # the game's number in Steam, and its name in Epic's store
$EpicGame = 'df37f065c3f14eadbf011177396e2966:4106b71233fa4b4ba3b04c818fce91d4:8935bb3e1420443a9789fe01758039a5'
$Shortcuts = @{ Steam = 'Alien Isolation Co-op.lnk'; Epic = 'Alien Isolation Co-op (Epic).lnk' }
$LogFile = $null

function Say([string]$text) {
    Write-Host $text
    if ($script:LogFile) { try { Add-Content -LiteralPath $script:LogFile -Value ((Get-Date -Format 'yyyy-MM-dd HH:mm:ss ') + $text) -Encoding UTF8 } catch { } }
}

# ---- the game's copies on this PC ------------------------------------------------------------------------------------

function Get-SteamFolders {
    $roots = New-Object System.Collections.Generic.List[string]
    foreach ($key in 'HKCU:\Software\Valve\Steam', 'HKLM:\SOFTWARE\WOW6432Node\Valve\Steam', 'HKLM:\SOFTWARE\Valve\Steam') {
        try {
            $p = Get-ItemProperty -LiteralPath $key -ErrorAction Stop
            if ($p.SteamPath) { $roots.Add([string]$p.SteamPath) }
            if ($p.InstallPath) { $roots.Add([string]$p.InstallPath) }
        } catch { }
    }
    $roots.Add('C:\Program Files (x86)\Steam')
    $roots.Add('C:\Program Files\Steam')
    foreach ($root in $roots) {
        $root = ($root -replace '/', '\').TrimEnd('\')    # (no Join-Path here: it fails when the drive is gone)
        $root + '\steamapps\common\Alien Isolation'
        $libraries = $root + '\steamapps\libraryfolders.vdf'
        if (-not (Test-Path -LiteralPath $libraries)) { continue }
        foreach ($m in [regex]::Matches((Get-Content -LiteralPath $libraries -Raw -Encoding UTF8), '"path"\s+"([^"]+)"')) {
            ($m.Groups[1].Value -replace '\\\\', '\') + '\steamapps\common\Alien Isolation'
        }
    }
}

# The shortcuts that Epic's launcher made for the game: where it is, and the address that starts it.
function Get-EpicShortcuts {
    $menu = Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs'
    foreach ($folder in $menu, [Environment]::GetFolderPath('Desktop'), [Environment]::GetFolderPath('CommonDesktopDirectory')) {
        if (-not $folder) { continue }
        foreach ($file in @(Get-ChildItem -Path (Join-Path $folder '*.url') -ErrorAction SilentlyContinue)) {
            try { $text = Get-Content -LiteralPath $file.FullName -Raw } catch { continue }
            $url = [regex]::Match($text, '(?m)^URL=(com\.epicgames\.launcher://apps/\S+)')
            $exe = [regex]::Match($text, '(?m)^IconFile=(.+)\\AI\.exe')
            if ($url.Success -and $exe.Success) { New-Object PSObject -Property @{ dir = $exe.Groups[1].Value; url = $url.Groups[1].Value } }
        }
    }
}

# The newer launcher's own list of what it installed: one line for each change.
function Get-EpicList {
    try { Join-Path (Get-ItemProperty -LiteralPath 'HKCU:\Software\Epic Games\EpicGamesLauncher' -ErrorAction Stop).AppDataPath 'installations.jsonl' } catch { }
}

function Get-EpicFolders {
    $list = Get-EpicList
    if ($list -and (Test-Path -LiteralPath $list)) {
        foreach ($line in @(Get-Content -LiteralPath $list -Encoding UTF8)) { try { [string]($line | ConvertFrom-Json).dir } catch { } }
    }
    $manifests = Join-Path $env:ProgramData 'Epic\EpicGamesLauncher\Data\Manifests\*.item'    # the older launcher's: a file for each game
    foreach ($file in @(Get-ChildItem -Path $manifests -ErrorAction SilentlyContinue)) {
        try { [string](Get-Content -LiteralPath $file.FullName -Raw -Encoding UTF8 | ConvertFrom-Json).InstallLocation } catch { }
    }
    foreach ($s in @(Get-EpicShortcuts)) { $s.dir }
    foreach ($drive in [IO.DriveInfo]::GetDrives()) {
        if ($drive.DriveType -eq 'Fixed') { $drive.Name + 'Epic Games\AlienIsolation'; $drive.Name + 'Program Files\Epic Games\AlienIsolation' }
    }
}

# Whose copy it is, by the store's own library next to AI.exe.
function Get-Store([string]$dir) {
    if (Test-Path -LiteralPath (Join-Path $dir 'EOSSDK-Win32-Shipping.dll')) { return 'Epic' }
    if (Test-Path -LiteralPath (Join-Path $dir 'steam_api.dll')) { return 'Steam' }
    return ''
}

# The copy asked for; else the one this script is in; else all of them, and the one whose folder the download was unzipped in (in a folder
# of its own, as Windows does it).
function Find-Games([string]$asked) {
    $here = Split-Path -Parent $PSCommandPath
    $above = Split-Path -Parent $here
    if ($asked) { $places = @($asked) }
    elseif ((Split-Path -Leaf $here) -eq 'coop' -and (Test-Path -LiteralPath (Join-Path $above 'AI.exe'))) { $places = @($above) }
    else { $places = @(Get-SteamFolders) + @(Get-EpicFolders) + @($(if ($above) { Split-Path -Parent $above })) }
    $found = @{}
    foreach ($place in $places) {
        if (-not $place) { continue }
        try { if (-not (Test-Path -LiteralPath (Join-Path $place 'AI.exe') -PathType Leaf)) { continue } } catch { continue }    # (a drive that is gone)
        $dir = (Resolve-Path -LiteralPath $place).ProviderPath.TrimEnd('\')
        if (-not $found.ContainsKey($dir)) { $found[$dir] = $true; New-Object PSObject -Property @{ dir = $dir; store = (Get-Store $dir) } }
    }
}

function Select-Game($found) {
    if (-not $found.Count) { throw 'Alien: Isolation was not found. Unzip the download into the folder that has AI.exe, then run Install.cmd there.' }
    if ($found.Count -eq 1) { return $found[0] }
    Write-Host 'Alien: Isolation is on this PC more than once:'
    for ($i = 0; $i -lt $found.Count; $i++) { Write-Host ('  {0}   {1,-6} {2}' -f ($i + 1), $found[$i].store, $found[$i].dir) }
    while ($true) {
        $n = 0
        if ([int]::TryParse((Read-Host 'Which one? Type its number'), [ref]$n) -and $n -ge 1 -and $n -le $found.Count) { return $found[$n - 1] }
    }
}

# Epic's usual place is Program Files, where Windows may not let this account write (nor the mod, which builds its files there).
function Enable-Write([string]$dir) {
    $me = [Security.Principal.WindowsIdentity]::GetCurrent()
    if ($Install -and ([Security.Principal.WindowsPrincipal]$me).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        # Run as an administrator, who may write everywhere, while the game won't be: so every user of this PC may, as in Steam's own folders.
        Say 'Run as an administrator: every user of this PC gets the right to change files in the game''s folder, as in Steam''s own folders.'
        Start-Process icacls.exe -ArgumentList ('"{0}" /grant "*S-1-5-32-545:(OI)(CI)M"' -f $dir) -Wait -WindowStyle Hidden
    }
    $probe = Join-Path $dir 'coop_write_test.tmp'
    $can = { try { [IO.File]::WriteAllText($probe, ''); [IO.File]::Delete($probe); $true } catch { $false } }
    if (& $can) { return }
    if (-not $Install) { throw ('Windows does not let your account change files in {0}. Run Install.cmd from the download again.' -f $dir) }
    Say 'Windows does not let your account change files in the game''s folder yet. It asks you now whether it may, from here on...'
    try {
        Start-Process icacls.exe -ArgumentList ('"{0}" /grant "*{1}:(OI)(CI)M"' -f $dir, $me.User.Value) -Verb RunAs -Wait -WindowStyle Hidden
    } catch { }
    if (-not (& $can)) { throw ('the mod needs to change files in {0}, and Windows still does not allow it' -f $dir) }
}

# This copy of the game while it runs. Microsoft Office has an ai.exe too, so the name isn't enough; one whose path can't be read counts.
function Get-Running([string]$dir) {
    $session = [Diagnostics.Process]::GetCurrentProcess().SessionId
    Get-Process -Name AI -ErrorAction SilentlyContinue |
        Where-Object { $_.Path -eq (Join-Path $dir 'AI.exe') -or (-not $_.Path -and $_.SessionId -eq $session) } | Select-Object -First 1
}

# A note tells the mod that this start is a co-op one: Epic's launcher can't pass "-coop" on, and Steam asks the player about it each time.
# It is good for ten minutes, and gone once the game is up.
function Start-Game([string]$store, [string]$dir) {
    [IO.File]::WriteAllText((Join-Path $dir 'coop\start_coop'), "-coop`r`n")
    if ($store -ne 'Epic') { Start-Process ('steam://rungameid/' + $SteamGame); return }
    $own = @(Get-EpicShortcuts | Where-Object { $_.dir -eq $dir })
    $list = Get-EpicList
    if ($own) { Start-Process $own[0].url }
    elseif ($list -and (Test-Path -LiteralPath $list)) { Start-Process ('com.epicgames.launcher://apps/{0}?action=launch' -f $EpicGame) }
    else { Start-Process ('com.epicgames.launcher://apps/{0}?action=launch&silent=true' -f ($EpicGame -replace ':', '%3A')) }    # (as each launcher writes it)
}

# ---- files -----------------------------------------------------------------------------------------------------------

function Clear-Flags([string]$path) {    # read-only or hidden, as a copied file can be: Windows won't write over it
    if (Test-Path -LiteralPath $path) { $item = Get-Item -LiteralPath $path -Force; if ([int]$item.Attributes -band 7) { $item.Attributes = 'Normal' } }
}

# Moves a file over another in one step: when it fails, the old one is still there. (Move-Item takes that away first.)
function Move-Over([string]$from, [string]$to) { Clear-Flags $to; [Microsoft.VisualBasic.FileIO.FileSystem]::MoveFile($from, $to, $true) }

function Test-Free([string]$path) {    # not there, or no program has it open
    if (-not (Test-Path -LiteralPath $path)) { return $true }
    try { [IO.File]::Open($path, 'Open', 'ReadWrite', 'None').Close(); return $true } catch { return $false }
}

# Copies a file and waits until it is on the disk, so that a power cut right after an update leaves no empty files.
function Copy-ToDisk([string]$from, [string]$to) {
    Clear-Flags $to
    [IO.File]::Copy($from, $to, $true)
    Clear-Flags $to
    $file = [IO.File]::Open($to, 'Open', 'ReadWrite')
    try { $file.Flush($true) } finally { $file.Close() }
}

function Get-Sum([string]$path) {    # (Get-FileHash can't be found when PowerShell 7 started this one)
    $file = [IO.File]::OpenRead($path)
    try { [BitConverter]::ToString((New-Object Security.Cryptography.SHA256CryptoServiceProvider).ComputeHash($file)).Replace('-', '').ToLowerInvariant() } finally { $file.Close() }
}

# A build's list of its own files, coop\build.json: { build, edition, files: [ { path, size, sha256 } ] }. Only the mod's files can be in it.
function Read-Build([string]$dir) {
    $path = Join-Path $dir 'coop\build.json'
    if (-not (Test-Path -LiteralPath $path)) { return $null }
    $b = Get-Content -LiteralPath $path -Raw -Encoding UTF8 | ConvertFrom-Json
    foreach ($f in $b.files) {
        if ($f.path -ne 'dxgi.dll' -and ($f.path -notmatch '^coop/[^:\\]+$' -or $f.path -match '(^|/)\.\.?(/|$)')) { throw ('the build lists a file outside the mod: {0}' -f $f.path) }
    }
    return $b
}

function Get-Place([string]$dir, $file) { Join-Path $dir (([string]$file.path) -replace '/', '\') }

function Test-Whole([string]$dir, $build) {    # what is wrong with a build's files, or nothing
    foreach ($f in $build.files) {
        $path = Get-Place $dir $f
        if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { return ('{0} is missing' -f $f.path) }
        if ((Get-Item -LiteralPath $path -Force).Length -ne $f.size -or (Get-Sum $path) -ne $f.sha256) { return ('{0} is damaged' -f $f.path) }
    }
    return ''
}

function Test-CoopDll([string]$path) {    # a dxgi.dll is this mod's, or no DLL at all, and not another mod's (ReShade uses the same name)
    $data = [IO.File]::ReadAllBytes($path)
    if ($data.Length -lt 2 -or $data[0] -ne 0x4D -or $data[1] -ne 0x5A) { return $true }
    return [Text.Encoding]::GetEncoding(28591).GetString($data).Contains('A:I Co-op')
}

# Puts a build from the folder $from into the game: all of it, or nothing.
function Copy-Build([string]$from, [string]$dir) {
    $new = Read-Build $from
    if (-not $new) { throw 'the download is not complete: unzip all of it, then run Install.cmd again' }
    $wrong = Test-Whole $from $new
    if ($wrong) { throw ('the download is not whole ({0}). A virus scanner may have taken the file; otherwise download it again' -f $wrong) }
    $here = $from.TrimEnd('\') -eq $dir                   # (unzipped straight into the game's folder)
    $old = $null
    try { $old = Read-Build $dir } catch { }
    if (-not $here) {
        $todo = @($new.files | Where-Object {
                $path = Get-Place $dir $_
                -not (Test-Path -LiteralPath $path) -or (Get-Item -LiteralPath $path -Force).Length -ne $_.size -or (Get-Sum $path) -ne $_.sha256
            })
        foreach ($f in $todo) {
            $path = Get-Place $dir $f
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $path) | Out-Null
            Copy-ToDisk (Get-Place $from $f) ($path + '.new')
            Unblock-File -LiteralPath ($path + '.new')
        }
        $held = @($todo | ForEach-Object { Get-Place $dir $_ })
        foreach ($path in $held) { Clear-Flags $path }
        for ($n = 0; ; $n++) {    # (a virus scanner looks at a new file for a moment)
            $held = @($held | Where-Object { -not (Test-Free $_) -or -not (Test-Free ($_ + '.new')) })
            if (-not $held) { break }
            if ($n -ge 10) { throw ('another program is using {0}: close it, then try again' -f $held[0]) }
            Start-Sleep -Seconds 1
        }
        foreach ($f in $todo) { if (-not (Test-Path -LiteralPath ((Get-Place $dir $f) + '.new'))) { throw ('{0} is gone again: a virus scanner may have taken it. Allow it there' -f $f.path) } }
        # From here until the new list is in place there is no whole build here, and the game isn't started on what there is.
        $list = Join-Path $dir 'coop\build.json'
        if (Test-Path -LiteralPath $list) { Clear-Flags $list; [IO.File]::Delete($list) }
        foreach ($f in $todo) { $path = Get-Place $dir $f; Move-Over ($path + '.new') $path }
    }
    $names = @($new.files | ForEach-Object { [string]$_.path })
    if ($old) { foreach ($f in $old.files) { if ($names -notcontains $f.path) { Remove-One (Get-Place $dir $f) } } }
    if (-not $here) { Copy-ToDisk (Join-Path $from 'coop\build.json') (Join-Path $dir 'coop\build.json') }
    Get-ChildItem -LiteralPath (Join-Path $dir 'coop') -Recurse -File -Force | Where-Object { $_.Name -like '*.new' } | ForEach-Object { Remove-One $_.FullName }    # (of an update that broke off)
    return $new
}

function Remove-One([string]$path) {
    if (-not (Test-Path -LiteralPath $path)) { return }
    try { Clear-Flags $path; Remove-Item -LiteralPath $path -Recurse -Force } catch { Say ('  could not remove {0}: {1}' -f $path, $_.Exception.Message) }
}

# What the closed test's version had and this one doesn't.
function Remove-Old([string]$dir) {
    $coop = Join-Path $dir 'coop'
    if (-not (Test-Path -LiteralPath (Join-Path $coop 'coop_patches'))) { return }
    foreach ($name in 'coop_patches', 'coop_sfx', 'DATA', 'relay_gen', 'coop_key.txt', 'remote.json', 'pull_coop.ps1', 'pull_package.py', 'pull.log', 'pull.lock', 'pull_state.json', 'pull_state_win.json') {
        Remove-One (Join-Path $coop $name)
    }
    Remove-One (Join-Path $dir 'Alien Isolation Co-op.url')
    Remove-One (Join-Path $dir 'README_COOP.txt')
    Remove-Shortcuts $dir @('Alien Isolation Co-op (auto-update).lnk', 'Alien Isolation Co-op (Epic, auto-update).lnk')
}

function Get-Shortcut([string]$path) {    # (WScript.Shell, the usual way, can't do letters that Windows' own code page hasn't)
    (New-Object -ComObject Shell.Application).NameSpace((Split-Path -Parent $path)).ParseName((Split-Path -Leaf $path)).GetLink
}

function Remove-Shortcuts([string]$dir, [string[]]$names) {    # those that start this copy
    foreach ($name in $names) {
        $path = Join-Path ([Environment]::GetFolderPath('Desktop')) $name
        if (-not (Test-Path -LiteralPath $path)) { continue }
        $to = ''
        try { $to = [string](Get-Shortcut $path).Path } catch { }    # (none: a damaged one, as a power cut leaves it)
        if (-not $to -or $to.StartsWith($dir + '\', [StringComparison]::OrdinalIgnoreCase)) { Remove-One $path }
    }
}

function New-Shortcut([string]$store, [string]$dir) {
    $path = Join-Path ([Environment]::GetFolderPath('Desktop')) $Shortcuts[$store]
    [IO.File]::WriteAllBytes($path, @())
    $link = Get-Shortcut $path
    $link.Path = Join-Path $dir 'coop\coop_play.cmd'
    $link.WorkingDirectory = Join-Path $dir 'coop'
    $link.Description = 'Alien: Isolation co-op: looks for a newer build, then starts the game'
    $link.SetIconLocation((Join-Path $dir 'AI.exe'), 0)
    $link.Save()
}

# ---- newer builds, from the mod's releases on GitHub -----------------------------------------------------------------

function Get-Newest {    # the number of the newest one: /latest leads on to .../tag/build-<n>
    $request = [Net.HttpWebRequest]::Create($Releases + '/latest')
    $request.Method = 'HEAD'
    $request.AllowAutoRedirect = $false
    $request.UserAgent = 'alien-isolation-coop'
    $request.Timeout = 10000
    $response = $request.GetResponse()
    try { $to = [string]$response.Headers['Location'] } finally { $response.Close() }
    if ($to -notmatch '/tag/build-(\d+)$') { throw 'GitHub names no newest build' }
    return [int]$Matches[1]
}

# Gets the newest build if it is newer than this one, or if this one isn't whole; without $newer, this one again if it isn't whole.
function Update-Mod([string]$dir, $installed, [bool]$newer) {
    $had = 0
    $edition = ''
    if ($installed) { $had = [int]$installed.build; $edition = [string]$installed.edition }
    elseif (Test-Path -LiteralPath (Join-Path $dir 'coop\reports.txt')) { $edition = 'telemetry' }
    $wrong = 'nothing is installed'
    if ($installed) { $wrong = Test-Whole $dir $installed }
    if (-not $newer -and -not $wrong) { return $installed }
    $newest = $had
    if ($newer -or -not $had) { $newest = Get-Newest }
    if ($newest -le $had -and -not $wrong) { Say ('build {0} is the newest' -f $had); return $installed }
    if ($wrong) { Say ('build {0} is not whole here ({1}): getting build {2}' -f $had, $wrong, $newest) } else { Say ('getting build {0} (you have {1})...' -f $newest, $had) }
    $work = Join-Path $dir 'coop\update'
    Remove-One $work
    New-Item -ItemType Directory -Force -Path $work | Out-Null
    try {
        $name = 'alien-isolation-coop-{0}{1}.zip' -f $newest, $(if ($edition) { '-' + $edition })
        $client = New-Object Net.WebClient
        $client.Headers.Add('User-Agent', 'alien-isolation-coop')
        $client.DownloadFile(('{0}/download/build-{1}/{2}' -f $Releases, $newest, $name), (Join-Path $work $name))
        [IO.Compression.ZipFile]::ExtractToDirectory((Join-Path $work $name), (Join-Path $work 'build'))
        $new = Copy-Build (Join-Path $work 'build') $dir
    } finally { Remove-One $work }
    Say ('build {0} is installed' -f $new.build)
    return $new
}

# ---- what the player asked for ---------------------------------------------------------------------------------------

# The player's own settings, coop\coop.ini, which no update changes: a build has them under another name.
function Add-Settings([string]$dir) {
    $path = Join-Path $dir 'coop\coop.ini'
    if ((Test-Path -LiteralPath $path) -or (Test-Path -LiteralPath (Join-Path $dir 'coop.ini'))) { return }
    [IO.File]::Copy((Join-Path $dir 'coop\coop.default.ini'), $path)
}

function Read-Setting([string]$dir, [string]$name, [string]$default) {
    $path = Join-Path $dir 'coop\coop.ini'
    if (-not (Test-Path -LiteralPath $path)) { return $default }
    foreach ($line in Get-Content -LiteralPath $path) { if ($line -match ('^\s*' + $name + '\s*=\s*(.*?)\s*$')) { return $Matches[1] } }
    return $default
}

function Set-Reports([string]$dir) {    # the telemetry edition's question
    $path = Join-Path $dir 'coop\reports.txt'
    $answer = $Reports
    if (-not $answer -and (Test-Path -LiteralPath $path)) { return }
    if (-not $answer) {
        Say ''
        Say 'This is the edition with telemetry: it can send the mod''s log to its developers, so that they can find out what went wrong.'
        Say 'The log says which level you play, what the players and the characters do, errors and crashes. It has no names, no accounts, no'
        Say 'lobby codes and no voice. You can read it in coop\logs. To change your answer later, write yes or no in coop\reports.txt: it counts'
        Say 'from the next start of the game.'
        do { $answer = (Read-Host 'Send it? (yes / no)').Trim().ToLowerInvariant() } while ($answer -notmatch '^(y|yes|n|no)$')
        $answer = @{ y = 'yes'; n = 'no' }[$answer.Substring(0, 1)]
    }
    [IO.File]::WriteAllText($path, $answer + "`r`n")
}

function Install-Mod([string]$store, [string]$dir) {
    Say ('Alien: Isolation ({0}) is in {1}' -f $store, $dir)
    $build = Copy-Build (Split-Path -Parent (Split-Path -Parent $PSCommandPath)) $dir
    Remove-Old $dir
    Add-Settings $dir
    if ($build.edition -eq 'telemetry') { Set-Reports $dir } else { Remove-One (Join-Path $dir 'coop\reports.txt') }
    $start = '"{0}" on your desktop' -f ($Shortcuts[$store] -replace '\.lnk$', '')
    try { New-Shortcut $store $dir } catch { $start = Join-Path $dir 'coop\coop_play.cmd'; Say ('  no shortcut on your desktop: ' + $_.Exception.Message) }
    Say ''
    Say ('Build {0} is installed. Play with {1}: it starts the game in co-op.' -f $build.build, $start)
    Say ('Started from {0} as usual, the game stays as it was.' -f $store)
}

function Remove-Mod([string]$dir) {
    $dll = Join-Path $dir 'dxgi.dll'
    if (Test-Path -LiteralPath $dll) {
        if (Test-CoopDll $dll) { Remove-One $dll } else { Say 'left dxgi.dll where it is: it is not this mod''s (another one uses that name too)' }
    }
    Remove-Shortcuts $dir (@($Shortcuts.Values) + @('Alien Isolation Co-op (auto-update).lnk', 'Alien Isolation Co-op (Epic, auto-update).lnk'))
    [Environment]::CurrentDirectory = $env:TEMP           # Windows won't delete a folder that a program is working in
    Set-Location -LiteralPath $env:TEMP
    Remove-One (Join-Path $dir 'coop')
    if ((Test-Path -LiteralPath (Join-Path $dir 'coop')) -or ((Test-Path -LiteralPath $dll) -and (Test-CoopDll $dll))) { throw 'not all of it could be removed: close the programs that use it, then run this again' }
    Say 'The mod is out. The game''s own files were never changed, so Alien: Isolation is as it was.'
}

$lock = $null
try {
    $found = @(Find-Games $Game)
    if (-not $Install) { $with = @($found | Where-Object { Test-Path -LiteralPath (Join-Path $_.dir 'coop') }); if ($with) { $found = $with } }
    $picked = Select-Game $found
    $dir = $picked.dir
    $store = $picked.store
    if (-not $Remove -and -not $store) { throw ('the mod works with the Steam and the Epic version of Alien: Isolation, and the one in {0} is neither' -f $dir) }
    if (-not $Remove) { Enable-Write $dir }
    $coop = Join-Path $dir 'coop'
    New-Item -ItemType Directory -Force -Path $coop | Out-Null
    try { $lock = [IO.File]::Open((Join-Path $coop 'update.lock'), 'OpenOrCreate', 'ReadWrite', 'None') }
    catch [IO.IOException] { throw 'the mod is being installed or updated in another window already' }    # (a shortcut that was clicked twice)
    if ($Remove) {
        if (Get-Running $dir) { throw 'close Alien: Isolation first (its files are in use)' }
        $lock.Close()                                     # (it is in the folder that goes)
        Remove-Mod $dir
        exit 0
    }
    if ($Play) {
        $LogFile = Join-Path $coop 'logs\update.log'
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $LogFile) | Out-Null
        if ((Test-Path -LiteralPath $LogFile) -and (Get-Item -LiteralPath $LogFile).Length -gt 256KB) { [IO.File]::Delete($LogFile) }
    }
    if (Get-Running $dir) {
        if ($Play) { Say 'the game is running already'; exit 0 }
        throw 'close Alien: Isolation first (its files are in use)'
    }
    $dll = Join-Path $dir 'dxgi.dll'
    if ((Test-Path -LiteralPath $dll) -and -not (Test-CoopDll $dll)) {
        throw ('{0} belongs to another mod (ReShade uses that name, for example), and this one needs the name. Move that file somewhere else, then try again.' -f $dll)
    }
    if ($Install) { Install-Mod $store $dir; exit 0 }

    $installed = $null
    try { $installed = Read-Build $dir } catch { Say ('  ' + $_.Exception.Message) }
    try { $installed = Update-Mod $dir $installed ($Update -or (Read-Setting $dir 'auto_update' '1') -notmatch '^0\b') }
    catch {
        if (-not $Play) { throw }
        Say ('no update: ' + $_.Exception.Message)
        try { $installed = Read-Build $dir } catch { $installed = $null }    # (what is there now)
    }
    if ($Play) {
        $wrong = 'nothing is installed'
        if ($installed) { $wrong = Test-Whole $dir $installed }
        if ($wrong) { throw ('the mod is not whole here ({0}), so the game was not started. A virus scanner may have taken a file: allow it there. Then try again.' -f $wrong) }
        Add-Settings $dir
        $lock.Close()
        Say ('starting Alien: Isolation in co-op (build {0}) through {1}...' -f $installed.build, $store)
        Start-Game $store $dir
        Start-Sleep -Seconds 3                            # (time to read it)
    }
} catch {
    Say ('!! ' + $_.Exception.Message)
    if ($lock) { $lock.Close() }                          # (the player may try again while this window still stands)
    if ($Play) { Start-Sleep -Seconds 20 }
    exit 1
} finally { if ($lock) { $lock.Close() } }
