/**
 * @file StressTestSceneSettings.h
 * @brief 벤치 씬의 배치 값, 튜닝 값, 에셋 경로와 개발 견본 화면의 문서입니다. 값의 원본은 `Content/game/hub/dev/automation/testbed/bench/bench.benchscene.xml` 입니다(자동화 전용 폴더 — 벤치 코드가 개발 전용이라 배포 쿡에 담지 않는다).
 * @details 어떤 벤치를 켤지(`-gv_stressTest*`)는 Test/Load 시나리오와 실행기가 명령줄로 넘기는 인터페이스이므로 그대로 두었습니다.
 *          켠 벤치가 어떻게 배치되는지를 정하는 값만 이 데이터로 옮겼습니다. 간격, 높이, 카메라 여백, 색, 크기, 에셋 경로, 클립 이름이 해당합니다.
 *          생성자가 없고 필드는 빈 값입니다. 코드에는 기본값이 없으므로 파일을 읽지 못하면 벤치를 시작하지 않습니다.
 *          칸은 모두 `Required` 라 XML 에서 키를 빠뜨리면 읽기가 그 이름으로 멈춥니다. 결정적 스크린샷이 이 값에 묶여 있으므로, 값을 바꾸면 기준 이미지도 바뀝니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Color.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"

#include "Engine/Animation/AnimationSet.h"
#include "Engine/Animation/Facial/FacialRig.h"
#include "Engine/Animation/Notify/AnimationNotifyCatalog.h"
#include "Engine/Animation/Rig/RigAsset.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Audio/Asset/AudioClipData.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Texture/Texture2DAssetType.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/World/Character/Socket/SocketSet.h"
#include "Engine/World/Physics/Asset/PhysicsAsset.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct StressTestScanProp
     * @brief 메시 벤치가 `-gv_stressTestScanProps=1` 일 때 원시 도형 대신 그리는 스캔 소품 하나(메시와 그 PBR 머티리얼)입니다.
     */
    REFLECT()
    struct StressTestScanProp
    {
        REFLECT_BODY();
        PROPERTY( Tooltip = "Imported scan mesh" )
        AssetRef<MeshAssetFormat> _mesh;
        PROPERTY( Tooltip = "Its PBR material (written by the model import next to the mesh)" )
        AssetRef<Material> _material;
    };

    /**
     * @struct StressTestSceneSettings
     * @brief `StressTestScene` 이 읽는 리플렉션 설정입니다(`ReflectedXMLFile::loadDesc`).
     */
    REFLECT()
    struct StressTestSceneSettings
    {
        REFLECT_BODY();

        static constexpr const utf8* kDataType = "benchscene"; ///< 데이터 종류 이름(`SW_ASSET_TYPE`) — 경로는 종류의 팩 안 규칙과 게임 팩이 정한다

        /** @brief 지금 게임 팩의 설정을 @p outSettings 에 읽습니다. 못 읽으면 오류를 남기고 false 입니다(코드에 있는 값으로 대신하지 않는다). */
        [[nodiscard]] static bool loadForGame( StressTestSceneSettings& outSettings );

        // ---- 견본 화면 ----
        PROPERTY( Required, Category = "UI", Tooltip = "Document of the UI demo screen (-gv_uiDemo=1)" )
        AssetRef<UIDocumentAsset> _uiDemoDocument;

        // ---- 렌더 확장 시연 ----
        PROPERTY( Required, Tooltip = "Shader of the fullscreen tint pass of the render extension demo (declared in the pipeline's _listExtensionShader)" )
        DataPath _extensionTintShader;
        PROPERTY( Required, Tooltip = "Shader of the cube pass of the render extension demo (declared in the pipeline's _listExtensionShader)" )
        DataPath _extensionDrawShader;

        // ---- 에셋 ----
        PROPERTY( Required, Category = "Assets", Tooltip = "Skinned knight mesh used by the character and rig benches" )
        AssetRef<MeshAssetFormat> _knightMesh;
        PROPERTY( Required, Category = "Assets", Tooltip = "Material of the knight (KayKit atlas)" )
        AssetRef<Material> _knightMaterial;
        PROPERTY( Required, Category = "Assets" )
        AssetRef<Skeleton> _knightSkeleton;
        PROPERTY( Required, Category = "Assets" )
        AssetRef<AnimationSet> _knightClips;
        PROPERTY( Required, Category = "Assets", Tooltip = "Clip played by even-numbered bench characters" )
        string _characterEvenClip{};
        PROPERTY( Required, Category = "Assets", Tooltip = "Clip played by odd-numbered bench characters" )
        string _characterOddClip{};
        PROPERTY( Required, Category = "Assets" )
        AssetRef<MeshAssetFormat> _faceMesh;
        PROPERTY( Required, Category = "Assets" )
        AssetRef<Skeleton> _faceSkeleton;
        PROPERTY( Required, Category = "Assets" )
        AssetRef<AnimationSet> _faceClips;
        PROPERTY( Required, Category = "Assets" )
        AssetRef<FacialRig> _faceRig;
        PROPERTY( Required, Category = "Assets", Tooltip = "Voice line spoken by odd-numbered heads" )
        AssetRef<AudioClipData> _faceVoice;
        PROPERTY( Required, Category = "Assets", Tooltip = "Clip played by even-numbered heads" )
        string _faceTalkClip{};
        PROPERTY( Required, Category = "Assets", Tooltip = "Expression worn by even-numbered heads" )
        string _faceExpression{};
        PROPERTY( Required, Category = "Assets", Tooltip = "Material of the transparent cubes" )
        AssetRef<Material> _glassMaterial;
        PROPERTY( Required, Category = "Assets", Tooltip = "Cube material of -gv_stressTestMaterialChurnKeyword - declares the runtime static switch the bench flips" )
        AssetRef<Material> _permutationMaterial;
        PROPERTY( Required, Category = "Assets", Tooltip = "Albedo maps the per-cube material instances cycle through with -gv_stressTestMaterialTextures=1 (instances differ only in texture)" )
        vector<AssetRef<Texture2D>> _listBenchTexture{};
        PROPERTY( Required, Category = "Assets", Tooltip = "Scanned props the mesh bench draws with -gv_stressTestScanProps=1 (one batch each)" )
        vector<StressTestScanProp> _listScanProp{};
        PROPERTY( Required, Category = "Assets", Tooltip = "Animator state of the rig knights" )
        string _rigAimState{};
        PROPERTY( Required, Category = "Assets" )
        AssetRef<MeshAssetFormat> _rigWeaponMesh;
        PROPERTY( Required, Category = "Assets", Tooltip = "Material of the rig weapon (KayKit atlas)" )
        AssetRef<Material> _rigWeaponMaterial;
        PROPERTY( Required, Category = "Assets" )
        AssetRef<MeshAssetFormat> _rigCapeMesh;
        PROPERTY( Required, Category = "Assets", Tooltip = "Material of the rig cape (KayKit atlas)" )
        AssetRef<Material> _rigCapeMaterial;
        PROPERTY( Required, Category = "Assets" )
        AssetRef<RigAsset> _rigKnightRig;
        PROPERTY( Required, Category = "Assets" )
        AssetRef<RigAsset> _rigWeaponRig;
        PROPERTY( Required, Category = "Assets" )
        AssetRef<RigAsset> _rigCapeRig;
        PROPERTY( Required, Category = "Assets" )
        AssetRef<Skeleton> _rigCapeSkeleton;
        PROPERTY( Required, Category = "Assets" )
        AssetRef<SocketSet> _rigWeaponSockets;
        PROPERTY( Required, Category = "Assets", Tooltip = "Skinned enemy mesh of the combat bench" )
        AssetRef<MeshAssetFormat> _combatEnemyMesh;
        PROPERTY( Required, Category = "Assets", Tooltip = "Material of the combat enemy (KayKit atlas)" )
        AssetRef<Material> _combatEnemyMaterial;
        PROPERTY( Required, Category = "Assets" )
        AssetRef<Skeleton> _combatEnemySkeleton;
        PROPERTY( Required, Category = "Assets" )
        AssetRef<AnimationSet> _combatEnemyClips;
        PROPERTY( Required, Category = "Assets", Tooltip = "Animation notify table of the enemy" )
        AssetRef<AnimationNotifyCatalog> _combatEnemyNotifies;
        PROPERTY( Required, Category = "Assets", Tooltip = "Socket table of the enemy" )
        AssetRef<SocketSet> _combatEnemySockets;
        PROPERTY( Required, Category = "Assets", Tooltip = "Ragdoll physics asset of the enemy" )
        AssetRef<PhysicsAsset> _combatEnemyPhysics;
        PROPERTY( Required, Category = "Assets", Tooltip = "Sword mesh held in the enemy's right hand" )
        AssetRef<MeshAssetFormat> _combatSwordMesh;
        PROPERTY( Required, Category = "Assets", Tooltip = "Material of the sword (KayKit atlas)" )
        AssetRef<Material> _combatSwordMaterial;
        PROPERTY( Required, Category = "Characters", Tooltip = "Distance in front of the combat enemy the bench shots are fired from", Min = 0.0, Units = m )
        float32 _combatShooterRange{};

        // ---- 큐브 격자 ----
        PROPERTY( Required, Category = "Cubes", Tooltip = "Distance between cubes", Min = 0.0, Units = m )
        float32 _cubeSpacing{};
        PROPERTY( Required, Category = "Cubes", Tooltip = "Camera height as a fraction of the grid half extent", Min = 0.0, Units = ratio )
        float32 _cameraHeightRatio{};
        PROPERTY( Required, Category = "Cubes", Tooltip = "Seconds after which the cameras are framed once more (the editor camera comes late)", Min = 0.0, Units = s )
        Duration _cameraRefreshDelay{};
        PROPERTY( Required, Category = "Cubes", Tooltip = "Height of the up and down wave", Min = 0.0, Units = m )
        float32 _waveHeight{};
        PROPERTY( Required, Category = "Cubes", Tooltip = "Wave phase added per cube index" )
        Radians _wavePhaseStep{};
        PROPERTY( Required, Category = "Cubes", Tooltip = "Cube scale at the middle of the wave", Min = 0.0 )
        float32 _waveScaleMin{};
        PROPERTY( Required, Category = "Cubes", Tooltip = "Cube scale added at the top and bottom of the wave", Min = 0.0 )
        float32 _waveScaleRange{};
        PROPERTY( Required, Category = "Cubes", Tooltip = "Alpha of the first transparent material", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _transparentAlphaBase{};
        PROPERTY( Required, Category = "Cubes", Tooltip = "Alpha added per further transparent material", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _transparentAlphaStep{};
        PROPERTY( Required, Category = "Cubes", Tooltip = "Height of the screen marker above a cube", Units = m )
        float32 _markerHeight{};

        // ---- 라이트 ----
        PROPERTY( Required, Category = "Lights", Tooltip = "Intensity of the bench key light", Min = 0.0 )
        float32 _keyLightIntensity{};
        PROPERTY( Required, Category = "Lights", Tooltip = "Shadow extent as a multiple of the scene half extent", Min = 0.0 )
        float32 _shadowExtentRatio{};
        PROPERTY( Required, Category = "Lights", Tooltip = "Shadow distance as a multiple of the scene half extent", Min = 0.0 )
        float32 _shadowDistanceRatio{};
        PROPERTY( Required, Category = "Lights", Tooltip = "Scattered light radius as a multiple of the cube spacing (when -gv_stressTestLightRadius is 0)", Min = 0.0 )
        float32 _lightRadiusSpacingRatio{};
        PROPERTY( Required, Category = "Lights", Tooltip = "Lowest height of a scattered light", Units = m )
        float32 _lightMinHeight{};
        PROPERTY( Required, Category = "Lights", Tooltip = "Height range above the lowest height of the scattered lights", Min = 0.0, Units = m )
        float32 _lightHeightRange{};
        PROPERTY( Required, Category = "Lights", Min = 0.0 )
        float32 _pointLightIntensity{};
        PROPERTY( Required, Category = "Lights", Min = 0.0 )
        float32 _spotLightIntensity{};
        PROPERTY( Required, Category = "Lights", Min = 0.0 )
        Radians _spotOuterConeAngle{};
        PROPERTY( Required, Category = "Lights", Min = 0.0 )
        Radians _spotInnerConeAngle{};

        // ---- 바닥 · 캡처 카메라 ----
        PROPERTY( Required, Category = "Ground", Tooltip = "Ground side length as a multiple of the scene half extent", Min = 0.0 )
        float32 _groundSizeRatio{};
        PROPERTY( Required, Category = "Ground", Tooltip = "Height of the ground plane (below the cube bottoms)", Units = m )
        float32 _groundHeight{};
        PROPERTY( Required, Category = "Ground", Tooltip = "Segments per side of the ground plane", Min = 1 )
        uint32 _groundSegmentCount{};
        PROPERTY( Required, Category = "Views", Tooltip = "Width and height of each capture camera's render texture", Min = 1 )
        uint32 _viewTextureSize{};
        PROPERTY( Required, Category = "Views", Tooltip = "Capture camera circle radius as a multiple of the scene half extent", Min = 0.0 )
        float32 _viewRadiusRatio{};
        PROPERTY( Required, Category = "Views", Tooltip = "Capture camera height as a multiple of the scene half extent", Min = 0.0 )
        float32 _viewHeightRatio{};
        PROPERTY( Required, Category = "Views", Tooltip = "Capture camera far plane as a multiple of the scene half extent", Min = 0.0 )
        float32 _viewFarRatio{};

        // ---- 캐릭터 · 전투 ----
        PROPERTY( Required, Category = "Characters", Tooltip = "Distance between characters in a row or grid", Min = 0.0, Units = m )
        float32 _characterSpacing{};
        PROPERTY( Required, Category = "Characters", Tooltip = "Smallest half extent the character framing uses", Min = 0.0, Units = m )
        float32 _characterMinHalfExtent{};
        PROPERTY( Required, Category = "Characters", Tooltip = "Framing margin on the half extent of a character or knight row", Min = 0.0 )
        float32 _characterFrameMargin{};
        PROPERTY( Required, Category = "Characters", Tooltip = "Camera height in front of a character or knight row", Units = m )
        float32 _characterEyeHeight{};
        PROPERTY( Required, Category = "Characters", Tooltip = "Height the camera looks at (waist)", Units = m )
        float32 _characterLookHeight{};
        PROPERTY( Required, Category = "Characters", Tooltip = "Crowd grid camera height as a multiple of the camera distance", Min = 0.0 )
        float32 _crowdEyeHeightRatio{};
        PROPERTY( Required, Category = "Characters", Tooltip = "Crowd grid camera pull-back as a multiple of the camera distance", Min = 0.0 )
        float32 _crowdBackRatio{};
        PROPERTY( Required, Category = "Characters", Tooltip = "Crowd grid look-at depth as a fraction of the grid depth", Min = 0.0, Units = ratio )
        float32 _crowdLookDepthRatio{};
        PROPERTY( Required, Category = "Characters", Tooltip = "Widest start time spread with -gv_stressTestCharacterStagger", Min = 0.0, Units = s )
        Duration _characterStagger{};
        PROPERTY( Required, Category = "Characters", Tooltip = "Animation parameter on the x axis of the prefab's 2D blend space, spread per character with -gv_stressTestCharacterBlend" )
        string _characterBlendParameterX{};
        PROPERTY( Required, Category = "Characters", Tooltip = "Animation parameter on the y axis of the prefab's 2D blend space, spread per character with -gv_stressTestCharacterBlend" )
        string _characterBlendParameterY{};
        PROPERTY( Required, Category = "Characters", Tooltip = "Lowest (x, y) parameter values spread with -gv_stressTestCharacterBlend" )
        float2 _characterBlendMinimum{};
        PROPERTY( Required, Category = "Characters", Tooltip = "Highest (x, y) parameter values spread with -gv_stressTestCharacterBlend" )
        float2 _characterBlendMaximum{};
        PROPERTY( Required, Category = "Characters", Tooltip = "Half extent the combat bench lights and frames", Min = 0.0, Units = m )
        float32 _combatHalfExtent{};

        // ---- 얼굴 ----
        PROPERTY( Required, Category = "Faces", Tooltip = "Distance between heads", Min = 0.0, Units = m )
        float32 _faceSpacing{};
        PROPERTY( Required, Category = "Faces", Tooltip = "Height of the head centre", Units = m )
        float32 _faceHeight{};
        PROPERTY( Required, Category = "Faces", Tooltip = "Weight of the expression on even-numbered heads", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _faceExpressionWeight{};
        PROPERTY( Required, Category = "Faces", Tooltip = "Half extent the face bench lights", Min = 0.0, Units = m )
        float32 _faceLightHalfExtent{};
        PROPERTY( Required, Category = "Faces", Tooltip = "Closest camera distance to the head row", Min = 0.0, Units = m )
        float32 _faceCameraMinDistance{};
        PROPERTY( Required, Category = "Faces", Tooltip = "Camera distance as a multiple of the head row width", Min = 0.0 )
        float32 _faceCameraWidthMargin{};

        // ---- 리그 ----
        PROPERTY( Required, Category = "Rig", Tooltip = "Distance between rig knights", Min = 0.0, Units = m )
        float32 _rigSpacing{};
        PROPERTY( Required, Category = "Rig", Tooltip = "Slope tilt around Z (+X is higher), so the two feet stand at different heights" )
        Radians _rigSlopeAngle{};
        PROPERTY( Required, Category = "Rig", Tooltip = "Smallest half width of the slope", Min = 0.0, Units = m )
        float32 _rigSlopeMinHalfWidth{};
        PROPERTY( Required, Category = "Rig", Tooltip = "Slope added past the outer knights", Min = 0.0, Units = m )
        float32 _rigSlopeEndMargin{};
        PROPERTY( Required, Category = "Rig", Units = m )
        float3 _rigSlopeCenter{};
        PROPERTY( Required, Category = "Rig", Min = 0.0, Units = m )
        float32 _rigSlopeHalfThickness{};
        PROPERTY( Required, Category = "Rig", Min = 0.0, Units = m )
        float32 _rigSlopeHalfDepth{};
        PROPERTY( Required, Category = "Rig", Tooltip = "Scale of the look target sphere", Min = 0.0 )
        float32 _rigLookTargetScale{};
        PROPERTY( Required, Category = "Rig", Tooltip = "Look target position before the first update", Units = m )
        float3 _rigLookTargetStart{};
        PROPERTY( Required, Category = "Rig", Tooltip = "Sideways reach of the look target's swing", Min = 0.0, Units = m )
        float32 _rigLookSwing{};
        PROPERTY( Required, Category = "Rig", Tooltip = "Rate of the look target's sideways swing", Units = "rad/s" )
        float32 _rigLookSwingRate{};
        PROPERTY( Required, Category = "Rig", Tooltip = "Middle height of the look target", Units = m )
        float32 _rigLookHeight{};
        PROPERTY( Required, Category = "Rig", Tooltip = "Up and down reach of the look target", Min = 0.0, Units = m )
        float32 _rigLookBob{};
        PROPERTY( Required, Category = "Rig", Tooltip = "Rate of the look target's up and down motion", Units = "rad/s" )
        float32 _rigLookBobRate{};
        PROPERTY( Required, Category = "Rig", Tooltip = "Z of the look target while it moves", Units = m )
        float32 _rigLookDepth{};
        PROPERTY( Required, Category = "Rig", Tooltip = "Time the frozen picture (-gv_stressTestAnimate=0) shows", Min = 0.0, Units = s )
        Duration _rigStill{};
        PROPERTY( Required, Category = "Rig", Tooltip = "How far the knights turn left and right so the cape swings", Min = 0.0 )
        Radians _rigSwayAngle{};
        PROPERTY( Required, Category = "Rig", Units = "rad/s" )
        float32 _rigSwayRate{};
        PROPERTY( Required, Category = "Rig", Tooltip = "Smallest half extent the rig key light covers", Min = 0.0, Units = m )
        float32 _rigMinHalfExtent{};
        PROPERTY( Required, Category = "Rig", Tooltip = "Single-knight camera, -gv_stressTestRigView=0 (front left: gaze, left hand, feet)", Units = m )
        float3 _rigViewFrontLeft{};
        PROPERTY( Required, Category = "Rig", Tooltip = "Single-knight camera, -gv_stressTestRigView=1 (front)", Units = m )
        float3 _rigViewFront{};
        PROPERTY( Required, Category = "Rig", Tooltip = "Single-knight camera, -gv_stressTestRigView=2 (right side: crossbow, cape)", Units = m )
        float3 _rigViewRightSide{};
        PROPERTY( Required, Category = "Rig", Tooltip = "Single-knight camera, -gv_stressTestRigView=3 (back right: cape, feet)", Units = m )
        float3 _rigViewBackRight{};
        PROPERTY( Required, Category = "Rig", Tooltip = "Point the single-knight camera looks at", Units = m )
        float3 _rigViewFocus{};

        // ---- UI 감시 값 ----
        PROPERTY( Required, Category = "UI", Tooltip = "Nameplate width", Min = 0.0 )
        float32 _nameplateWidth{};
        PROPERTY( Required, Category = "UI", Min = 0.0 )
        float32 _nameplateTextHeight{};
        PROPERTY( Required, Category = "UI", Min = 0.0 )
        float32 _nameplateBarHeight{};
        PROPERTY( Required, Category = "UI", Tooltip = "Gap between the name and the health bar", Min = 0.0 )
        float32 _nameplateSpacing{};
        PROPERTY( Required, Category = "UI", Tooltip = "Height of the nameplate above a cube", Units = m )
        float32 _nameplateHeight{};
        PROPERTY( Required, Category = "UI" )
        SRGBColor _nameplateFillColor{ 0.0f, 0.0f, 0.0f, 0.0f };
        PROPERTY( Required, Category = "UI" )
        SRGBColor _nameplateBackgroundColor{ 0.0f, 0.0f, 0.0f, 0.0f };
        PROPERTY( Required, Category = "UI", Tooltip = "Width of the Hangul probe text (its height follows the wrapped lines)", Min = 0.0 )
        float32 _hangulTextWidth{};
    };
} // namespace sw
