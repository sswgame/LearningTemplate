#include "pch.h"

#include "Editor/Shell/GUI/Panel/Model/EditorPreviewViewport.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Scene/EditorObjectRemoval.h"
#include "Editor/Base/Workspace/Undo/EditorUICommandQueueSubsystem.h"
#include "Editor/Base/Workspace/View/EditorRenderViewSubsystem.h"
#include "Editor/Shell/Input/Model/EditorShortcutMap.h"
#include "Editor/Viewport/Model/EditorOrbitMath.h"

#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/View/ScreenshotRequestQueueSubsystem.h"
#include "Engine/Rendering/Renderer/Capture/CaptureReadiness.h"
#include "Engine/Rendering/Visual/Component/DirectionalLightComponent.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Environment/Sky/SkyComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Object/Prefab/SpawnLifetime.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw::editor
{
    namespace
    {
        struct EditorPreviewViewportInternal
        {
            static constexpr float32 kRotateRadiansPerPixel = 0.01f;
            /** @brief 자유 카메라에서 휠 한 칸이 시선 방향으로 옮기는 거리(m)입니다. */
            static constexpr float32 kFreeMoveMetersPerWheel = 0.5f;

            static constexpr float32 kDefaultDistance     = 3.0f;
            static constexpr float32 kDefaultYaw          = 0.6f;
            static constexpr float32 kDefaultPitch        = 0.35f;
            static constexpr float32 kDefaultFieldOfViewY = 0.8f;
            static constexpr float32 kNearPlane           = 0.05f;
            static constexpr float32 kFarPlane            = 200.0f; ///< 가장 가까운 먼 면. 대상이 크면 오빗 거리의 `kFarDistanceRatio` 배나 맞춘 대상의 뒤쪽 끝까지 민다
            static constexpr float32 kFarDistanceRatio    = 2.0f;   ///< 맞춤 거리(반지름 / sin( 시야각 / 2 ))에서 대상 뒤쪽 끝까지 담는 배수
        };
    } // namespace

    /**
     * @brief `-gv_editorPreviewScreenshot=<경로>`: 처음 열린 미리보기 뷰포트가 충분히 그린 뒤 자기 렌더 타깃을 이 경로에 한 번 찍습니다(PPM · PNG).
     * @details 시나리오의 `<Screenshot>` 은 주 출력만 찍는다 — 미리보기 씬이 그려지는지, 메인 씬과 섞이지 않는지는 이 그림으로 본다.
     */
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalDiskPath, gv_editorPreviewScreenshot, "", "미리보기 씬 뷰포트의 렌더 타깃을 이 경로에 한 번 찍는다 (시나리오 눈 확인용, 비우면 안 함)" );

    EditorPreviewViewport::EditorPreviewViewport()
        : _pScene{ nullptr }
        , _imagePosition{}
        , _imageSize{}
        , _orbitTarget{ 0.0f, 0.0f, 0.0f }
        , _freeEye{ 0.0f, 0.0f, 0.0f }
        , _framedCenter{ 0.0f, 0.0f, 0.0f }
        , _framedRadius{ 0.0f }
        , _orbitDistance{ EditorPreviewViewportInternal::kDefaultDistance }
        , _orbitYaw{ EditorPreviewViewportInternal::kDefaultYaw }
        , _orbitPitch{ EditorPreviewViewportInternal::kDefaultPitch }
        , _fieldOfViewY{ EditorPreviewViewportInternal::kDefaultFieldOfViewY }
        , _sceneKey{}
        , _floor{}
        , _sky{}
        , _skyPrefab{}
        , _targetID{ 0 }
        , _submittedFrameCount{ 0 }
        , _bFreeCamera{ SW_FALSE }
        , _bOwnsScene{ SW_FALSE }
    {
    }

    EditorPreviewViewport::~EditorPreviewViewport()
    {
        shutdown();
    }

    bool EditorPreviewViewport::initialize( string_view sceneName, const ScenePreviewPolicy& policy, const EditorPreviewEnvironment& environment )
    {
        if ( _pScene != nullptr )
            return true;
        SceneSubsystem& sceneManager = editor::EditorSubsystem::getSubsystem<SceneSubsystem>();
        _pScene                      = sceneManager.createPreviewScene( sceneName, policy );
        if ( _pScene == nullptr )
            return false;
        _sceneKey   = sceneManager.getPreviewSceneKey( _pScene );
        _bOwnsScene = SW_TRUE;
        if ( spawnEnvironment( environment ) == false ) // 청한 조명 환경을 만들지 못한 미리보기는 열지 않는다(오류는 spawnEnvironment 가 남겼다)
        {
            shutdown();
            return false;
        }

        _targetID = editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>().allocatePreviewTarget();
        return true;
    }

    bool EditorPreviewViewport::attachScene( Scene& scene, SceneKey sceneKey )
    {
        if ( _pScene != nullptr || sceneKey.isActive() )
            return false;
        _pScene     = &scene;
        _sceneKey   = sceneKey;
        _bOwnsScene = SW_FALSE;
        _targetID   = editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>().allocatePreviewTarget();
        return true;
    }

    void EditorPreviewViewport::shutdown()
    {
        if ( _targetID != 0 )
            EditorUICommandQueueSubsystem::postToEditor( EditorUICommand::makeFreePreviewTarget( _targetID ) ); // 타깃은 게임 스레드가 가진다 — 놓기도 명령이다
        _targetID = 0;

        SceneSubsystem* pSceneManager      = EditorSubsystem::findSubsystem<SceneSubsystem>();
        const bool      bDestroyOwnedScene = _bOwnsScene && _pScene != nullptr && pSceneManager != nullptr; // 붙인 씬은 가진 쪽이 정리한다
        if ( bDestroyOwnedScene )
            (void)pSceneManager->destroyPreviewScene( _pScene ); // 매니저가 먼저 종료했으면 그 shutdown 이 이미 정리했다
        _pScene              = nullptr;
        _bOwnsScene          = SW_FALSE;
        _sceneKey            = nullopt;
        _floor               = GameObjectHandle{};
        _sky                 = GameObjectHandle{};
        _submittedFrameCount = 0;
    }

    uint64 EditorPreviewViewport::getRenderTarget() const
    {
        if ( _targetID == 0 )
            return 0;
        const EditorRenderViewSubsystem::PreviewTargetState* pTarget = editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>().findUIPreviewTargetState( _targetID );
        return pTarget != nullptr ? pTarget->_state._renderTarget.getPacked() : 0;
    }

    void EditorPreviewViewport::setOrbit( const float3& target, float32 distance, float32 yaw, float32 pitch )
    {
        _bFreeCamera   = SW_FALSE;
        _orbitTarget   = target;
        _orbitDistance = MathUtil::max( kMinDistance, distance );
        _orbitYaw      = yaw;
        _orbitPitch    = MathUtil::clamp( pitch, -kMaxPitch, kMaxPitch );
    }

    void EditorPreviewViewport::setFreeCamera( const float3& eye, float32 yaw, float32 pitch, float32 fieldOfViewY )
    {
        _bFreeCamera = SW_TRUE;
        _freeEye     = eye;
        _orbitYaw    = yaw;
        _orbitPitch  = MathUtil::clamp( pitch, -kMaxPitch, kMaxPitch );
        if ( fieldOfViewY > 0.0f )
            _fieldOfViewY = fieldOfViewY;
    }

    void EditorPreviewViewport::frameSphere( const float3& center, float32 radius )
    {
        const float32 distance = radius / MathUtil::sin( _fieldOfViewY * 0.5f );
        setOrbit( center, distance, _orbitYaw, _orbitPitch );
        _framedCenter = center;
        _framedRadius = radius;
    }

    void EditorPreviewViewport::computeViewProjection( float32 aspectRatio, float4x4& outViewProj, float3& outEye ) const
    {
        float4x4 view{};
        float4x4 projection{};
        computeViewAndProjection( aspectRatio, view, projection, outEye );
        outViewProj = view * projection;
    }

    void EditorPreviewViewport::computeViewAndProjection( float32 aspectRatio, float4x4& outView, float4x4& outProjection, float3& outEye ) const
    {
        float3 forward{};
        float3 right{};
        float3 up{};
        computeViewBasis( forward, right, up );
        // 자유 카메라는 눈이 고정이고 오빗 대상 자리에 눈 + 시선을 둔다.
        outEye                  = _bFreeCamera ? _freeEye : _orbitTarget - forward * _orbitDistance;
        const float3 lookTarget = _bFreeCamera ? _freeEye + forward : _orbitTarget;
        outView                 = float4x4::makeLookAt( outEye, lookTarget, float3{ 0.0f, 1.0f, 0.0f } );
        // 맞춘 대상의 뒤쪽 끝은 휠로 다가가도 먼 면 안이다 — 오빗 거리만 보면 다가갈수록 먼 면이 줄어 큰 대상의 뒤가 잘린다.
        const float32 framedDepth = ( _framedCenter - outEye ).getLength() + _framedRadius;
        const float32 orbitDepth  = _orbitDistance * EditorPreviewViewportInternal::kFarDistanceRatio;
        const float32 farPlane    = MathUtil::max( EditorPreviewViewportInternal::kFarPlane, MathUtil::max( orbitDepth, framedDepth ) );
        outProjection             = float4x4::makePerspectiveFieldOfView( _fieldOfViewY, aspectRatio, EditorPreviewViewportInternal::kNearPlane, farPlane );
    }

    void EditorPreviewViewport::computeViewBasis( float3& outForward, float3& outRight, float3& outUp ) const
    {
        // 오른쪽은 위쪽 축과 시선의 외적, 카메라 위쪽은 시선과 오른쪽의 외적이다.
        outForward = -OrientationUtil::computeLookDirection( _orbitYaw, _orbitPitch );
        outRight   = float3{ outForward._z, 0.0f, -outForward._x }.normalized();
        outUp      = float3{ outForward._y * outRight._z, outForward._z * outRight._x - outForward._x * outRight._z, -outForward._y * outRight._x };
    }

    void* EditorPreviewViewport::beginImage( const float2& imagePosition, const float2& size )
    {
        const bool bHasSize = size._x > 1.0f && size._y > 1.0f;
        if ( _targetID == 0 || bHasSize == false )
            return nullptr;
        EditorRenderViewSubsystem&                           views        = editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>();
        const uint32                                         targetWidth  = static_cast<uint32>( size._x );
        const uint32                                         targetHeight = static_cast<uint32>( size._y );
        const EditorRenderViewSubsystem::PreviewTargetState* pTarget      = views.findUIPreviewTargetState( _targetID );
        // 타깃은 게임 스레드가 만든다 — 크기가 다르거나 아직 없으면 명령을 보내고, 다음 UI 프레임부터 받은 값을 읽는다(같은 크기를 두 번 보내도 적용 쪽이 견준다).
        const bool bNeedsFit = pTarget == nullptr || EditorViewRect::needsResize( pTarget->_state._requestedWidth, pTarget->_state._requestedHeight, targetWidth, targetHeight );
        if ( bNeedsFit )
            EditorUICommandQueueSubsystem::postToEditor( EditorUICommand::makeFitPreviewTarget( _targetID, targetWidth, targetHeight ) );
        void* const pTextureID = pTarget != nullptr ? pTarget->_state._pTextureID : nullptr;
        if ( pTextureID == nullptr )
            return nullptr;
        _imagePosition = imagePosition;
        _imageSize     = size;
        return pTextureID;
    }

    void EditorPreviewViewport::processPointerInput( const EditorPointerState& pointer )
    {
        using Internal = EditorPreviewViewportInternal;
        if ( pointer.isDown( MouseButton::Left ) )
        {
            _orbitYaw -= pointer._delta._x * Internal::kRotateRadiansPerPixel;
            _orbitPitch = MathUtil::clamp( _orbitPitch + pointer._delta._y * Internal::kRotateRadiansPerPixel, -kMaxPitch, kMaxPitch );
        }
        float3 forward{};
        float3 right{};
        float3 up{};
        computeViewBasis( forward, right, up );
        // 씬 뷰와 같은 휠 줌과 가운데 단추 팬이다(`EditorOrbitMath`). 궤도 중심이 같이 움직여 이어지는 회전이 같은 점을 돈다.
        if ( pointer._wheel != 0.0f && _bFreeCamera )
        {
            // 자유 카메라의 휠은 시선 방향으로 움직인다(줌인 = 앞으로, 휠 한 눈금 고정 거리).
            _freeEye += forward * ( pointer._wheel * Internal::kFreeMoveMetersPerWheel );
        }
        else if ( pointer._wheel != 0.0f )
        {
            _orbitDistance = EditorOrbitMath::dolly( _orbitDistance, pointer._wheel, kMinDistance );
        }
        if ( pointer.isDown( MouseButton::Middle ) )
        {
            const float32 scale = EditorOrbitMath::computePanWorldPerPixel( _orbitDistance, _fieldOfViewY, _imageSize._y );
            const float3  pan   = right * ( -pointer._delta._x * scale ) + up * ( pointer._delta._y * scale );
            _orbitTarget += pan;
            if ( _bFreeCamera )
                _freeEye += pan;
        }
    }

    void EditorPreviewViewport::submitView()
    {
        syncEnvironmentSky();
        EditorRenderViewSubsystem&                           views   = editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>();
        const EditorRenderViewSubsystem::PreviewTargetState* pTarget = views.findUIPreviewTargetState( _targetID );
        if ( pTarget == nullptr || _sceneKey.has_value() == false )
            return;
        // 렌더 타깃의 실제 크기로 비율을 잡는다(다시 만들기 전 프레임은 옛 크기다).
        const float32 aspect = static_cast<float32>( pTarget->_state._width ) / static_cast<float32>( MathUtil::max( 1u, pTarget->_state._height ) );
        float4x4      viewProj{};
        float3        eye{};
        computeViewProjection( aspect, viewProj, eye );
        views.submitPreviewView( _targetID, *_sceneKey, viewProj, eye );
        ++_submittedFrameCount;
    }

    void EditorPreviewViewport::requestScreenshotIfAsked()
    {
        // 다 그려진 그림만 찍는다(`isImageReady`). 프레임 수를 어림하지 않는다.
        // 프레임마다 오는 길이라 요청이 없으면(경로가 빔) 준비 판정(씬 훑기)을 하지 않는다.
        const AbsolutePath path = gv_editorPreviewScreenshot.getPath();
        if ( path.empty() )
            return;
        if ( isImageReady() == false )
            return;
        if ( requestImageFile( path ) == 0 )
            return;
        SW_LOG_INFO_ID( "PreviewViewport.Screenshot", "Preview viewport screenshot (scene key %#) -> %#", _sceneKey->getPreviewKey(), path.c_str() );
        gv_editorPreviewScreenshot.set( {} ); // 한 번만
    }

    bool EditorPreviewViewport::isImageReady() const
    {
        // 이 씬의 에셋 일과, 이 씬을 그린 하위 렌더러가 PSO 때문에 빠뜨린 배치를 본다.
        const bool bHasScene = _pScene != nullptr && _sceneKey.has_value();
        return bHasScene && CaptureReadiness::countPendingJobs( _pScene->getObjectManager(), *_sceneKey ) == 0;
    }

    uint32 EditorPreviewViewport::takeRenderTarget()
    {
        const uint32 takenID = _targetID;
        if ( takenID == 0 )
            return 0;
        _targetID            = editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>().allocatePreviewTarget();
        _submittedFrameCount = 0; // 새 타깃에는 아직 그리지 않았다
        return takenID;
    }

    uint32 EditorPreviewViewport::requestImageFile( const AbsolutePath& path ) const
    {
        const uint64 renderTarget = getRenderTarget();
        const bool   bNotDrawn    = renderTarget == 0 || _submittedFrameCount == 0;
        if ( path.empty() || bNotDrawn )
            return 0;
        return ScreenshotRequestQueueSubsystem::requestScreenshot( path, RHITextureHandle{ renderTarget }, RHIFormat::R8G8B8A8_UNORM );
    }

    uint32 EditorPreviewViewport::requestImagePNGBytes( string_view requestName ) const
    {
        const uint64 renderTarget = getRenderTarget();
        const bool   bNotDrawn    = renderTarget == 0 || _submittedFrameCount == 0;
        if ( bNotDrawn )
            return 0;
        return ScreenshotRequestQueueSubsystem::requestScreenshotPNGBytes( requestName, RHITextureHandle{ renderTarget }, RHIFormat::R8G8B8A8_UNORM );
    }

    bool EditorPreviewViewport::takeImagePNGBytes( uint32 ticket, vector<uint8>& outPNGBytes )
    {
        return ScreenshotRequestQueueSubsystem::takeScreenshotPNGBytes( ticket, outPNGBytes );
    }

    ScreenshotTicketState EditorPreviewViewport::findImageFileResult( uint32 ticket )
    {
        return ScreenshotRequestQueueSubsystem::findScreenshotResult( ticket );
    }

    bool EditorPreviewViewport::hasFloor() const
    {
        return EditorSceneUtil::findObjectInScene( _pScene, _floor ) != nullptr;
    }

    void EditorPreviewViewport::setFloorVisible( bool bVisible )
    {
        GameObject* pFloor = EditorSceneUtil::findObjectInScene( _pScene, _floor );
        if ( pFloor != nullptr && pFloor->isActiveSelf() != bVisible )
            pFloor->setActive( bVisible );
    }

    bool EditorPreviewViewport::hasSky() const
    {
        return EditorSceneUtil::findObjectInScene( _pScene, _sky ) != nullptr;
    }

    GameObject* EditorPreviewViewport::spawnSky( GameObjectManager& manager, string_view prefabPath )
    {
        if ( prefabPath.empty() )
        {
            GameObject* pSkyObject = manager.createGameObject( hashed_string( "PreviewSky" ) );
            if ( pSkyObject == nullptr || pSkyObject->addComponent<SkyComponent>() != nullptr )
                return pSkyObject;
            EditorObjectRemoval::remove( manager, pSkyObject );
            return nullptr;
        }
        GameObject* pSkyObject = PrefabCache::spawnInScene( manager, prefabPath, SpawnLifetime::Persistent );
        if ( pSkyObject == nullptr )
            return nullptr; // 까닭은 프리팹 캐시가 남겼다
        if ( pSkyObject->getComponent<SkyComponent>() != nullptr )
            return pSkyObject;
        SW_LOG_ERROR_ID( "EditorPreviewViewport.SkyPrefabWithoutSky", "미리보기 하늘 프리팹 '%#' 의 뿌리에 SkyComponent 가 없다", prefabPath );
        EditorObjectRemoval::remove( manager, pSkyObject );
        return nullptr;
    }

    bool EditorPreviewViewport::setSkyPrefab( string_view prefabPath )
    {
        GameObjectManager* pManager = Scene::findObjectManager( _pScene );
        GameObject*        pOldSky  = EditorSceneUtil::findObjectInScene( _pScene, _sky );
        if ( pManager == nullptr || pOldSky == nullptr )
            return false;
        GameObject* pNewSky = spawnSky( *pManager, prefabPath );
        if ( pNewSky == nullptr )
            return false;
        _sky       = pNewSky->getHandle();
        _skyPrefab = prefabPath;
        EditorObjectRemoval::remove( *pManager, pOldSky );
        return true;
    }

    void EditorPreviewViewport::syncEnvironmentSky()
    {
        GameObject* pSkyObject = EditorSceneUtil::findObjectInScene( _pScene, _sky );
        if ( pSkyObject == nullptr )
            return;
        bool bSubjectHasSky = false;
        for ( const SkyComponent* pSky : Scene::findObjectManager( _pScene )->getComponentRegistry().getAll<SkyComponent>() )
        {
            const bool bSubjectSky = &pSky->getOwner() != pSkyObject && pSky->isPendingDestroy() == false && pSky->isActiveInHierarchy();
            bSubjectHasSky         = bSubjectHasSky || bSubjectSky;
        }
        if ( pSkyObject->isActiveSelf() == bSubjectHasSky )
            pSkyObject->setActive( bSubjectHasSky == false );
    }

    bool EditorPreviewViewport::spawnEnvironment( const EditorPreviewEnvironment& environment )
    {
        GameObjectManager* pManager = Scene::findObjectManager( _pScene );
        if ( pManager == nullptr )
        {
            SW_LOG_ERROR_ID( "EditorPreviewViewport.EnvironmentNoScene", "Preview environment cannot be spawned - the preview scene has no object manager" );
            return false;
        }
        uint32 spawnedCount   = 0;
        uint32 requestedCount = 0;
        requestedCount += environment._bDirectionalLight ? 1u : 0u;
        requestedCount += environment._bFloor ? 1u : 0u;
        requestedCount += environment._bSky ? 1u : 0u;
        if ( environment._bDirectionalLight )
        {
            GameObject*                pLightObject = pManager->createGameObject( hashed_string( "PreviewKeyLight" ) );
            DirectionalLightComponent* pLight       = pLightObject != nullptr ? pLightObject->addComponent<DirectionalLightComponent>() : nullptr;
            if ( pLight != nullptr )
            {
                pLight->setLocalRotation( environment._lightRotation );
                pLight->setColor( environment._lightColor );
                pLight->setIntensity( environment._lightIntensity );
                pLight->setAmbient( environment._ambient );
                ++spawnedCount;
            }
        }
        if ( environment._bFloor )
        {
            GameObject*    pFloorObject = pManager->createGameObject( hashed_string( "PreviewFloor" ) );
            MeshComponent* pFloor       = pFloorObject != nullptr ? pFloorObject->addComponent<MeshComponent>() : nullptr;
            if ( pFloor != nullptr )
            {
                pFloor->setMeshID( MeshAssetFormat::kBuiltinPlane );
                pFloor->setLocalPosition( float3{ 0.0f, environment._floorHeight, 0.0f } );
                pFloor->setLocalScale( float3{ environment._floorSize, 1.0f, environment._floorSize } );
                _floor = pFloorObject->getHandle();
                ++spawnedCount;
            }
        }
        if ( environment._bSky )
        {
            const GameObject* pSkyObject = spawnSky( *pManager, _skyPrefab );
            if ( pSkyObject != nullptr )
            {
                _sky = pSkyObject->getHandle();
                ++spawnedCount;
            }
            else
            {
                _skyPrefab.clear(); // 고른 하늘 파일이 사라졌으면 다음에 열 때는 기본 하늘이다
            }
        }
        if ( spawnedCount != requestedCount )
        {
            SW_LOG_ERROR_ID( "EditorPreviewViewport.EnvironmentSpawnFailed", "Preview environment spawned %# of %# requested objects - the preview lighting is incomplete", spawnedCount, requestedCount );
            return false;
        }
        return true;
    }
} // namespace sw::editor
