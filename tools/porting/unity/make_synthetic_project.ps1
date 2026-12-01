# Unity 포팅 시험용 프로젝트를 Unity 직렬화 형식(YAML·.meta)으로 직접 만든다 (Unity 설치·라이선스 불필요).
# 내용: 텍스처(일반·노멀·스프라이트 시트), FBX 모델 2개(머티리얼 리맵), Standard 머티리얼 3개, 중첩 모델 프리팹, 씬 1개.
#   tools/porting/unity/make_synthetic_project.ps1 [-Out C:\Temp\CEPortTest\UnitySynth]
param([string]$Out = "C:\Temp\CEPortTest\UnitySynth")
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $PSScriptRoot))
$utf8 = [Text.UTF8Encoding]::new($false)
function W($rel, $text) {
    $p = Join-Path $Out $rel
    New-Item -ItemType Directory -Force (Split-Path $p) | Out-Null
    [IO.File]::WriteAllText($p, ($text -replace "`r`n", "`n"), $utf8)
}
# Unity Quaternion.Euler(x, y, z) = Ry * Rx * Rz
function Q([double]$x, [double]$y, [double]$z) {
    $r = [Math]::PI / 360.0
    $sx = [Math]::Sin($x * $r); $cx = [Math]::Cos($x * $r)
    $sy = [Math]::Sin($y * $r); $cy = [Math]::Cos($y * $r)
    $sz = [Math]::Sin($z * $r); $cz = [Math]::Cos($z * $r)
    # qy*qx
    $ax = $cy * $sx; $ay = $sy * $cx; $az = -$sy * $sx; $aw = $cy * $cx
    # (qy*qx)*qz
    $qx = $ax * $cz + $ay * $sz; $qy = $ay * $cz - $ax * $sz; $qz = $aw * $sz + $az * $cz; $qw = $aw * $cz - $az * $sz
    $f = [Globalization.CultureInfo]::InvariantCulture
    return "{x: $($qx.ToString('0.#######', $f)), y: $($qy.ToString('0.#######', $f)), z: $($qz.ToString('0.#######', $f)), w: $($qw.ToString('0.#######', $f))}"
}
if (Test-Path $Out) { Remove-Item -Recurse -Force $Out }
New-Item -ItemType Directory -Force "$Out\ProjectSettings" | Out-Null
W "ProjectSettings/ProjectVersion.txt" "m_EditorVersion: 6000.0.0f1`n"

$G = @{
    brick = "a1000000000000000000000000000001"; brickN = "a1000000000000000000000000000002"; hero = "a1000000000000000000000000000003"
    rock = "b2000000000000000000000000000001"; bot = "b2000000000000000000000000000002"
    mBrick = "c3000000000000000000000000000001"; mGold = "c3000000000000000000000000000002"; mRed = "c3000000000000000000000000000003"
    prefab = "d4000000000000000000000000000001"; scene = "e5000000000000000000000000000001"; script = "f6000000000000000000000000000001"
}
Copy-Item "$root\Samples\BotShowcase\Content\source\textures\Brick_BaseColor.png" (New-Item -ItemType Directory -Force "$Out\Assets\Textures").FullName
Copy-Item "$root\Samples\BotShowcase\Content\source\textures\Brick_Normal.png" "$Out\Assets\Textures\"
New-Item -ItemType Directory -Force "$Out\Assets\Sprites","$Out\Assets\Models","$Out\Assets\Materials","$Out\Assets\Prefabs","$Out\Assets\Scenes","$Out\Assets\Scripts" | Out-Null
Copy-Item "$root\Samples\BotShowcase\Content\source\2d\Hero.png" "$Out\Assets\Sprites\"
Copy-Item "$root\Samples\BotShowcase\Content\source\Rock.fbx","$root\Samples\BotShowcase\Content\source\Bot.fbx" "$Out\Assets\Models\"
foreach ($d in "Textures","Sprites","Models","Materials","Prefabs","Scenes","Scripts") { W "Assets/$d.meta" "fileFormatVersion: 2`nguid: 9$('{0:x31}' -f $d.GetHashCode())`nfolderAsset: yes`n" }

