// WorldSeedTest — 서버 월드의 씨앗은 클라이언트가 아는 값이 아니고, 혼자 하는 판 · 클라이언트 · 결정적 시뮬레이션의 씨앗은 되풀이된다(nogpu).
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/SceneNetLinkTestBinding.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestWorldSeed )

using namespace sw;

/** @brief [WorldSeedTest] 넷 링크가 서버인 월드만 부를 때마다 다른 씨앗을 얻는다 — 정해진 씨앗이면 클라이언트가 서버의 수열을 미리 돌린다 */
SW_TEST_CASE( WorldSeedTest, OnlyTheServerWorldHidesItsSeed )
{
    constexpr uint32      kFixedSeed = 7u;
    GameObjectManager     manager;
    const SceneComponent& component = *manager.createGameObject( hashed_string( "Seed" ) )->addComponent<SceneComponent>();
    SW_EXPECT_EQUAL( kFixedSeed, WorldSeed::makeForWorld( component, kFixedSeed ).getValue() ); // 혼자 하는 판
    {
        SceneNetLinkTestBinding client{ manager, NetPeerRole::Client };
        SW_EXPECT_EQUAL( kFixedSeed, WorldSeed::makeForWorld( component, kFixedSeed ).getValue() );
    }
    {
        SceneNetLinkTestBinding server{ manager, NetPeerRole::Server };
        const uint32            firstSeed  = WorldSeed::makeForWorld( component, kFixedSeed ).getValue();
        const uint32            secondSeed = WorldSeed::makeForWorld( component, kFixedSeed ).getValue();
        const uint32            thirdSeed  = WorldSeed::makeForWorld( component, kFixedSeed ).getValue();
        SW_EXPECT_TRUE( firstSeed != secondSeed || secondSeed != thirdSeed );
        SW_EXPECT_TRUE( firstSeed != kFixedSeed || secondSeed != kFixedSeed );
    }
    SW_EXPECT_EQUAL( kFixedSeed, WorldSeed::makeFixed( kFixedSeed ).getValue() );
}

/** @brief [WorldSeedTest] 게임 범위에 받는 칸(`WorldSeedSink`)이 있으면 서버 월드가 뽑은 씨앗만 그대로 받는다. 정해진 씨앗은 알리지 않는다(리플레이가 다시 만들 수 있다). */
SW_TEST_CASE( WorldSeedTest, SinkReceivesOnlyDrawnServerSeeds )
{
    constexpr uint32            kFixedSeed = 7u;
    vector<uint32>              listReceived;
    const WorldSeedSink         sink{ SW_DELEGATE_LAMBDA( WorldSeedSink::DrawnDelegate, [&listReceived]( uint32 seed )
            { listReceived.push_back( seed ); } ) };
    SubsystemCollection         scope;
    const game::ScopedGameScope scoped{ scope };
    SW_REQUIRE_TRUE( scope.registerBorrowed( &sink ) );

    GameObjectManager     manager;
    const SceneComponent& component = *manager.createGameObject( hashed_string( "Seed" ) )->addComponent<SceneComponent>();
    SW_EXPECT_EQUAL( kFixedSeed, WorldSeed::makeForWorld( component, kFixedSeed ).getValue() );
    SW_EXPECT_TRUE( listReceived.empty() );
    SceneNetLinkTestBinding server{ manager, NetPeerRole::Server };
    const uint32            seed = WorldSeed::makeForWorld( component, kFixedSeed ).getValue();
    SW_REQUIRE_EQUAL( size_t{ 1 }, listReceived.size() );
    SW_EXPECT_EQUAL( seed, listReceived[0] );
}

SW_TEST_FILE_END()
