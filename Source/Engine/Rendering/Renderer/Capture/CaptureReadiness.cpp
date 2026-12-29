#include "pch.h"

#include "Engine/Rendering/Renderer/Capture/CaptureReadiness.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Graphics/View/FrameSkipSubsystem.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"
#include "Engine/Rendering/Renderer/RenderThread.h"
#include "Engine/Rendering/Renderer/RenderThreadSubsystem.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"

namespace sw
{
    namespace
    {
        struct CaptureReadinessInternal
        {
            /** @brief 지난 프레임에 @p sceneKey 를 그린 렌더러가 그리지 못한 배치 수입니다. 그리지 않았거나 렌더 스레드가 없으면 없음입니다. */
            static optional<RenderThread::SceneReadiness> findSceneReadiness( SceneKey sceneKey )
            {
                const RenderThread* const pRenderThread = findRenderThread();
                return pRenderThread != nullptr ? pRenderThread->findSceneReadiness( sceneKey ) : nullopt;
            }

            static const RenderThread* findRenderThread()
            {
                const RenderThreadSubsystem* const pRenderThreads = engine::EngineScopeUtil::findSubsystem<RenderThreadSubsystem>();
                return pRenderThreads != nullptr ? pRenderThreads->findRenderThread() : nullptr;
            }
        };
    } // namespace

    uint32 CaptureReadiness::countPendingSceneJobs( const GameObjectManager* pManager )
    {
        uint32 count = 0;
        if ( pManager != nullptr )
        {
            count += static_cast<uint32>( pManager->getPrimitiveRegistry().countAssetWaiters() );
            count += pManager->getSubsystem<SceneNavigationSubsystem>().getWaitingMeshCount();
        }
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
            count += engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<TextureCache>().countLoadsInFlight();
        return count;
    }

    uint32 CaptureReadiness::countPendingRenderJobs( SceneKey sceneKey )
    {
        if ( CaptureReadinessInternal::findRenderThread() == nullptr )
            return 0; // 렌더 스레드가 없는 호스트(전용 서버)는 그릴 것이 없다
        const optional<RenderThread::SceneReadiness> readiness = CaptureReadinessInternal::findSceneReadiness( sceneKey );
        uint32                                       count     = readiness.has_value() ? readiness->_pendingCount : 1u;
        // 그리지 않고 진행한 프레임 뒤에 아직 따라잡는 중이면(GPU 입자의 밀린 단계 · 그린 프레임이 아직 없다) 주 화면은 덜 그려졌다 — 따라잡기 전 그림을 찍지 않는다.
        const FrameSkipSubsystem* const pSimulationOnly = engine::EngineScopeUtil::findSubsystem<FrameSkipSubsystem>();
        const bool                      bCatchUpPending = pSimulationOnly != nullptr && pSimulationOnly->isCatchUpPending();
        if ( sceneKey.isActive() && bCatchUpPending )
            ++count;
        return count;
    }

    uint32 CaptureReadiness::countFailedBatches( SceneKey sceneKey )
    {
        const optional<RenderThread::SceneReadiness> readiness = CaptureReadinessInternal::findSceneReadiness( sceneKey );
        return readiness.has_value() ? readiness->_failedCount : 0u;
    }

    bool CaptureReadiness::isCompilingShaders( SceneKey sceneKey )
    {
        const optional<RenderThread::SceneReadiness> readiness = CaptureReadinessInternal::findSceneReadiness( sceneKey );
        return readiness.has_value() && readiness->_buildingCount > 0;
    }

    uint32 CaptureReadiness::getAnswerDelayFrames()
    {
        return constant::render::kRenderFrameQueueDepth;
    }

    bool CaptureReadiness::isFrameComplete( const FrameRenderer& renderer )
    {
        return renderer.getLastPendingPSOBatchCount() == 0;
    }
} // namespace sw
