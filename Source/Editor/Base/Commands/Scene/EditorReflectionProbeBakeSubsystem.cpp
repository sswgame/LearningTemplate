#include "pch.h"

#include "Editor/Base/Commands/Scene/EditorReflectionProbeBakeSubsystem.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"
#include "Dev/Tools/Client/Capture/SceneCapture.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Job/EditorBackgroundJob.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/View/EditorFrameStepRegistration.h"
#include "Editor/Base/Workspace/View/EditorRenderViewSubsystem.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Lighting/ReflectionProbeAsset.h"
#include "Engine/Rendering/Graphics/Lighting/ReflectionProbeFaceSet.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderViewCollector.h"
#include "Engine/Rendering/Renderer/Pipeline/GBufferLayout.h"
#include "Engine/Rendering/Renderer/RenderThread.h"
#include "Engine/Rendering/Visual/Component/ReflectionProbeComponent.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Scene/Scene.h"

namespace sw::editor
{
    namespace
    {
        struct EditorReflectionProbeBakeSubsystemInternal
        {
            /** @brief @p camera 로 몇 장 그린 뒤 `LitColor` 를 읽어 @p outFace 의 바이트 · 행 간격에 담습니다(풀지 않는다). */
            static expected<void> captureFace( SceneCapture& sceneCapture, Scene& scene, CameraComponent& camera, uint32 size, ReflectionProbeFaceSet::Capture& outFace )
            {
                outFace._bytes.clear();
                // 씬 → 패킷은 이 스레드가, 그리기 · 읽기는 렌더 스레드가 한다(`SceneCapture`). 읽는 것은 후처리 앞의 조명 결과(`LitColor`)다.
                SceneCapture::Request request{};
                request._view._settings       = RenderViewCollector::makeMainSettings( &camera, RenderViewCollector::kCaptureAutoScale );
                request._view._viewProj       = camera.getViewProjectionMatrix( 1.0f );
                request._view._cameraPosition = camera.getCameraPosition();
                request._view._width          = size;
                request._view._height         = size;
                request._attachmentName       = GBufferLayout::kLitColorName; // 하늘 · 반투명 뒤, 블룸 · 톤맵 앞, RGBA16F
                SceneCapture::Result result;
                if ( sceneCapture.capture( scene, request, result ) == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "the capture renderer could not draw or read LitColor" } );
                const bool bExpectedLayout = result._format == RHIFormat::R16G16B16A16_FLOAT && result._layout._width == size && result._layout._height == size;
                if ( bExpectedLayout == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "LitColor is not an RGBA16F target of the capture size - the deferred pipeline changed" } );
                // 풀기(half → float)는 여기서 하지 않는다 - GPU 가 없어도 되는 CPU 일이라 워커가 접기 · 거르기와 함께 한다(`ReflectionProbeFaceSet::makeProbeData`).
                outFace._bytes    = std::move( result._bytes );
                outFace._rowBytes = result._layout._rowBytes;
                outFace._size     = size;
                return {};
            }

