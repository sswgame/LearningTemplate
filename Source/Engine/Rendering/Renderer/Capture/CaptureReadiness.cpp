#include "pch.h"

#include "Engine/Rendering/Renderer/Capture/CaptureReadiness.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Graphics/View/SimulationOnlyFrameCounterSubsystem.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"
#include "Engine/Rendering/Renderer/RenderThread.h"
#include "Engine/Rendering/Renderer/RenderThreadSubsystem.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"

namespace sw
{
    uint32 CaptureReadiness::countPendingSceneJobs( const GameObjectManager* pManager )
    {
        uint32 count = 0;
        if ( pManager != nullptr )
        {
            count += static_cast<uint32>( pManager->getPrimitiveRegistry().countAssetWaiters() );
            count += pManager->getSubsystem<SceneNavigationSubsystem>().getWaitingMeshCount();
        }
        if ( engine::isEveryEngineSubsystemBound() )
            count += engine::getSubsystem<AssetManager>().getAssetCache<TextureCache>().countLoadsInFlight();
        return count;
    }

    uint32 CaptureReadiness::countPendingRenderJobs( SceneKey sceneKey )
    {
        const RenderThreadSubsystem* const pRenderThreads = engine::findSubsystem<RenderThreadSubsystem>();
        const RenderThread* const          pRenderThread  = pRenderThreads != nullptr ? pRenderThreads->findRenderThread() : nullptr;
        if ( pRenderThread == nullptr )
            return 0; // 렌더 스레드가 없는 호스트(전용 서버)는 그릴 것이 없다
        uint32 count = 0;
        if ( pRenderThread->findPendingMaterialPSOBatchCount( sceneKey, count ) == false )
            count = 1u;
        // 그리지 않고 진행한 프레임 뒤에 아직 따라잡는 중이면(GPU 입자의 밀린 단계 · 그린 프레임이 아직 없다) 주 화면은 덜 그려졌다 — 따라잡기 전 그림을 찍지 않는다.
        const SimulationOnlyFrameCounterSubsystem* const pSimulationOnly = engine::findSubsystem<SimulationOnlyFrameCounterSubsystem>();
        const bool                                       bCatchUpPending = pSimulationOnly != nullptr && pSimulationOnly->isCatchUpPending();
        if ( sceneKey.isActive() && bCatchUpPending )
            ++count;
        return count;
    }

    bool CaptureReadiness::isFrameComplete( const FrameRenderer& renderer )
    {
        return renderer.getLastPendingPSOBatchCount() == 0;
    }
} // namespace sw