function TexMeta($guid, $type, $srgb, $extra) {
@"
fileFormatVersion: 2
guid: $guid
TextureImporter:
  internalIDToNameTable: []
  externalObjects: {}
  serializedVersion: 13
  mipmaps:
    mipMapMode: 0
    enableMipMap: 1
    sRGBTexture: $srgb
    linearTexture: 0
  textureSettings:
    serializedVersion: 2
    filterMode: 1
    aniso: 1
  textureType: $type
  spriteMode: 0
  spritePixelsToUnits: 100
  spriteBorder: {x: 0, y: 0, z: 0, w: 0}
  spritePivot: {x: 0.5, y: 0.5}
  spriteSheet:
    serializedVersion: 2
    sprites: []
    outline: []
$extra
"@
}
W "Assets/Textures/Brick_BaseColor.png.meta" (TexMeta $G.brick 0 1 "")
W "Assets/Textures/Brick_Normal.png.meta" (TexMeta $G.brickN 1 0 "")
# 스프라이트 시트 16x16 8칸 (Unity rect 는 왼쪽 아래 원점)
$sprites = ""; $names = ""
for ($i = 0; $i -lt 8; $i++) {
    $id = 21300000 + 1000 + $i
    $sprites += @"
    - serializedVersion: 2
      name: Hero_$i
      rect:
        serializedVersion: 2
        x: $($i * 16)
        y: 0
        width: 16
        height: 16
      alignment: 7
      pivot: {x: 0.5, y: 0}
      border: {x: 0, y: 0, z: 0, w: 0}
      outline: []
      physicsShape: []
      tessellationDetail: -1
      bones: []
      spriteID: 5e97eb03825dee720800000000000000
      internalID: $id
      vertices: []
      indices:
      edges: []
      weights: []

"@
    $names += "  - first:`n      213: $id`n    second: Hero_$i`n"
}
W "Assets/Sprites/Hero.png.meta" @"
fileFormatVersion: 2
guid: $($G.hero)
TextureImporter:
  internalIDToNameTable:
$names  externalObjects: {}
  serializedVersion: 13
  mipmaps:
    sRGBTexture: 1
  textureSettings:
    serializedVersion: 2
    filterMode: 0
  textureType: 8
  spriteMode: 2
  spritePixelsToUnits: 16
  spritePivot: {x: 0.5, y: 0.5}
  spriteSheet:
    serializedVersion: 2
    sprites:
$sprites    outline: []
  spritePackingTag:
"@

W "Assets/Models/Rock.fbx.meta" @"
fileFormatVersion: 2
guid: $($G.rock)
ModelImporter:
  serializedVersion: 22200
  internalIDToNameTable: []
  externalObjects: {}
  materials:
    materialImportMode: 2
  meshes:
    globalScale: 1
    useFileScale: 1
"@
W "Assets/Models/Bot.fbx.meta" @"
fileFormatVersion: 2
guid: $($G.bot)
ModelImporter:
  serializedVersion: 22200
  internalIDToNameTable: []
  externalObjects:
  - first:
      type: UnityEngine:Material
      assembly: UnityEngine.CoreModule
      name: Bot_Accent
    second: {fileID: 2100000, guid: $($G.mGold), type: 2}
  materials:
    materialImportMode: 2
  meshes:
    globalScale: 1
    useFileScale: 1
"@

function Mat($name, $guid, $texEnvs, $floats, $colors, $keywords) {
    W "Assets/Materials/$name.mat.meta" "fileFormatVersion: 2`nguid: $guid`nNativeFormatImporter:`n  mainObjectFileID: 2100000`n"
    W "Assets/Materials/$name.mat" @"
%YAML 1.1
%TAG !u! tag:unity3d.com,2011:
--- !u!21 &2100000
Material:
  serializedVersion: 8
  m_ObjectHideFlags: 0
  m_Name: $name
  m_Shader: {fileID: 46, guid: 0000000000000000f000000000000000, type: 0}
  m_ValidKeywords:$keywords
  m_InvalidKeywords: []
  m_SavedProperties:
    serializedVersion: 3
    m_TexEnvs:
$texEnvs    m_Ints: []
    m_Floats:
$floats    m_Colors:
$colors  m_BuildTextureStacks: []
"@
}
function TexEnv($n, $guid, $sx = 1, $sy = 1) {
    $ref = if ($guid) { "{fileID: 2800000, guid: $guid, type: 3}" } else { "{fileID: 0}" }
    return "    - ${n}:`n        m_Texture: $ref`n        m_Scale: {x: $sx, y: $sy}`n        m_Offset: {x: 0, y: 0}`n"
}
Mat "M_Brick" $G.mBrick ((TexEnv "_BumpMap" $G.brickN) + (TexEnv "_EmissionMap" "") + (TexEnv "_MainTex" $G.brick 2 2)) `
    "    - _BumpScale: 1`n    - _Glossiness: 0.25`n    - _Metallic: 0`n" "    - _Color: {r: 1, g: 1, b: 1, a: 1}`n    - _EmissionColor: {r: 0, g: 0, b: 0, a: 1}`n" " []"
