#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Packet/RenderPacketBuilder.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Engine/Base/DevCallTable.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Gameplay/UserSettings/UserSettingsVariables.h"
#include "Engine/Rendering/Graphics/Canvas/CanvasOverlays.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/GPUUploadQueue.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Renderer/Diagnostics/IRenderFrameSink.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFramePacket.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFrameSettings.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderView.h"
#include "Engine/Rendering/Visual/MeshLODSubsystem.h"
#include "Engine/Text/FontSubsystem.h"
#include "Engine/Text/GlyphCache.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/World/UIWidgetComponentSubsystem.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"

namespace sw
{
    RenderPacketBuilder::RenderPacketBuilder()
        : _packetScratch{ nullptr }
        , _gpuUploadQueue{ nullptr }
        , _scene{}
        , _views{}
        , _previews{}
        , _listSteppedLODView{}
    {
    }

    RenderPacketBuilder::~RenderPacketBuilder() = default;

    void RenderPacketBuilder::initialize( IRHIDevice& device, TaskSubsystem* pTaskManager )
    {
        _scene.initialize( device );
        if ( _packetScratch == nullptr )
            _packetScratch = make_unique<RenderFramePacket>();
        if ( _gpuUploadQueue == nullptr )
            _gpuUploadQueue = make_unique<GPUUploadQueue>();
        _views.initialize();
        // 미리보기 씬도 주 화면과 같은 디바이스 규칙(배치 합치기)으로 채운다.
        _previews.initialize( device );
        _gpuUploadQueue->linkDevice( &device, pTaskManager );
    }

    void RenderPacketBuilder::shutdown()
    {
        _scene.shutdown();
        // 미리보기 빌더도 머티리얼 · 인스턴스를 든다 — 디바이스가 살아 있을 때 놓는다.
        _previews.clear();
    }

    void RenderPacketBuilder::destroy()
    {
        // 만든 순서(initialize)의 역순이다.
        _previews.clear();
        _views.destroy();
        _gpuUploadQueue.reset();
        _packetScratch.reset();
        _scene.destroy();
    }

    bool RenderPacketBuilder::isInitialized() const
    {
        return _packetScratch != nullptr && _scene.isCreated();
    }

    bool RenderPacketBuilder::shouldMergeBatchesAcrossMaterials() const
    {
        return _scene.shouldMergeBatchesAcrossMaterials();
    }

    RenderFramePacket& RenderPacketBuilder::beginPacket()
    {
        RenderFramePacket& packet = *_packetScratch;
        packet.resetForFrame();
        packet._bValid = 1;
        // 렌더 설정 스위치는 여기서 한 번 뜬다(게임 스레드) — 이 패킷을 짓는 쪽(그림자 텍셀 스냅)과 렌더 스레드가 같은 값을 본다.
        packet._settings = RenderFrameSettings::capture();
        // 패킷 밖 소비자(텍스처 로드 워커 · 업로드 펌프)의 사본도 같은 자리에서 다시 뜬다.
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
            engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<TextureCache>().refreshQualitySettings();
        return packet;
    }