            /** @brief 프로브 하나를 면 여섯으로 찍어 @p outFaceSet 에 담습니다. 실패하면 그 까닭입니다. */
            static expected<void> captureProbe( SceneCapture& sceneCapture, Scene& scene, const ReflectionProbeComponent& probe, ReflectionProbeFaceSet& outFaceSet )
            {
                outFaceSet             = ReflectionProbeFaceSet{};
                const bool bCannotBake = sceneCapture.getDevice() == nullptr || scene.getObjectManager() == nullptr;
                if ( bCannotBake )
                    return unexpected( Error{ Error::Type::InvalidArgument, "the reflection probe baker is not initialized" } );
                // 찍는 카메라는 찍는 동안만 씬에 둔다. 씬의 경로로 얻은 머티리얼은 게임 루프가 틱마다 올리지만 베이크는 루프 밖이다 — 여기서 올린다.
                EditorSubsystem::getSubsystem<AssetManager>().getAssetCache<MaterialCache>().initializePending( sceneCapture.getDevice() );
                GameObjectManager& manager       = *scene.getObjectManager();
                GameObject*        pCameraObject = manager.createGameObject( hashed_string( "ReflectionProbeCaptureCamera" ) );
                CameraComponent*   pCamera       = pCameraObject != nullptr ? pCameraObject->addComponent<CameraComponent>() : nullptr;
                if ( pCamera == nullptr )
                {
                    if ( pCameraObject != nullptr )
                        manager.destroyGameObject( pCameraObject );
                    return unexpected( Error{ Error::Type::ExternalFailure, "the capture camera could not be created" } );
                }
                outFaceSet                   = probe.makeFaceSet( EditorSubsystem::getSubsystem<EngineConfig>()._render._reflectionProbeFilterMipCount );
                const float3 capturePosition = outFaceSet._capturePosition;
                pCamera->setFieldOfViewY( MathUtil::kHalfPi );
                pCamera->setNearPlane( ReflectionProbeFaceSet::kCaptureNearPlane );
                pCamera->setFarPlane( ReflectionProbeFaceSet::kCaptureFarPlane );
                Subscription captureCut; // 찍는 동안 다른 컷(시퀀서 미리보기) · 직접 고른 카메라 위에 선다
                manager.getCameraRegistry().setCutCamera( captureCut, pCamera );

                expected<void> captured{};
                for ( uint32 faceIndex = 0; faceIndex < ReflectionProbeAsset::kFaceCount && captured.has_value(); ++faceIndex )
                {
                    ReflectionProbeFaceSet::Capture& face = outFaceSet._arrFace[faceIndex];
                    pCamera->setLocalPosition( capturePosition );
                    pCamera->lookAt( capturePosition + face._forward );
                    manager.flushSceneTransforms();
                    // 접기는 실제로 그린 카메라를 읽는다 - 카메라 오브젝트의 요 · 피치와 먼 면(시야 거리 설정)을 거친 값이다.
                    face._viewProj = pCamera->getViewProjectionMatrix( 1.0f );
                    face._forward  = pCamera->getCameraForward();
                    captured       = captureFace( sceneCapture, scene, *pCamera, face._size, face );
                }
                captureCut.reset();
                manager.destroyGameObject( pCameraObject );
                return captured;
            }