Mat "M_Gold" $G.mGold ((TexEnv "_BumpMap" "") + (TexEnv "_MainTex" "")) `
    "    - _Glossiness: 0.8`n    - _Metallic: 1`n" "    - _Color: {r: 1, g: 0.78, b: 0.3, a: 1}`n    - _EmissionColor: {r: 0.3, g: 0.1, b: 0, a: 1}`n" "`n  - _EMISSION"
Mat "M_Red" $G.mRed (TexEnv "_MainTex" "") "    - _Glossiness: 0.5`n    - _Metallic: 0`n" "    - _Color: {r: 0.8, g: 0.15, b: 0.12, a: 1}`n" " []"

W "Assets/Scripts/Spinner.cs" "using UnityEngine; public class Spinner : MonoBehaviour { public float speed = 90; void Update() { transform.Rotate(0, speed * Time.deltaTime, 0); } }`n"
W "Assets/Scripts/Spinner.cs.meta" "fileFormatVersion: 2`nguid: $($G.script)`nMonoImporter:`n  serializedVersion: 2`n"

# 프리팹: 루트(상자 충돌체) + Rock.fbx 모델 인스턴스 자식 (중첩 프리팹 + stripped Transform)
$rootTr = "-8679921383154817045"; $rootGo = "919132149155446097"
W "Assets/Prefabs/RockProp.prefab.meta" "fileFormatVersion: 2`nguid: $($G.prefab)`nPrefabImporter:`n  externalObjects: {}`n"
W "Assets/Prefabs/RockProp.prefab" @"
%YAML 1.1
%TAG !u! tag:unity3d.com,2011:
--- !u!1 &1000000000000001
GameObject:
  m_ObjectHideFlags: 0
  serializedVersion: 6
  m_Component:
  - component: {fileID: 4000000000000001}
  - component: {fileID: 6500000000000001}
  m_Layer: 0
  m_Name: RockProp
  m_TagString: Untagged
  m_IsActive: 1
--- !u!4 &4000000000000001
Transform:
  m_ObjectHideFlags: 0
  m_GameObject: {fileID: 1000000000000001}
  serializedVersion: 2
  m_LocalRotation: {x: 0, y: 0, z: 0, w: 1}
  m_LocalPosition: {x: 0, y: 0, z: 0}
  m_LocalScale: {x: 1, y: 1, z: 1}
  m_ConstrainProportionsScale: 0
  m_Children:
  - {fileID: 4111111111111111}
  m_Father: {fileID: 0}
  m_LocalEulerAnglesHint: {x: 0, y: 0, z: 0}
--- !u!65 &6500000000000001
BoxCollider:
  m_ObjectHideFlags: 0
  m_GameObject: {fileID: 1000000000000001}
  m_Enabled: 1
  serializedVersion: 3
  m_Size: {x: 1.5, y: 1, z: 1.5}
  m_Center: {x: 0, y: 0.5, z: 0}