    void RenderPacketBuilder::populateScene( RenderFramePacket& packet, const FrameViewports& views, const ViewCameraProviderDelegate& sceneViewCameraProvider,
                                             Scene* pActiveScene, RealSeconds renderDeltaTime, const RHI& rhi, const FrameRenderer* pFrameRenderer )
    {
        const ViewportTarget& mainOutput = views.getMainOutput();
        packet._outputRenderTarget       = mainOutput._renderTarget;
        // 크기는 여기서 한 번 푼다 — 대상의 0 은 "백버퍼(스왑체인) 크기" 라는 뜻이고, 패킷은 늘 실제 픽셀 수를 싣는다(읽는 쪽이 0 을 저마다 풀다가 렌즈 플레어는 0 을 "빈 화면" 으로 읽어 그리지 않았다).
        const bool bBackBufferSize = mainOutput._width == 0 || mainOutput._height == 0;
        packet._viewportWidth      = bBackBufferSize ? rhi.getDevice().getBackBufferExtent()._width : mainOutput._width;
        packet._viewportHeight     = bBackBufferSize ? rhi.getDevice().getBackBufferExtent()._height : mainOutput._height;

        if ( pActiveScene == nullptr )
        {
            // 스냅샷을 채우지 않는 프레임이다(게임 재시작이 씬을 닫은 사이). 다시 쓰는 패킷에 앞 씬의 인스턴스가 남으면 "주 시점 없이 3D 내용을 실은 패킷" 이 된다.
            packet._gpuScene = GPUSceneSnapshot{};
            return;
        }

        // 순서가 계약이다: 빛 · 하늘 → 주 시점(카메라 · 안개 · 투명 정렬 축) → 주 시점 그림자 → 추가 뷰 → 추가 뷰 그림자 → LOD 뷰 → 스냅샷.
        const RenderPacketSceneCollector::KeyLights lights   = _scene.collectLights( packet, *pActiveScene );
        const RenderPacketViewSetup::MainView       mainView = _views.populateMainView( packet, views, sceneViewCameraProvider, *pActiveScene, pFrameRenderer );
        if ( mainView._pCamera != nullptr )
            _scene.applyMainCamera( packet, *pActiveScene, *mainView._pCamera );
        // 그림자 배치는 카메라가 정해진 뒤에 만든다 — 볼륨을 카메라가 보는 곳에 맞추는 빛이 있다.
        _scene.populateShadows( packet, lights );
        const bool bExtraCameraCut = _views.collectExtraViews( packet, views, *pActiveScene, mainView, renderDeltaTime, pFrameRenderer );
        _scene.populateViewShadows( packet, lights );
        _scene.updateLODViews( packet, *pActiveScene, mainView._bCameraCut || bExtraCameraCut );
        _scene.populateGPUSceneSnapshot( packet, pActiveScene, _gpuUploadQueue.get() );
        SW_DEV_CALL( _renderFrame, onPacketBuilt( packet ) );
    }

    void RenderPacketBuilder::advanceLODViews( Scene& activeScene )
    {
        GameObjectManager* const pObjects = activeScene.getObjectManager();
        if ( pObjects == nullptr )
            return;
        // 지난 패킷이 넣은 뷰는 씬마다 다르다 — 사본을 따로 들지 않고 그 씬이 쥔 것에서 시작한다.
        _listSteppedLODView = pObjects->getSubsystem<MeshLODSubsystem>().getViews()._listView;
        if ( _views.updateSteppedLODViews( activeScene, _listSteppedLODView ) )
            RenderPacketSceneCollector::setLODViews( *pObjects, _listSteppedLODView );
    }

    void RenderPacketBuilder::populateScenePreviews( RenderFramePacket& packet, const FrameViewports& views, const SceneSubsystem& sceneManager, RealSeconds renderDeltaTime )
    {
        _previews.populate( packet, views, sceneManager, renderDeltaTime, _gpuUploadQueue.get() );
    }

    void RenderPacketBuilder::resolveMarkerInstanceSlots( RenderFramePacket& packet, const UISubsystem* pUISystem, const Scene* pActiveScene ) const
    {
        _scene.resolveMarkerInstanceSlots( packet, pUISystem, pActiveScene );
    }

