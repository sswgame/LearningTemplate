// DecalRainWashSystemTest — 비 씻김 시스템은 날씨 감독이 함께 쓴다(`acquire` · `release`, nogpu).
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"

#include "Game/Framework/Runtime/Gameplay/Weather/DecalRainWashSystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestDecalRainWashSystem )

using namespace sw;

/** @brief [DecalRainWashSystemTest] 결함: 감독 하나가 내려가면 시스템을 떼어 남은 감독의 씻김이 꺼졌다 — 마지막 `release` 만 뗀다 */
SW_TEST_CASE( DecalRainWashSystemTest, OnlyTheLastReleaseDetaches )
{
    GameObjectManager          manager;
    const DecalRainWashSystem* pFirst  = &manager.acquireFrameSystem<DecalRainWashSystem>();
    const DecalRainWashSystem* pSecond = &manager.acquireFrameSystem<DecalRainWashSystem>();
    SW_EXPECT_TRUE( pFirst == pSecond );

    manager.releaseFrameSystem<DecalRainWashSystem>();
    SW_EXPECT_TRUE( DecalRainWashSystem::find( manager ) == pFirst );
    manager.releaseFrameSystem<DecalRainWashSystem>();
    SW_EXPECT_TRUE( DecalRainWashSystem::find( manager ) == nullptr );
}

SW_TEST_FILE_END()