--- !u!1001 &7000000000000001
PrefabInstance:
  m_ObjectHideFlags: 0
  serializedVersion: 2
  m_Modification:
    serializedVersion: 3
    m_TransformParent: {fileID: 4000000000000001}
    m_Modifications:
    - target: {fileID: $rootTr, guid: $($G.rock), type: 3}
      propertyPath: m_LocalPosition.y
      value: 0.1
      objectReference: {fileID: 0}
    - target: {fileID: $rootTr, guid: $($G.rock), type: 3}
      propertyPath: m_LocalScale.x
      value: 1.2
      objectReference: {fileID: 0}
    - target: {fileID: $rootTr, guid: $($G.rock), type: 3}
      propertyPath: m_LocalScale.y
      value: 1.2
      objectReference: {fileID: 0}
    - target: {fileID: $rootTr, guid: $($G.rock), type: 3}
      propertyPath: m_LocalScale.z
      value: 1.2
      objectReference: {fileID: 0}
    - target: {fileID: $rootGo, guid: $($G.rock), type: 3}
      propertyPath: m_Name
      value: RockMesh
      objectReference: {fileID: 0}
    m_RemovedComponents: []
    m_RemovedGameObjects: []
    m_AddedGameObjects: []
    m_AddedComponents: []
  m_SourcePrefab: {fileID: 100100000, guid: $($G.rock), type: 3}
--- !u!4 &4111111111111111 stripped
Transform:
  m_CorrespondingSourceObject: {fileID: $rootTr, guid: $($G.rock), type: 3}
  m_PrefabInstance: {fileID: 7000000000000001}
  m_PrefabAsset: {fileID: 0}
"@

