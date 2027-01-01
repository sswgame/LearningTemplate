// AttackTicketTest — 공격 차례표가 상한을 지키고, 차례를 돌리고, 죽은 몸의 표를 거두는지 본다(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/String/Name/TagID.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Character/AI/AttackTicketComponent.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestAttackTicket )

using namespace sw;

namespace
{
    /** @struct AttackTicketTestUtil @brief 원점의 차례표 하나와 +Z 에 선 공격자를 만듭니다. */
    struct AttackTicketTestUtil
    {
        static constexpr float32 kStep = 0.25f; ///< 쥐는 시간 1 초가 네 걸음이다

        static AttackTicketComponent* makeTable( GameObjectManager& manager, int32 limit )
        {
            GameObject* const pObject = manager.createGameObject( hashed_string( "Hero" ) );
            pObject->addComponent<SceneComponent>();
            AttackTicketComponent* const pTable                            = pObject->addComponent<AttackTicketComponent>();
            test::ReflectedFieldRead::edit<int32>( *pTable, "_limit" )       = limit;
            test::ReflectedFieldRead::edit<Duration>( *pTable, "_holdTime" ) = Duration::fromSeconds( 1 );
            return pTable;
        }

        static AttackTicketSeekerComponent* makeSeeker( GameObjectManager& manager, const char* pName, float32 distance, const AttackTicketComponent& table )
        {
            GameObject* const pObject = manager.createGameObject( hashed_string( pName ) );
            pObject->addComponent<SceneComponent>()->setLocalPosition( float3{ 0.0f, 0.0f, distance } );
            AttackTicketSeekerComponent* const pSeeker = pObject->addComponent<AttackTicketSeekerComponent>();
            pSeeker->engage( table.getOwner().getHandle() );
            return pSeeker;
        }

        static void step( GameObjectManager& manager ) { manager.update( GameSeconds{ kStep } ); }
    };
    using Util = AttackTicketTestUtil;
} // namespace

/** @brief [AttackTicketTest] 쥔 표는 어느 걸음에도 상한을 넘지 않고, 기다리는 몸이 있으면 상한까지 찬다 */
SW_TEST_CASE( AttackTicketTest, HoldersNeverExceedLimit )
{
    GameObjectManager                  manager;
    AttackTicketComponent* const       pTable       = Util::makeTable( manager, 2 );
    AttackTicketSeekerComponent* const arrSeeker[5] = {
        Util::makeSeeker( manager, "A", 2.0f, *pTable ), Util::makeSeeker( manager, "B", 3.0f, *pTable ), Util::makeSeeker( manager, "C", 4.0f, *pTable ),
        Util::makeSeeker( manager, "D", 5.0f, *pTable ), Util::makeSeeker( manager, "E", 6.0f, *pTable )
    };
    Util::step( manager );
    for ( uint32 frame = 0; frame < 40; ++frame )
    {
        Util::step( manager );
        int32 holderCount = 0;
        for ( const AttackTicketSeekerComponent* const pSeeker : arrSeeker )
        {
            holderCount += pSeeker->hasTicket() ? 1 : 0;
        }
        SW_EXPECT_EQUAL( 2, holderCount );
    }
}

/** @brief [AttackTicketTest] 상한 1 이면 쥐는 시간마다 차례가 넘어가 셋 다 친다. 대상을 그만두면 표를 놓는다 */
SW_TEST_CASE( AttackTicketTest, TurnsRotate )
{
    GameObjectManager                  manager;
    AttackTicketComponent* const       pTable       = Util::makeTable( manager, 1 );
    AttackTicketSeekerComponent* const arrSeeker[3] = {
        Util::makeSeeker( manager, "A", 2.0f, *pTable ), Util::makeSeeker( manager, "B", 3.0f, *pTable ), Util::makeSeeker( manager, "C", 4.0f, *pTable )
    };
    bool arrHeld[3] = { false, false, false };
    for ( uint32 frame = 0; frame < 20; ++frame )
    {
        Util::step( manager );
        for ( uint32 index = 0; index < 3; ++index )
        {
            arrHeld[index] = arrHeld[index] || arrSeeker[index]->hasTicket();
        }
    }
    SW_EXPECT_TRUE( arrHeld[0] && arrHeld[1] && arrHeld[2] );

    for ( AttackTicketSeekerComponent* const pSeeker : arrSeeker )
    {
        pSeeker->engage( GameObjectHandle{} );
        SW_EXPECT_FALSE( pSeeker->hasTicket() );
    }
}

