/**
 * @file AssetArrivalTestUtil.h
 * @brief 워커가 읽는 에셋(메시 · 애니메이션 클립)이 도착할 때까지 씬 프레임의 도착 단계를 돌리는 테스트 도우미입니다.
 */
#pragma once
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"

#include "Framework/TestWait.h"

namespace sw::test
{
    /** @brief 씬 프레임 없이 에셋 도착 단계를 돌립니다. */
    struct AssetArrivalTestUtil
    {
        /**
         * @brief 에셋을 기다리는 프리미티브(메시 로드 · 애니메이션 클립 · 등장 비율)가 없을 때까지 씬 프레임의 도착 단계(`AssetArrival`)를 돌립니다.
         * @details 스폰 · 시작(`dispatchBeginPlay`)은 디스크를 기다리지 않는다 — 클립 · 메시는 워커가 읽고, 다 읽히면 도착 단계가 넘긴다. 씬 프레임을 돌리지 않고
         *          컴포넌트를 바로 모는 테스트는 시작 뒤에 이것을 불러 런타임과 같은 순서로 준비를 마친다. 등장 비율은 한 번에 끝낸다(`PrimitiveRegistry::finishTimedAssetWaits`).
         * @return 10 초 안에 모두 도착했으면 true 입니다.
         */
        [[nodiscard]] static bool finishAssetArrivals( sw::GameObjectManager& manager )
        {
            sw::PrimitiveRegistry& registry = manager.getPrimitiveRegistry();
            return TestRunner::waitUntil( [&registry]()
            {
                if ( registry.countAssetWaiters() == 0 )
                    return true;
                registry.finishTimedAssetWaits(); // 로드는 워커가 한다 — 여기서는 도착한 것을 넘긴다
                return registry.countAssetWaiters() == 0;
            } );
        }
    };

} // namespace sw::test