# 씬
$n = 0
$docs = [Collections.Generic.List[string]]::new()
$roots = [Collections.Generic.List[string]]::new()
function GO($name, $comps, $tag = "Untagged") {
    $c = ($comps | ForEach-Object { "  - component: {fileID: $_}" }) -join "`n"
    $script:docs.Add("--- !u!1 &$($comps[0] - 1)`nGameObject:`n  m_ObjectHideFlags: 0`n  serializedVersion: 6`n  m_Component:`n$c`n  m_Layer: 0`n  m_Name: $name`n  m_TagString: $tag`n  m_IsActive: 1")
}
function TR($id, $pos, $rot, $scale, $father = 0, $children = @()) {
    $ch = if ($children.Count) { "`n" + (($children | ForEach-Object { "  - {fileID: $_}" }) -join "`n") } else { " []" }
    $script:docs.Add("--- !u!4 &$id`nTransform:`n  m_ObjectHideFlags: 0`n  m_GameObject: {fileID: $($id - 1)}`n  serializedVersion: 2`n  m_LocalRotation: $rot`n  m_LocalPosition: $pos`n  m_LocalScale: $scale`n  m_ConstrainProportionsScale: 0`n  m_Children:$ch`n  m_Father: {fileID: $father}`n  m_LocalEulerAnglesHint: {x: 0, y: 0, z: 0}")
    if ($father -eq 0) { $script:roots.Add("  - {fileID: $id}") }
}
function Prim($id, $name, $mesh, $mat, $pos, $rot, $scale, $father = 0, $children = @()) {
    GO $name @($id, ($id + 10), ($id + 20))
    TR $id $pos $rot $scale $father $children
    $script:docs.Add("--- !u!33 &$($id + 10)`nMeshFilter:`n  m_ObjectHideFlags: 0`n  m_GameObject: {fileID: $($id - 1)}`n  m_Mesh: {fileID: $mesh, guid: 0000000000000000e000000000000000, type: 0}")
    $script:docs.Add("--- !u!23 &$($id + 20)`nMeshRenderer:`n  m_ObjectHideFlags: 0`n  m_GameObject: {fileID: $($id - 1)}`n  m_Enabled: 1`n  m_CastShadows: 1`n  m_Materials:`n  - {fileID: 2100000, guid: $mat, type: 2}`n  m_SortingOrder: 0")
}
$one = "{x: 1, y: 1, z: 1}"; $q0 = "{x: 0, y: 0, z: 0, w: 1}"
# 카메라 (-3,4,-9) → (0,0.5,0) 바라봄
GO "Main Camera" @(101, 111, 121) "MainCamera"
TR 101 "{x: -3, y: 4, z: -9}" (Q 20.25 18.43 0) $one
$docs.Add("--- !u!20 &111`nCamera:`n  m_ObjectHideFlags: 0`n  m_GameObject: {fileID: 100}`n  m_Enabled: 1`n  serializedVersion: 2`n  m_ClearFlags: 2`n  m_BackGroundColor: {r: 0.35, g: 0.5, b: 0.7, a: 0}`n  near clip plane: 0.3`n  far clip plane: 1000`n  field of view: 50`n  orthographic: 0`n  orthographic size: 5")
$docs.Add("--- !u!81 &121`nAudioListener:`n  m_ObjectHideFlags: 0`n  m_GameObject: {fileID: 100}`n  m_Enabled: 1")
GO "Sun" @(201, 211)
TR 201 "{x: 0, y: 3, z: 0}" (Q 50 -30 0) $one
$docs.Add("--- !u!108 &211`nLight:`n  m_ObjectHideFlags: 0`n  m_GameObject: {fileID: 200}`n  m_Enabled: 1`n  serializedVersion: 11`n  m_Type: 1`n  m_Color: {r: 1, g: 0.95, b: 0.85, a: 1}`n  m_Intensity: 1.2`n  m_Range: 10")
GO "Lamp" @(301, 311)
TR 301 "{x: 2.5, y: 1.5, z: -1.5}" $q0 $one
$docs.Add("--- !u!108 &311`nLight:`n  m_ObjectHideFlags: 0`n  m_GameObject: {fileID: 300}`n  m_Enabled: 1`n  serializedVersion: 11`n  m_Type: 2`n  m_Color: {r: 1, g: 0.5, b: 0.2, a: 1}`n  m_Intensity: 2`n  m_Range: 6")
Prim 401 "Ground" 10209 $G.mBrick "{x: 0, y: 0, z: 0}" $q0 "{x: 1.2, y: 1, z: 1.2}"
Prim 501 "GoldCube_Left" 10202 $G.mGold "{x: -2.5, y: 0.5, z: 0}" (Q 0 30 0) $one
Prim 601 "RedSphere_Right" 10207 $G.mRed "{x: 2.5, y: 0.75, z: 1}" $q0 "{x: 1.5, y: 1.5, z: 1.5}"
Prim 701 "Pillar_Back" 10206 $G.mBrick "{x: -1, y: 1, z: 3}" $q0 "{x: 0.5, y: 1, z: 0.5}" 0 @(801)
Prim 801 "PillarTop" 10202 $G.mGold "{x: 0, y: 1.3, z: 0}" $q0 "{x: 1.4, y: 0.6, z: 1.4}" 701
# 스크립트 컴포넌트·지원하지 않는 컴포넌트 (경고 확인용)
$docs.Add("--- !u!114 &531`nMonoBehaviour:`n  m_ObjectHideFlags: 0`n  m_GameObject: {fileID: 500}`n  m_Enabled: 1`n  m_Script: {fileID: 11500000, guid: $($G.script), type: 3}`n  speed: 90")
$docs[$docs.FindIndex({ param($d) $d.StartsWith("--- !u!1 &500") })] = $docs[$docs.FindIndex({ param($d) $d.StartsWith("--- !u!1 &500") })] -replace "(  - component: \{fileID: 521\})", "`$1`n  - component: {fileID: 531}`n  - component: {fileID: 541}"
$docs.Add("--- !u!135 &541`nSphereCollider:`n  m_ObjectHideFlags: 0`n  m_GameObject: {fileID: 500}`n  m_Enabled: 1`n  m_Radius: 0.5")
# 프리팹 인스턴스 (RockProp) — 위치·회전 수정
$pr = "4000000000000001"
$docs.Add(@"
--- !u!1001 &9000000000000001
PrefabInstance:
  m_ObjectHideFlags: 0
  serializedVersion: 2
  m_Modification:
    serializedVersion: 3
    m_TransformParent: {fileID: 0}
    m_Modifications:
    - target: {fileID: $pr, guid: $($G.prefab), type: 3}
      propertyPath: m_LocalPosition.x
      value: 0.3
      objectReference: {fileID: 0}
    - target: {fileID: $pr, guid: $($G.prefab), type: 3}
      propertyPath: m_LocalPosition.z
      value: 1.5
      objectReference: {fileID: 0}
$((Q 0 45 0) -replace '\{x: ([^,]+), y: ([^,]+), z: ([^,]+), w: ([^}]+)\}', "    - target: {fileID: $pr, guid: $($G.prefab), type: 3}`n      propertyPath: m_LocalRotation.y`n      value: `$2`n      objectReference: {fileID: 0}`n    - target: {fileID: $pr, guid: $($G.prefab), type: 3}`n      propertyPath: m_LocalRotation.w`n      value: `$4`n      objectReference: {fileID: 0}")
    m_RemovedComponents: []
    m_RemovedGameObjects: []
    m_AddedGameObjects: []
    m_AddedComponents: []
  m_SourcePrefab: {fileID: 100100000, guid: $($G.prefab), type: 3}
--- !u!4 &9100000000000001 stripped
Transform:
  m_CorrespondingSourceObject: {fileID: $pr, guid: $($G.prefab), type: 3}
  m_PrefabInstance: {fileID: 9000000000000001}
  m_PrefabAsset: {fileID: 0}
"@)
$roots.Add("  - {fileID: 9100000000000001}")
# Bot 모델 인스턴스 — 위치·회전 수정
$docs.Add(@"
--- !u!1001 &9000000000000002
PrefabInstance:
  m_ObjectHideFlags: 0
  serializedVersion: 2
  m_Modification:
    serializedVersion: 3
    m_TransformParent: {fileID: 0}
    m_Modifications:
    - target: {fileID: $rootTr, guid: $($G.bot), type: 3}
      propertyPath: m_LocalPosition.x
      value: 1
      objectReference: {fileID: 0}
    - target: {fileID: $rootTr, guid: $($G.bot), type: 3}
      propertyPath: m_LocalPosition.z
      value: -1.5
      objectReference: {fileID: 0}
$((Q 0 200 0) -replace '\{x: ([^,]+), y: ([^,]+), z: ([^,]+), w: ([^}]+)\}', "    - target: {fileID: $rootTr, guid: $($G.bot), type: 3}`n      propertyPath: m_LocalRotation.y`n      value: `$2`n      objectReference: {fileID: 0}`n    - target: {fileID: $rootTr, guid: $($G.bot), type: 3}`n      propertyPath: m_LocalRotation.w`n      value: `$4`n      objectReference: {fileID: 0}")
    - target: {fileID: $rootGo, guid: $($G.bot), type: 3}
      propertyPath: m_Name
      value: Bot
      objectReference: {fileID: 0}
    m_RemovedComponents: []
    m_RemovedGameObjects: []
    m_AddedGameObjects: []
    m_AddedComponents: []
  m_SourcePrefab: {fileID: 100100000, guid: $($G.bot), type: 3}
--- !u!4 &9100000000000002 stripped
Transform:
  m_CorrespondingSourceObject: {fileID: $rootTr, guid: $($G.bot), type: 3}
  m_PrefabInstance: {fileID: 9000000000000002}
  m_PrefabAsset: {fileID: 0}
"@)
$roots.Add("  - {fileID: 9100000000000002}")
# 스프라이트 (Hero_2, 좌우 뒤집기)
GO "HeroSprite" @(1001, 1011)
TR 1001 "{x: -4, y: 0, z: -1}" $q0 "{x: 2, y: 2, z: 2}"
$docs.Add("--- !u!212 &1011`nSpriteRenderer:`n  m_ObjectHideFlags: 0`n  m_GameObject: {fileID: 1000}`n  m_Enabled: 1`n  m_Materials:`n  - {fileID: 2100000, guid: a97c105638bdf8b4a8650670310a4cd3, type: 2}`n  m_SortingOrder: 5`n  m_Sprite: {fileID: 21301002, guid: $($G.hero), type: 3}`n  m_Color: {r: 1, g: 1, b: 1, a: 1}`n  m_FlipX: 1`n  m_FlipY: 0`n  m_DrawMode: 0`n  m_Size: {x: 1, y: 1}")
$docs.Add("--- !u!1660057539 &9223372036854775807`nSceneRoots:`n  m_ObjectHideFlags: 0`n  m_Roots:`n" + ($roots -join "`n"))
W "Assets/Scenes/PortDemo.unity.meta" "fileFormatVersion: 2`nguid: $($G.scene)`nDefaultImporter:`n  externalObjects: {}`n"
W "Assets/Scenes/PortDemo.unity" ("%YAML 1.1`n%TAG !u! tag:unity3d.com,2011:`n" + ($docs -join "`n") + "`n")
"완료: $Out"