/** @brief [AttackTicketTest] 표를 쥔 몸이 죽으면(`State.Dead`) 그 걸음에 놓고 기다리던 몸이 받는다 */
SW_TEST_CASE( AttackTicketTest, DeadHolderReleasesTicket )
{
    GameObjectManager                  manager;
    AttackTicketComponent* const       pTable = Util::makeTable( manager, 1 );
    AttackTicketSeekerComponent* const pNear  = Util::makeSeeker( manager, "Near", 2.0f, *pTable );
    AttackTicketSeekerComponent* const pFar   = Util::makeSeeker( manager, "Far", 6.0f, *pTable );
    Util::step( manager );
    Util::step( manager );
    SW_EXPECT_TRUE( pNear->hasTicket() );
    SW_EXPECT_FALSE( pFar->hasTicket() );

    pNear->getOwner().addTag( TargetFilter::getDeadTag() );
    Util::step( manager );
    SW_EXPECT_FALSE( pNear->hasTicket() );
    SW_EXPECT_TRUE( pFar->hasTicket() );
}

/** @brief [AttackTicketTest] 콘텐츠 규칙 `difficulty` 가 상한의 배율을 고른다. 낮추면 넘친 표를 그 걸음에 거둔다 */
SW_TEST_CASE( AttackTicketTest, DifficultyRuleScalesLimit )
{
    GameObjectManager            manager;
    ContentRulesComponent* const pRules = manager.createGameObject( hashed_string( "Rules" ) )->addComponent<ContentRulesComponent>();
    ContentRuleDef               rule;
    rule._id           = hashed_string( "difficulty" );
    rule._maxValue     = 2;
    rule._defaultValue = 1;
    test::ReflectedFieldRead::edit<vector<ContentRuleDef>>( *pRules, "_listRule" ).push_back( rule );

    AttackTicketComponent* const pTable = Util::makeTable( manager, 2 );
    vector<float32>&             scale  = test::ReflectedFieldRead::edit<vector<float32>>( *pTable, "_listDifficultyScale" );
    scale.push_back( 0.5f );
    scale.push_back( 1.0f );
    scale.push_back( 1.5f );
    AttackTicketSeekerComponent* const arrSeeker[4] = {
        Util::makeSeeker( manager, "A", 2.0f, *pTable ), Util::makeSeeker( manager, "B", 3.0f, *pTable ), Util::makeSeeker( manager, "C", 4.0f, *pTable ), Util::makeSeeker( manager, "D", 5.0f, *pTable )
    };
    const auto countHolders = [&arrSeeker]()
    {
        int32 holderCount = 0;
        for ( const AttackTicketSeekerComponent* const pSeeker : arrSeeker )
        {
            holderCount += pSeeker->hasTicket() ? 1 : 0;
        }
        return holderCount;
    };

    Util::step( manager );
    Util::step( manager );
    SW_EXPECT_EQUAL( 2, countHolders() );
    SW_EXPECT_TRUE( pRules->setRule( rule._id, 0 ) );
    Util::step( manager );
    SW_EXPECT_EQUAL( 1, countHolders() );
    SW_EXPECT_TRUE( pRules->setRule( rule._id, 2 ) );
    Util::step( manager );
    SW_EXPECT_EQUAL( 3, countHolders() );
}

/** @brief [AttackTicketTest] 표 없는 몸의 자리는 대상에서 그 몸 쪽으로 바깥 고리 위이고, 높이는 그대로다 */
SW_TEST_CASE( AttackTicketTest, WaitPositionLiesOnOuterRing )
{
    GameObjectManager            manager;
    AttackTicketComponent* const pTable = Util::makeTable( manager, 1 );
    const float3                 wait   = pTable->computeWaitPosition( float3{ 10.0f, 2.0f, 0.0f } );
    SW_EXPECT_NEAR( 4.0f, wait._x, 1e-4f );
    SW_EXPECT_NEAR( 2.0f, wait._y, 1e-4f );
    SW_EXPECT_NEAR( 0.0f, wait._z, 1e-4f );
}

SW_TEST_FILE_END()