            /**
             * @brief @p renderThread 로 찍기 렌더러(엔진 기본 디퍼드 파이프라인)를 만들고 프로브마다 면 여섯을 찍습니다(GPU 일만). 게임 스레드에서 부릅니다.
             *        @p outListFaceSet 은 @p listProbe 와 같은 순서이고, 실패한 프로브의 자리는 빈 결과입니다. 처음 실패한 프로브에서 멈추고 그 까닭을 돌려줍니다.
             * @details 프로브 위치에 90° 정사각 카메라를 두고 면마다 디퍼드 파이프라인으로 그려 조명 결과(`LitColor`, 후처리 앞의 HDR)를 읽는다. 면 크기 · 옥타헤드럴 크기 · 표본 수는 프로브의 칸이다.
             *          CPU 로 접고 거르는 일은 `ReflectionProbeFaceSet::makeProbeData` 다(에디터가 워커에 맡긴다).
             *          렌더러는 자기 것(`SceneCapture`)이라 주 렌더러의 상태를 건드리지 않는다(`PortraitRenderer` 와 같은 격리). 씬은 찍을 씬 그대로다 — 찍는 동안만
             *          카메라 오브젝트 하나를 씬에 두고 컷 자리(`CameraRegistry::setCutCamera`)를 쥔 뒤 지운다(놓으면 앞의 컷 · 직접 고른 카메라가 그대로 이어진다).
             *          포워드가 아니라 디퍼드인 까닭: 포워드 파이프라인의 SceneColor 는 RGBA8 이라 1 을 넘는 빛이 잘린다. 디퍼드의 LitColor 는 RGBA16F 이고 하늘 · 반투명까지 들어간 뒤다.
             */
            [[nodiscard]] static expected<void> captureProbes( RenderThread& renderThread, Scene& scene, const vector<ReflectionProbeComponent*>& listProbe,
                                                               vector<ReflectionProbeFaceSet>& outListFaceSet )
            {
                outListFaceSet.clear();
                outListFaceSet.resize( listProbe.size() );
                SceneCapture   sceneCapture;
                expected<void> baked = sceneCapture.initialize( renderThread, EditorSubsystem::getSubsystem<EngineDefaultAssets>()._defaultDeferredPipeline.get() ) ? expected<void>{}
                                                                                                                                                                    : expected<void>{ unexpected( Error{ Error::Type::ExternalFailure, "the capture renderer (deferred pipeline) could not be created" } ) };
                for ( size_t probeIndex = 0; probeIndex < listProbe.size() && baked.has_value(); ++probeIndex )
                {
                    const ReflectionProbeComponent* pProbe = listProbe[probeIndex];
                    baked                                  = pProbe != nullptr ? captureProbe( sceneCapture, scene, *pProbe, outListFaceSet[probeIndex] ) : expected<void>{ unexpected( Error{ Error::Type::InvalidArgument, "a reflection probe in the list is null" } ) };
                }
                sceneCapture.shutdown();
                return baked;
            }
        };
    } // namespace

    /** @brief 접기 잡의 결과입니다. */
    struct EditorReflectionProbeFilterResult
    {
        ReflectionProbeAsset _data{};
        string               _error{};
        string               _assetPath{};
        uint64               _objectID{ 0 };
        bool                 _bSucceeded{ false };
    };

    /**
     * @brief 접기 잡의 입력입니다. UI 스레드가 만든다. 워커는 찍은 면(읽기만)과 글 사본만 본다.
     * @details 쓸 경로를 주지 않는다. 파일 쓰기 문(`AssetWriter`)은 알림 · 에디터 서비스를 찾으므로 UI 스레드에서만 부른다(`EditorSubsystem::findSubsystem` 은 다른 스레드에서 멈춘다).
     */
    struct EditorReflectionProbeFilterInput
    {
        shared_ptr<const ReflectionProbeFaceSet> _pFaceSet{};
        string                                   _assetPath{};
        uint64                                   _objectID{ 0 };

        /**
         * @brief 워커 본문(`EditorBackgroundJob::start`): 찍은 면을 풀고(half → float) 접고 거릅니다. `.reflprobe` 쓰기와 프로브에 넘기기는 결과를 받은 UI 스레드가 한다.
         * @details 종료 신호를 보지 않고 늘 싣는다(프로브 하나라 짧다).
         */
        static optional<EditorReflectionProbeFilterResult> filter( const EditorReflectionProbeFilterInput& input, const StopToken& /*stopToken*/ )
        {
            optional<EditorReflectionProbeFilterResult> result{ std::in_place };
            result->_assetPath        = input._assetPath;
            result->_objectID         = input._objectID;
            const expected<void> made = input._pFaceSet->makeProbeData( result->_data );
            result->_bSucceeded       = made.has_value();
            if ( made.has_value() == false )
                result->_error = StringUtil::toString( made.error() );
            if ( result->_bSucceeded && result->_data._listTexel.empty() )
            {
                result->_bSucceeded = false;
                result->_error      = "the baker produced no reflection data";
            }
            return result;
        }
    };

    SW_EDITOR_SUBSYSTEM( EditorReflectionProbeBakeSubsystem );
    SW_EDITOR_REGISTER( EditorGameStepRegistration, ReflectionProbeBake, { "reflectionProbeBake", EditorGameStepOrder::kBake + 1 }, &EditorBakeSubsystem::runFrame<EditorReflectionProbeBakeSubsystem> );

    SW_AUTOMATION_WATCH( editorReflectionProbeBakeCount, "Editor.ReflectionProbeBakeCount", "Times a lighting.bakeReflectionProbes run finished (or was canceled) in the active scene",
                         &EditorBakeSubsystem::tryGetRunCount<EditorReflectionProbeBakeSubsystem>, Render );
    SW_AUTOMATION_WATCH( editorReflectionProbeBakeRunning, "Editor.ReflectionProbeBakeRunning", "1 while a reflection probe bake is running over editor frames",
                         &EditorBakeSubsystem::tryGetRunning<EditorReflectionProbeBakeSubsystem>, Render );
    SW_AUTOMATION_WATCH( editorBakedReflectionProbeCount, "Editor.BakedReflectionProbeCount", "Reflection probes of the active scene with usable baked data",
                         &EditorBakeSubsystem::tryGetBakedTargetCount<ReflectionProbeComponent>, Render );

    /**
     * @brief 에디터 커맨드 "Bake Reflection Probes"(`lighting.bakeReflectionProbes`) — Build 메뉴와 커맨드 팔레트에서 활성 씬의 반사 프로브를 GPU 로 베이크합니다.
     * @details 선택한 오브젝트 중 반사 프로브가 있으면 그것만, 없으면 씬의 모든 반사 프로브를 베이크한다(`lighting.bakeProbes` 와 같은 나눔).
     *          커맨드는 베이크 세션을 시작만 한다. 베이크는 에디터 프레임에 프로브 단위로 나눠 돌고(그 규칙은 세션 헤더), 진행은 상태줄에 보인다.
     *          편집 상태에서만 켜진다(레지스트리가 묻는 편집 허용 답). 플레이 중에 구우면 플레이가 움직인 오브젝트를 찍는다.
     */
    SW_EDITOR_COMMAND( ReflectionProbeBake, "lighting.bakeReflectionProbes", "Bake Reflection Probes", "Captures the selected (or every) reflection probe on the GPU (.reflprobe next to the scene)",
                       EditorCommandInfo( "Lighting", SW_EDITOR_ICON_NAME( "LightGlobal" ) ).inMenu( EditorMenuType::Build, 3320 ),
                       &EditorBakeSubsystem::requestBake<EditorReflectionProbeBakeSubsystem>, &EditorBakeSubsystem::isCommandEnabled, SceneUnrecorded, nullptr ); // 굽기 작업을 시작한다 — 씬 기록이 아니다

    EditorReflectionProbeBakeSubsystem::EditorReflectionProbeBakeSubsystem()
        : EditorBakeSubsystem{
              { "Bake Reflection Probes", "Nothing to bake - add a Reflection Probe", "probe(s)" }
    },
        _pFilterJob{ make_unique<EditorBackgroundJob<EditorReflectionProbeFilterInput, EditorReflectionProbeFilterResult>>() }
    {
    }

    EditorReflectionProbeBakeSubsystem::~EditorReflectionProbeBakeSubsystem() = default; // 잡의 상태는 shared_ptr 라 도는 워커가 있어도 이 객체보다 오래 산다

    void EditorReflectionProbeBakeSubsystem::collectTargets( GameObjectManager& manager, vector<uint64>& outListObjectID ) const
    {
        collectTargetsOf<ReflectionProbeComponent>( manager, outListObjectID );
    }

    const utf8* EditorReflectionProbeBakeSubsystem::findStartBlocker() const
    {
        // 버린 요청(`onFinish`)은 대기가 아니다 — 도는 워커가 남아도 그 결과는 세대가 버리므로 새 베이크를 막지 않는다.
        return _pFilterJob->isPending() ? "the previous bake is still filtering a probe - try again in a moment" : nullptr;
    }

    void EditorReflectionProbeBakeSubsystem::bakeSlice( Scene& scene )
    {
        // 앞 프로브의 접기(워커)가 끝났으면 쓰고 넘기고, 아직이면 이 프레임은 기다린다 - 잡은 한 번에 하나다.
        EditorReflectionProbeFilterResult result;
        const AsyncLoadState              poll = _pFilterJob->take( result );
        if ( poll == AsyncLoadState::Pending )
            return;
        if ( poll == AsyncLoadState::Ready )
            applyResult( result );
        if ( hasNextTarget() == false )
        {
            finish( false );
            return;
        }
        // 찍기(GPU)는 프레임마다 하나다. 그 프로브의 접기는 다음 프레임들에 워커가 한다.
        captureNextProbe( scene );
    }

    void EditorReflectionProbeBakeSubsystem::applyResult( EditorReflectionProbeFilterResult& result )
    {
        if ( result._bSucceeded == false )
        {
            reportFailure( result._error );
            return;
        }
        ReflectionProbeComponent* pProbe = findTargetOf<ReflectionProbeComponent>( result._objectID );
        if ( pProbe == nullptr )
        {
            reportFailure( "a reflection probe was removed before its bake finished" );
            return;
        }
        // 파일은 넘기기 직전에 쓴다. 취소 · 사라진 프로브의 결과는 여기까지 오지 않아 파일을 남기지 않는다.
        if ( writeBaked( result._assetPath, result._data ) == false )
            return;
        const uint32 resolution = result._data._resolution;
        if ( pProbe->applyProbeData( std::move( result._data ), result._assetPath ) == false )
        {
            reportFailure( "the baked reflection does not fit the probe" );
            return;
        }
        SW_LOG_INFO_ID( "EditorReflectionProbeBake.BakedReflectionProbeX", "Baked reflection probe '%#' (%#x%# octahedral)", result._assetPath.c_str(), resolution, resolution );
        recordBakedTarget();
    }

    void EditorReflectionProbeBakeSubsystem::captureNextProbe( Scene& scene )
    {
        const uint64              objectID = takeNextTarget();
        ReflectionProbeComponent* pProbe   = findTargetOf<ReflectionProbeComponent>( objectID );
        if ( pProbe == nullptr )
        {
            reportFailure( "a reflection probe was removed before it was baked" );
            return;
        }
        // 찍기는 렌더 스레드가 명령으로 한다 — 장치가 붙은 렌더 스레드가 없으면(헤드리스) 찍지 않는다.
        RenderThread* const pRenderThread = EditorSubsystem::findSubsystem<RenderThread>();
        if ( pRenderThread == nullptr || pRenderThread->isAttached() == false )
        {
            reportFailure( "no render thread with a graphics device" );
            return;
        }
        // 쓸 경로는 찍기 전에 정한다(워커는 경로 사본을 받는다). 쓸 자리가 없으면 찍지 않는다.
        const string assetPath = resolveOutputPath( scene, &pProbe->getOwner(), ReflectionProbeAsset::kExtension );
        if ( assetPath.empty() )
            return;
        // 프로브 하나씩 찍는다 — 씬 → 패킷은 이 스레드가, 그리기 · 읽기는 렌더 스레드가 명령으로 한다(`captureProbes`).
        vector<ReflectionProbeComponent*> listProbe;
        listProbe.push_back( pProbe );
        vector<ReflectionProbeFaceSet> listFaceSet;
        const expected<void>           captured = EditorReflectionProbeBakeSubsystemInternal::captureProbes( *pRenderThread, scene, listProbe, listFaceSet );
        if ( captured.has_value() == false || listFaceSet.empty() )
        {
            reportFailure( captured.has_value() ? string( "the baker captured nothing" ) : StringUtil::toString( captured.error() ) );
            return;
        }
        EditorReflectionProbeFilterInput input;
        input._pFaceSet  = make_shared<const ReflectionProbeFaceSet>( std::move( listFaceSet[0] ) );
        input._assetPath = assetPath;
        input._objectID  = objectID;
        _pFilterJob->start<&EditorReflectionProbeFilterInput::filter>( "EditorReflectionProbeFilter", std::move( input ) );
    }

    void EditorReflectionProbeBakeSubsystem::onFinish()
    {
        _pFilterJob->discard(); // 끝난 결과는 지우고 아직 도는 접기의 결과는 세대가 버린다
    }
} // namespace sw::editor
