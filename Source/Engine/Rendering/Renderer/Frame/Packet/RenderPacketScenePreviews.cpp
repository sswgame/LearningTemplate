#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/GPUUploadQueue.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFramePacket.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderPacketBuilder.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderViewScheduler.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    RenderPacketBuilder::ScenePreviews::ScenePreviews()
        : _listEntry{}
        , _viewScheduler{ make_unique<RenderViewScheduler>() }
        , _pDevice{ nullptr }
        , _viewClock{ 0.0 }
    {
    }

    RenderPacketBuilder::ScenePreviews::~ScenePreviews() = default;

    void RenderPacketBuilder::ScenePreviews::initialize( IRHIDevice& device )
    {
        _pDevice = &device;
        for ( ScenePreviewEntry& entry : _listEntry )
        {
            entry._collector->initialize( device );
        }
    }

    void RenderPacketBuilder::ScenePreviews::clear()
    {
        for ( ScenePreviewEntry& entry : _listEntry )
        {
            entry._collector->shutdown();
        }
        _listEntry.clear();
        _viewScheduler->clear();
    }

    RenderPacketBuilder::ScenePreviews::ScenePreviewEntry& RenderPacketBuilder::ScenePreviews::getOrCreateEntry( SceneKey sceneKey )
    {
        ScenePreviewEntry* pFound = VectorUtil::findBy<&ScenePreviewEntry::_sceneKey>( _listEntry, sceneKey );
        if ( pFound != nullptr )
            return *pFound;
        ScenePreviewEntry created;
        created._collector = make_unique<RenderPacketSceneCollector>();
        created._collector->initialize( *_pDevice );
        created._sceneKey = sceneKey;
        _listEntry.push_back( std::move( created ) );
        return _listEntry.back();
    }

    void RenderPacketBuilder::ScenePreviews::populate( RenderFramePacket& packet, const FrameViewports& views, const SceneSubsystem& sceneManager, RealSeconds renderDeltaTime, GPUUploadQueue* pUploadQueue )
    {
        _viewClock += static_cast<float64>( MathUtil::max( 0.0f, renderDeltaTime.count() ) );
        packet._scenePreviewCount = 0;
        packet._deltas._listRetiredSceneKey.clear();
        if ( _pDevice == nullptr )
            return; // 기동 단계가 디바이스를 주기 전이다(`initialize`)

        // 갱신 상한과 예산 안에서 돌아가며 그린다. 미룬 뷰는 채우지도 않는다 — 씬의 더티는 레지스트리에 남아 다음에 채울 때 받는다(`GPUSceneBuilder::populateMeshesFromScene` 의 배압과 같은 길).
        // 그리지 않는 패킷(`FrameDrawMode::SimulationOnly`)은 렌더 스레드가 미리보기를 읽지 않아 채우지 않는다.
        const uint32                   requestCount = packet._drawMode == FrameDrawMode::Draw ? MathUtil::min( views._previewViewCount, kMaxPreviewSceneView ) : 0u;
        RenderViewScheduler::Candidate arrCandidate[kMaxPreviewSceneView]{};
        uint8                          arrListed[kMaxPreviewSceneView]{};
        uint8                          arrRender[kMaxPreviewSceneView]{};
        if ( requestCount > 0 )
        {
            const RenderSettings& settings = engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render;
            for ( uint32 requestIndex = 0; requestIndex < requestCount; ++requestIndex )
            {
                const PreviewSceneView&         request   = views._arrPreviewView[requestIndex];
                RenderViewScheduler::Candidate& candidate = arrCandidate[requestIndex];
                candidate._viewID                         = request._target._renderTarget.getPacked(); // 타깃이 바뀌면 처음 보는 뷰다
                candidate._updateRate                     = settings._maxPreviewUpdateRate;
                candidate._bVisible                       = request._target.isValid() && sceneManager.findPreviewScene( request._sceneKey ) != nullptr ? SW_TRUE : SW_FALSE;
                candidate._bBudgeted                      = _viewScheduler->hasRendered( candidate._viewID ) ? SW_TRUE : SW_FALSE; // 빈 타깃은 예산 · 갱신 상한과 상관없이 이번 프레임에 그린다
            }
            RenderViewBudget budget;
            budget._maxViewCount = settings._maxPreviewViewsPerFrame;
            (void)_viewScheduler->schedule( _viewClock, arrCandidate, requestCount, kMaxPreviewSceneView, budget, arrListed, arrRender );
        }

        for ( uint32 requestIndex = 0; requestIndex < requestCount; ++requestIndex )
        {
            if ( arrRender[requestIndex] == SW_FALSE )
                continue;
            const PreviewSceneView& request  = views._arrPreviewView[requestIndex];
            Scene* const            pScene   = sceneManager.findPreviewScene( request._sceneKey ); // 없는 씬은 위에서 보이지 않는 뷰로 걸렀다
            const SceneKey          sceneKey = request._sceneKey;                                  // 찾았으면 미리보기 키다(`findPreviewScene` 이 활성 씬 키를 거른다)

            // 저장소를 다시 쓴다 — 미리보기 패킷의 스냅샷 · 라이트 목록이 프레임마다 새로 할당되지 않게 한다.
            if ( packet._listScenePreview.size() <= packet._scenePreviewCount )
                packet._listScenePreview.push_back( make_unique<RenderFramePacket>() );
            RenderFramePacket& preview = *packet._listScenePreview[packet._scenePreviewCount];
            ++packet._scenePreviewCount;
            preview.resetForFrame();
            preview._sceneKey   = sceneKey;
            preview._frameIndex = packet._frameIndex;
            preview._settings   = packet._settings; // 같은 프레임의 설정 사본(주 패킷이 뜬 것)

            ScenePreviewEntry&  entry = getOrCreateEntry( sceneKey );
            RenderSceneViewDesc view{};
            view._settings           = request._settings;
            view._viewProj           = request._viewProj;
            view._cameraPosition     = request._cameraPosition;
            view._outputRenderTarget = request._target._renderTarget;
            view._width              = request._target._width;
            view._height             = request._target._height;
            entry._collector->fillSceneView( preview, *pScene, view, pUploadQueue );
        }

        // 사라진 씬의 채우기를 내리고(머티리얼 · 인스턴스 소유를 놓는다) 렌더 스레드에 그 씬의 렌더러를 내리게 한다. 요청만 끊긴 씬(창을 가렸다)은 남긴다 — 다시 보일 때 다시 짓지 않는다.
        VectorUtil::removeIf( _listEntry, [&packet, &sceneManager]( ScenePreviewEntry& entry )
        {
            if ( sceneManager.findScene( entry._sceneKey ) != nullptr )
                return false;
            packet._deltas._listRetiredSceneKey.push_back( entry._sceneKey );
            entry._collector->shutdown();
            return true;
        } );
    }
} // namespace sw
