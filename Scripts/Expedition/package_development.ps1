<#
Build the Win64 Development expedition package from the current local workspace.
Use -PlanOnly to check map inputs and see the UAT arguments without building.
The selected maps cover the main menu, loading, LAN lobby, run, and production room templates.
An archive by itself is not evidence of two-device gameplay.
#>
param(
    [Parameter(Mandatory = $true)]
    [ValidatePattern('^[A-Za-z0-9][A-Za-z0-9_-]{0,63}$')]
    [string]$Label,
    [string]$EngineRoot = 'C:/Program Files/Epic Games/UE_5.8',
    [switch]$PlanOnly,
    [switch]$EditorAlreadyBuilt,
    [ValidateSet('Development', 'Shipping')][string]$Configuration = 'Development'
)

$ErrorActionPreference = 'Stop'
$projectRoot = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$project = Join-Path $projectRoot 'test_25d.uproject'
$uat = (Resolve-Path (Join-Path $EngineRoot 'Engine/Build/BatchFiles/RunUAT.bat')).Path
$evidence = Join-Path $projectRoot "Saved/ExpeditionValidation/$Label"
$archive = Join-Path $evidence 'Archive'
$maps = @(
    '/Game/levels/MainMenu'
    '/Game/levels/LoadMenu'
    '/Game/levels/L_Sanctuary'
    '/Game/levels/RoomLobby'
    '/Game/RoguelikeGeneration/Maps/L_RoguelikeRun'
)
foreach ($room in 'Boss', 'Elite', 'Merchant', 'Rest', 'Treasure', 'CombatA', 'CombatB', 'CombatC', 'CombatD', 'CombatE') {
    $maps += "/Game/RoguelikeGeneration/Rooms/L_Floor_$room"
}
foreach ($map in $maps) {
    $localMap = Join-Path (Join-Path $projectRoot 'Content') ($map.Substring(6) + '.umap')
    if (-not (Test-Path -LiteralPath $localMap -PathType Leaf)) {
        throw "Missing map input: $map"
    }
}
# These packages are loaded from C++ strings, soft references or travel options.
# The level dependency graph alone cannot guarantee that the cooker requests them.
$runtimePackages = @(
    '/Game/BluePrints/Characters/Stander/BP_StanderGameMode'
    '/Game/BluePrints/Characters/SwordShield/BP_SwordShieldGameMode'
    '/Game/RoguelikeGeneration/Gameplay/BP_DungeonRunGameMode'
    '/Game/BluePrints/Characters/StoneGolem/BP_StoneGolemElite'
    '/Game/BluePrints/Characters/Grux/Expansion/BP_GruxBoss'
    '/Game/RPGHeroSquad/Mesh/Character/SK_RPGHeroPolyart'
    '/Game/RPGHeroSquad/Animation/RPGHero/Anim_Idle_RPGHero'
    '/Game/RPGHeroSquad/Mesh/Character/SK_TinyHeroPolyart'
    '/Game/RPGHeroSquad/Mesh/Character/SK_TinyHeroGirlPolyart'
    '/Game/RPGHeroSquad/Animation/TinyHero/Anim_Idle_Normal_TinyHero'
    '/Game/RPGHeroSquad/Mesh/Character/SK_DogPolyart'
    '/Game/RPGHeroSquad/Animation/AnimalHero/Anim_Idle_Battle_AnimalHero'
    '/Game/Assets/Dungeon/SM_Block4x4x1'
    '/Game/Assets/Dungeon/Beacon/SM_Pillar'
    '/Game/Assets/Effects/Fire/NS_Fire'
    '/Game/Assets/Dungeon/SM_Block_1x1x1'
    '/Game/Assets/Dungeon/Beacon/SM_Beacon'
    '/Game/StoneGolem/Mesh/SM_StoneGolem_Hammer'
    '/Game/Assets/Pickups/HealthCrystal/SM_HealthCrystal'
    '/Game/Assets/UI/Borders/BorderLarge_BG/T_Border_Large_BG_png'
)
$runtimePackages += Get-Content -Encoding UTF8 (Join-Path $PSScriptRoot 'camp_scenery_packages.txt')
$runtimePackages = @($runtimePackages | Select-Object -Unique)
foreach ($package in $runtimePackages) {
    $localAsset = Join-Path (Join-Path $projectRoot 'Content') ($package.Substring(6) + '.uasset')
    if (-not (Test-Path -LiteralPath $localAsset -PathType Leaf)) {
        throw "Missing runtime asset: $package"
    }
}
# Cook output goes to disk so UAT can stage it without reading a Zen cooked-output oplog.
# Shader and texture DDC still use the engine's normal cache settings.
# The editor-only MCP listener can collide with another local UE process and is unnecessary for Cook.
$cookOptions = "-package=$($runtimePackages -join '+') -SkipZenStore -DisablePlugins=SOMOLMCP"
$uatArguments = @(
    'BuildCookRun', "-project=$project", '-platform=Win64', "-clientconfig=$Configuration",
    '-build', '-cook', '-stage', '-pak', '-iostore', '-archive', "-archivedirectory=$archive",
    "-map=$($maps -join '+')", "-AdditionalCookerOptions=$cookOptions",
    '-noP4', '-unattended', '-utf8output'
)
# A coordinator that built the matching editor separately can keep it open for read-only automation.
if ($EditorAlreadyBuilt) {
    $editorModule = Join-Path $projectRoot 'Binaries/Win64/UnrealEditor-test_25d.dll'
    if (-not (Test-Path -LiteralPath $editorModule -PathType Leaf)) {
        throw "Prebuilt editor module missing: $editorModule"
    }
    $uatArguments += '-skipbuildeditor'
}
if ($PlanOnly) {
    $uat
    $uatArguments
    return
}
if (Test-Path -LiteralPath $evidence) {
    throw "Use a new evidence label; already exists: $evidence"
}
New-Item -ItemType Directory -Path $evidence | Out-Null
($uatArguments | ConvertTo-Json) | Set-Content -Encoding UTF8 -LiteralPath (Join-Path $evidence 'arguments.json')
$log = Join-Path $evidence 'uat.log'
Write-Output "UAT output: $log"
# Native stderr is part of the UAT log. Its exit code and the archived executable determine the result.
$ErrorActionPreference = 'Continue'
& $uat @uatArguments > $log 2>&1
$uatExit = $LASTEXITCODE
$ErrorActionPreference = 'Stop'
$game = Join-Path $archive 'Windows/test_25d.exe'
$hasExecutable = Test-Path -LiteralPath $game -PathType Leaf
$containers = @(Get-ChildItem -LiteralPath (Join-Path $archive 'Windows/test_25d/Content/Paks') -File -ErrorAction SilentlyContinue)
$extensions = @($containers | ForEach-Object Extension)
$complete = ($uatExit -eq 0) -and $hasExecutable -and ('.utoc' -in $extensions) -and ('.ucas' -in $extensions) -and ('.pak' -in $extensions)
[pscustomobject]@{
    Configuration = $Configuration
    UatExit = $uatExit
    ArchiveComplete = $complete
    GameExecutable = $hasExecutable
    Containers = @($containers | Select-Object Name,Length)
} | ConvertTo-Json -Depth 4 | Set-Content -Encoding UTF8 -LiteralPath (Join-Path $evidence 'package-result.json')
if (-not $complete) {
    throw "Package failed or archive incomplete (UAT $uatExit); see $log"
}
Write-Output "Packaged Win64 $Configuration game: $game"
