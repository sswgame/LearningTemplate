// 미리보기 뷰포트의 그리기(렌더 타깃 그림 · 궤도 입력 · 축 표시)와 씬 · 렌더 타깃 · 카메라 계산입니다.
#include "pch.h"

#include "Editor/Common/GUI/Panel/EditorPreviewViewport.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Undo/EditorUICommandQueueSubsystem.h"
#include "Editor/Common/Workspace/View/EditorRenderViewSubsystem.h"
#include "Editor/Viewport/Model/EditorOrbitMath.h"

#include "Engine/Rendering/Graphics/View/ScreenshotRequestQueueSubsystem.h"
#include "Engine/Rendering/Renderer/Capture/CaptureReadiness.h"
#include "Engine/Rendering/Visual/Component/DirectionalLightComponent.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Environment/Sky/SkyComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include <imgui.h>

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
            static constexpr float32 kFarPlane            = 200.0f;
        };

    } // namespace

    void EditorPreviewViewport::draw( const float2& size, bool bInputActive )
    {
        const bool bHasSize   = size._x > 1.0f && size._y > 1.0f;
        const bool bHasTarget = _targetID != 0;
        if ( bHasTarget == false || bHasSize == false )
            return;
        void* const pTextureID = acquireTargetTexture( size );
        if ( pTextureID == nullptr )
            return;

        const ImVec2 imagePosition = ImGui::GetCursorScreenPos();
        _imagePosition             = float2{ imagePosition.x, imagePosition.y };
        _imageSize                 = size;
        ImGui::Image( reinterpret_cast<ImTextureID>( pTextureID ), ImVec2{ size._x, size._y } );
        const bool bImageHovered = ImGui::IsItemHovered();
        if ( bInputActive && bImageHovered )
        {
            const EditorPointerState pointer = EditorInputGUI::getPointerState();
            if ( pointer.isDown( EditorMouseButton::Left ) )
            {
                _orbitYaw -= pointer._delta._x * EditorPreviewViewportInternal::kRotateRadiansPerPixel;
                _orbitPitch = MathUtil::clamp( _orbitPitch + pointer._delta._y * EditorPreviewViewportInternal::kRotateRadiansPerPixel,
                                               -kMaxPitch, kMaxPitch );
            }
            float3 forward{};
            float3 right{};
            float3 up{};
            computeViewBasis( forward, right, up );
            // 씬 뷰와 같은 휠 줌과 가운데 단추 팬이다(`EditorOrbitMath`). 궤도 중심이 같이 움직여 이어지는 회전이 같은 점을 돈다.
            if ( pointer._wheel != 0.0f && _bFreeCamera )
            {
                // 자유 카메라의 휠은 시선 방향으로 움직인다(줌인 = 앞으로, 휠 한 눈금 고정 거리).
                _freeEye += forward * ( pointer._wheel * EditorPreviewViewportInternal::kFreeMoveMetersPerWheel );
            }
            else if ( pointer._wheel != 0.0f )
            {
                _orbitDistance = EditorOrbitMath::dolly( _orbitDistance, pointer._wheel, kMinDistance );
            }
            if ( pointer.isDown( EditorMouseButton::Middle ) )
            {
                const float32 scale = EditorOrbitMath::computePanWorldPerPixel( _orbitDistance, _fieldOfViewY, size._y );
                const float3  pan   = right * ( -pointer._delta._x * scale ) + up * ( pointer._delta._y * scale );
                _orbitTarget += pan;
                if ( _bFreeCamera )
                    _freeEye += pan;
            }
        }

        submitView();
    }

    void EditorPreviewViewport::drawAxisIndicator() const
    {
        if ( _imageSize._x <= 1.0f || _imageSize._y <= 1.0f )
            return;
        // 월드 축 a 의 화면 방향은 ( a·r, -a·u ) 다.
        float3 forward{};
        float3 right{};
        float3 up{};
        computeViewBasis( forward, right, up );
        const float32 length = ImGui::GetTextLineHeight() * 1.6f;
        const ImVec2  origin{ _imagePosition._x + length * 1.5f, _imagePosition._y + _imageSize._y - length * 1.5f };
        struct Axis
        {
            float3      _direction;
            const utf8* _pLabel{};
            ImU32       _color{};
        };
        // 테마 색 매크로는 토큰 이름을 글자 그대로 받는다(빌드 때 토큰 표와 맞춘다) — 축마다 따로 적는다.
        const Axis arrAxis[] = {
            {float3{ 1.0f, 0.0f, 0.0f }, "X", EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "AxisX" ) )},
            {float3{ 0.0f, 1.0f, 0.0f }, "Y", EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "AxisY" ) )},
            {float3{ 0.0f, 0.0f, 1.0f }, "Z", EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "AxisZ" ) )},
        };
        ImDrawList* pDrawList = ImGui::GetWindowDrawList();
        for ( const Axis& axis : arrAxis )
        {
            const float32 screenX = axis._direction._x * right._x + axis._direction._y * right._y + axis._direction._z * right._z;
            const float32 screenY = -( axis._direction._x * up._x + axis._direction._y * up._y + axis._direction._z * up._z );
            const ImVec2  tip{ origin.x + screenX * length, origin.y + screenY * length };
            const ImU32   color = axis._color;
            pDrawList->AddLine( origin, tip, color, 2.0f );
            pDrawList->AddText( ImVec2{ tip.x + 2.0f, tip.y - ImGui::GetTextLineHeight() * 0.5f }, color, axis._pLabel );
        }
    }

    // 미리보기 씬 · 렌더 타깃 · 카메라 계산(ImGui 없음)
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
        , _orbitDistance{ EditorPreviewViewportInternal::kDefaultDistance }
        , _orbitYaw{ EditorPreviewViewportInternal::kDefaultYaw }
        , _orbitPitch{ EditorPreviewViewportInternal::kDefaultPitch }
        , _fieldOfViewY{ EditorPreviewViewportInternal::kDefaultFieldOfViewY }
        , _sceneKey{}
        , _floor{}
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
        SceneSubsystem& sceneManager = editor::getSubsystem<SceneSubsystem>();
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

        _targetID = editor::getSubsystem<EditorRenderViewSubsystem>().allocatePreviewTarget();
        return true;
    }

    bool EditorPreviewViewport::attachScene( Scene& scene, SceneKey sceneKey )
    {
        if ( _pScene != nullptr || sceneKey.isActive() )
            return false;
        _pScene     = &scene;
        _sceneKey   = sceneKey;
        _bOwnsScene = SW_FALSE;
        _targetID   = editor::getSubsystem<EditorRenderViewSubsystem>().allocatePreviewTarget();
        return true;
    }

    void EditorPreviewViewport::shutdown()
    {
        if ( _targetID != 0 )
            EditorUICommandQueueSubsystem::postToEditor( EditorUICommand::makeFreePreviewTarget( _targetID ) ); // 타깃은 게임 스레드가 가진다 — 놓기도 명령이다
        _targetID = 0;

        SceneSubsystem* pSceneManager      = findSubsystem<SceneSubsystem>();
        const bool      bDestroyOwnedScene = _bOwnsScene && _pScene != nullptr && pSceneManager != nullptr; // 붙인 씬은 가진 쪽이 정리한다
        if ( bDestroyOwnedScene )
            (void)pSceneManager->destroyPreviewScene( _pScene ); // 매니저가 먼저 종료했으면 그 shutdown 이 이미 정리했다
        _pScene              = nullptr;
        _bOwnsScene          = SW_FALSE;
        _sceneKey            = nullopt;
        _floor               = GameObjectHandle{};
        _submittedFrameCount = 0;
    }

    uint64 EditorPreviewViewport::getRenderTarget() const
    {
        if ( _targetID == 0 )
            return 0;
        const EditorPreviewTargetState* pTarget = editor::getSubsystem<EditorRenderViewSubsystem>().findUIPreviewTargetState( _targetID );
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
        const float32 distance = MathUtil::max( radius, kMinDistance ) / MathUtil::sin( _fieldOfViewY * 0.5f );
        setOrbit( center, distance, _orbitYaw, _orbitPitch );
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
        outProjection           = float4x4::makePerspectiveFieldOfView( _fieldOfViewY, aspectRatio, EditorPreviewViewportInternal::kNearPlane, EditorPreviewViewportInternal::kFarPlane );
    }

    void EditorPreviewViewport::computeViewBasis( float3& outForward, float3& outRight, float3& outUp ) const
    {
        // 오른쪽은 위쪽 축과 시선의 외적, 카메라 위쪽은 시선과 오른쪽의 외적이다.
        outForward = float3{ -MathUtil::sin( _orbitYaw ) * MathUtil::cos( _orbitPitch ), -MathUtil::sin( _orbitPitch ), -MathUtil::cos( _orbitYaw ) * MathUtil::cos( _orbitPitch ) };
        outRight   = float3{ outForward._z, 0.0f, -outForward._x }.normalized();
        outUp      = float3{ outForward._y * outRight._z, outForward._z * outRight._x - outForward._x * outRight._z, -outForward._y * outRight._x };
    }

    void* EditorPreviewViewport::acquireTargetTexture( const float2& size ) const
    {
        EditorRenderViewSubsystem&      views        = editor::getSubsystem<EditorRenderViewSubsystem>();
        const uint32                    targetWidth  = static_cast<uint32>( size._x );
        const uint32                    targetHeight = static_cast<uint32>( size._y );
        const EditorPreviewTargetState* pTarget      = views.findUIPreviewTargetState( _targetID );
        // 타깃은 게임 스레드가 만든다 — 크기가 다르거나 아직 없으면 명령을 보내고, 다음 UI 프레임부터 받은 값을 읽는다(같은 크기를 두 번 보내도 적용 쪽이 견준다).
        const bool bNeedsFit = _targetID != 0 && ( pTarget == nullptr || EditorViewRect::needsResize( pTarget->_state._requestedWidth, pTarget->_state._requestedHeight, targetWidth, targetHeight ) );
        if ( bNeedsFit )
            EditorUICommandQueueSubsystem::postToEditor( EditorUICommand::makeFitPreviewTarget( _targetID, targetWidth, targetHeight ) );
        return pTarget != nullptr ? pTarget->_state._pTextureID : nullptr;
    }

    void EditorPreviewViewport::submitView()
    {
        EditorRenderViewSubsystem&      views   = editor::getSubsystem<EditorRenderViewSubsystem>();
        const EditorPreviewTargetState* pTarget = views.findUIPreviewTargetState( _targetID );
        if ( pTarget == nullptr || _sceneKey.has_value() == false )
            return;
        // 렌더 타깃의 실제 크기로 비율을 잡는다(다시 만들기 전 프레임은 옛 크기다).
        const float32 aspect = static_cast<float32>( pTarget->_state._width ) / static_cast<float32>( MathUtil::max( 1u, pTarget->_state._height ) );
        float4x4      viewProj{};
        float3        eye{};
        computeViewProjection( aspect, viewProj, eye );
        views.submitPreviewView( _targetID, *_sceneKey, viewProj, eye );
        ++_submittedFrameCount;
        requestScreenshotIfAsked();
    }

    void EditorPreviewViewport::requestScreenshotIfAsked()
    {
        // 다 그려진 그림만 찍는다. 주 화면 캡처와 같은 판정(`CaptureReadiness`: 이 씬의 에셋 일, 이 씬을 그린 하위 렌더러가 PSO 때문에 빠뜨린 배치). 프레임 수를 어림하지 않는다.
        // 프레임마다 오는 길이라 요청이 없으면(경로가 빔) 준비 판정(씬 훑기)을 하지 않는다.
        const AbsolutePath path = gv_editorPreviewScreenshot.getPath();
        if ( path.empty() )
            return;
        const bool bNotReady = _pScene == nullptr || _sceneKey.has_value() == false || CaptureReadiness::countPendingJobs( _pScene->getObjectManager(), *_sceneKey ) != 0;
        if ( bNotReady )
            return;
        if ( requestImageFile( path ) == 0 )
            return;
        SW_LOG_INFO_ID( "PreviewViewport.Screenshot", "Preview viewport screenshot (scene key %#) -> %#", _sceneKey->getPreviewKey(), path.c_str() );
        gv_editorPreviewScreenshot.set( {} ); // 한 번만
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
        return findObjectInScene( _pScene, _floor ) != nullptr;
    }

    void EditorPreviewViewport::setFloorVisible( bool bVisible )
    {
        GameObject* pFloor = findObjectInScene( _pScene, _floor );
        if ( pFloor != nullptr && pFloor->isActiveSelf() != bVisible )
            pFloor->setActive( bVisible );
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
                pFloor->setMeshID( "Plane" );
                pFloor->setLocalPosition( float3{ 0.0f, environment._floorHeight, 0.0f } );
                pFloor->setLocalScale( float3{ environment._floorSize, 1.0f, environment._floorSize } );
                _floor = pFloorObject->getHandle();
                ++spawnedCount;
            }
        }
        if ( environment._bSky )
        {
            GameObject*   pSkyObject = pManager->createGameObject( hashed_string( "PreviewSky" ) );
            SkyComponent* pSky       = pSkyObject != nullptr ? pSkyObject->addComponent<SkyComponent>() : nullptr;
            if ( pSky != nullptr )
                ++spawnedCount;
        }
        if ( spawnedCount != requestedCount )
        {
            SW_LOG_ERROR_ID( "EditorPreviewViewport.EnvironmentSpawnFailed", "Preview environment spawned %# of %# requested objects - the preview lighting is incomplete", spawnedCount, requestedCount );
            return false;
        }
        return true;
    }
} // namespace sw::editor
