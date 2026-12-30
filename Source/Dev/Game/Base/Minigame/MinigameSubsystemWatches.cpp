/**
 * @file MinigameSubsystemWatches.cpp
 * @brief 미니게임 흐름(`MinigameSubsystem`)의 자동화 감시 값입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details `Minigame.Active` · `Minigame.LastResult` · `Minigame.Depth` · `Minigame.LeakCount` · `Minigame.RestoreCount` 는 `MinigameSubsystem` 의 `FUNCTION( Watch )` · `PROPERTY( Watch )` 다.
 *          여기 남은 둘은 나온 뒤의 메모리를 재는 개발 전용 측정 값(에셋 캐시 합 · 메모리 프로파일러)이라 런타임 형식에 두지 않는다.
 */
#include "pch.h"

#include "Core/Diagnostics/MemoryProfiler.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/Cache/AssetCacheBase.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct MinigameSubsystemWatchesInternal
        {
            /** @brief 미니게임에서 나와 바탕 판에 있으면(켜진 · 나가는 미니게임이 없다) 흐름을, 아니면 nullptr 입니다 — 나온 뒤 메모리 감시 값의 조건. */
            static const MinigameSubsystem* findLeftFlow()
            {
                const MinigameSubsystem* const pFlow        = GameInstanceSubsystem::findSubsystem<MinigameSubsystem>();
                const bool                     bOnBaseBoard = pFlow != nullptr && pFlow->getStack().getDepth() == 0 && pFlow->isLeaving() == false;
                return bOnBaseBoard ? pFlow : nullptr;
            }

            /**
             * @brief 감시 값 `Minigame.LeaveAssetCacheBytes` 입니다 — 나온 뒤 지금 에셋 캐시가 쥔 바이트 추정 합(CPU + GPU, `AssetCacheBase::collectMemoryEntries`). 미니게임 안이면 값이 없다.
             * @details 읽을 때 잰다 — 흐름은 칸 · 접근자를 들지 않아 배포에 재는 일도 읽는 API 도 없다. 들어가기 → 나오기를 되풀이하며 회차마다 느는지 본다.
             */
            [[nodiscard]] static bool tryGetLeaveAssetCacheBytes( const GameObjectManager* /*pObjects*/, float64& outValue )
            {
                const AssetManager* pAssetManager = GameInstanceSubsystem::findSubsystem<AssetManager>();
                if ( findLeftFlow() == nullptr || pAssetManager == nullptr )
                    return false;
                vector<AssetMemoryEntry> listEntry;
                for ( const AssetCacheBase* pCache : pAssetManager->getCacheRegistry().getAllAssetCache() )
                {
                    pCache->collectMemoryEntries( listEntry );
                }
                uint64 cacheBytes = 0;
                for ( const AssetMemoryEntry& entry : listEntry )
                {
                    cacheBytes += entry._cpuBytes + entry._gpuBytes;
                }
                outValue = static_cast<float64>( cacheBytes );
                return true;
            }

            /** @brief 감시 값 `Minigame.LeaveHeapBytes` 입니다 — 나온 뒤 지금 힙 바이트(메모리 프로파일러가 있으면 sw 할당자의 살아 있는 바이트, 없으면 플랫폼 힙). 미니게임 안이면 값이 없다. */
            [[nodiscard]] static bool tryGetLeaveHeapBytes( const GameObjectManager* /*pObjects*/, float64& outValue )
            {
                if ( findLeftFlow() == nullptr )
                    return false;
                const MemoryProfiler* const pProfiler = GameInstanceSubsystem::findSubsystem<MemoryProfiler>();
                outValue                              = static_cast<float64>( pProfiler != nullptr ? pProfiler->getLiveAllocatedBytes() : MemoryProfiler::getPlatformHeapBytes() );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( minigameLeaveAssetCacheBytes, "Minigame.LeaveAssetCacheBytes",
                         "Estimated bytes held by the asset caches now, read after leaving a minigame (no value inside one; repeat enter and leave to see whether it grows)",
                         &MinigameSubsystemWatchesInternal::tryGetLeaveAssetCacheBytes, Simulation, AutomationWatchTrait::Measured );
    SW_AUTOMATION_WATCH( minigameLeaveHeapBytes, "Minigame.LeaveHeapBytes",
                         "Heap bytes now, read after leaving a minigame: live sw allocator bytes with the memory profiler, else the platform heap (no value inside one; 0 where it cannot be measured)",
                         &MinigameSubsystemWatchesInternal::tryGetLeaveHeapBytes, Simulation, AutomationWatchTrait::Measured );
} // namespace sw
