#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Packet/RenderPacketScenePreviews.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/RHI/Transfer/GPUUploadQueue.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFramePacket.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    RenderPacketScenePreviews::RenderPacketScenePreviews()
        : _entryList{}
        , _pDevice{ nullptr }
    {
    }

    RenderPacketScenePreviews::~RenderPacketScenePreviews() = default;

    void RenderPacketScenePreviews::initialize( IRHIDevice& device )
    {
        _pDevice = &device;
        for ( ScenePreviewEntry& entry : _entryList )
        {
            entry._collector->initialize( device );
        }
    }

    void RenderPacketScenePreviews::clear()
    {
        for ( ScenePreviewEntry& entry : _entryList )
        {
            entry._collector->shutdown();
        }
        _entryList.clear();
    }

    RenderPacketScenePreviews::ScenePreviewEntry& RenderPacketScenePreviews::getOrCreateEntry( SceneKey sceneKey )
    {
        ScenePreviewEntry* pFound = VectorUtil::findBy<&ScenePreviewEntry::_sceneKey>( _entryList, sceneKey );
        if ( pFound != nullptr )
            return *pFound;
        ScenePreviewEntry created;
        created._collector = make_unique<RenderPacketSceneCollector>();
        created._collector->initialize( *_pDevice );
        created._sceneKey = sceneKey;
        _entryList.push_back( std::move( created ) );
        return _entryList.back();
    }

    void RenderPacketScenePreviews::populate( RenderFramePacket& packet, const FrameViewports& views, const SceneSubsystem& sceneManager, GPUUploadQueue* pUploadQueue )
    {
        packet._scenePreviewCount = 0;
        packet._deltas._retiredSceneKeys.clear();
        if ( _pDevice == nullptr )
            return; // 기동 단계가 디바이스를 주기 전이다(`initialize`)

        const uint32 requestCount = MathUtil::min( views._previewViewCount, kMaxPreviewSceneView );
        for ( uint32 requestIndex = 0; requestIndex < requestCount; ++requestIndex )
        {
            const PreviewSceneView& request = views._previewViews[requestIndex];
            Scene* const            pScene  = sceneManager.findPreviewScene( request._sceneKey );
            if ( pScene == nullptr || request._target.isValid() == false )
                continue;
            const SceneKey sceneKey = request._sceneKey; // 찾았으면 미리보기 키다(`findPreviewScene` 이 활성 씬 키를 거른다)

            // 저장소를 다시 쓴다 — 미리보기 패킷의 스냅샷 · 라이트 목록이 프레임마다 새로 할당되지 않게 한다.
            if ( packet._scenePreviews.size() <= packet._scenePreviewCount )
                packet._scenePreviews.push_back( make_unique<RenderFramePacket>() );
            RenderFramePacket& preview = *packet._scenePreviews[packet._scenePreviewCount];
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
        VectorUtil::removeIf( _entryList, [&packet, &sceneManager]( ScenePreviewEntry& entry )
        {
            if ( sceneManager.findScene( entry._sceneKey ) != nullptr )
                return false;
            packet._deltas._retiredSceneKeys.push_back( entry._sceneKey );
            entry._collector->shutdown();
            return true;
        } );
    }
} // namespace sw