    void RenderPacketBuilder::populateCanvas( RenderFramePacket& packet, bool bSceneMain, UISubsystem* pUISystem, FontSubsystem* pFontSubsystem, const RHI* pRHI )
    {
        // 캔버스(화면 2D) — 런타임 UI 가 칠한 목록(내용 번호가 같으면 렌더러가 사각형을 다시 올리지 않는다), 등록된 겹치기는 그 위에.
        // 글리프 아틀라스의 새 구간은 칠한 것이 없어도 늘 넘긴다(렌더러의 거울이 게임 스레드의 페이지와 어긋나지 않게).
        const bool bUIReady = pUISystem != nullptr && pUISystem->isInitialized();
        if ( bUIReady )
            pUISystem->completePaint(); // 아래 겹치기 · 아틀라스 올리기가 글리프 캐시를 쓴다. 띄운 UI 그리기는 그 앞의 씬 패킷 짓기와 겹쳤다
        const bool bSubmitMainCanvas = bSceneMain == false && bUIReady && pUISystem->getPaintState().getCanvas().isEmpty() == false;
        if ( bSubmitMainCanvas )
        {
            const UIScreenMarkers& markers  = engine::EngineScopeUtil::getSubsystem<UIWidgetComponentSubsystem>().getMarkers();
            packet._canvas._pMainOutput     = pUISystem->getPaintState().getSharedCanvas(); // 포인터만 싣는다(베끼지 않는다)
            packet._canvas._listAnchor      = markers.getCanvasAnchors();                   // 화면 마커 위치 — 사각형과 달리 프레임마다 바뀐다
            packet._canvas._contentRevision = pUISystem->getPaintState().getCanvasRevision();
            // GPU 가 투영하는 마커 — 월드 점만 싣고 화면 좌표는 렌더러의 컴퓨트(`CanvasRenderer::MarkerProjection::record`)가 앵커 원소에 쓴다. 켜진 마커가 없으면 싣지 않는다.
            if ( markers.getGPUMarkerCount() > 0 )
            {
                packet._canvas._listMarker = markers.getGPUMarkers();
                packet._canvas._markerView = markers.getGPUMarkerView();
            }
        }
        if ( bUIReady )
        {
            engine::EngineScopeUtil::getSubsystem<UIWidgetComponentSubsystem>().appendWorldCanvases( packet._canvas._listTarget ); // 월드 공간 UI 의 렌더 텍스처
            pUISystem->onCollectCanvasTargets().broadcast( packet._canvas._listTarget );                                           // 화면 스택 밖 화면(에디터 UI 미리보기)
        }
        // 개발 겹치기(디버그 HUD · 디버그 드로우 · 테스트 그림 — 개발 도구가 `CanvasOverlayRegistration` 으로 등록한다)를 등록이 밝힌 층(주 출력 UI 위 · 개발 겹치기 층)에 칠한다. 등록이 없으면(배포본) 값도 만들지 않는다.
        // 글리프 캐시의 프레임 시계다(프로파일러 프레임 수는 꺼지면 늘 0 이라 래스터화 예산이 되살아나지 않는다). 캐시가 없으면 글리프를 그리지 않으므로 값이 쓰이지 않는다.
        const bool bPaintOverlays = bSceneMain == false && CanvasOverlays::getCount() > 0 && pRHI != nullptr && pRHI->hasDevice();
        if ( bPaintOverlays )
        {
            const uint32         canvasWidth  = packet._viewportWidth; // 씬 채우기가 백버퍼 크기까지 풀어 두었다(`RenderPacketBuilder::populateScene`)
            const uint32         canvasHeight = packet._viewportHeight;
            CanvasOverlayContext context{};
            context._pViewProj       = packet._bHasViewProj == SW_TRUE ? &packet._viewProj : nullptr;
            context._targetSize      = float2{ static_cast<float32>( canvasWidth ), static_cast<float32>( canvasHeight ) };
            context._pFontSubsystem  = pFontSubsystem;
            context._glyphFrameIndex = pFontSubsystem != nullptr && pFontSubsystem->isInitialized() ? pFontSubsystem->getGlyphCache().getFrameIndex() : 0;
            CanvasOverlayTarget target{ packet._canvas, context._targetSize, packet._outputRenderTarget != nullptr };
            CanvasOverlays::paintAll( context, target );
        }
        if ( pFontSubsystem != nullptr && pFontSubsystem->isInitialized() )
        {
            packet._deltas._pAtlasSource = &pFontSubsystem->getGlyphCache().getAtlas();
            packet._deltas._pAtlasSource->takeUploads( packet._deltas._listAtlasUpload );
        }
        // 색각 보정 — UI 는 톤맵 뒤라 캔버스 셰이더가 직접 건다(사용자 설정 accessibility.colorVision, 범위 밖은 끔).
        packet._canvas._colorVisionMode = static_cast<uint32>( gv_colorVisionMode ); // 0..3 은 정의가 지킨다(`SW_GLOBAL_VARIABLE_RANGE`)
    }
} // namespace sw
