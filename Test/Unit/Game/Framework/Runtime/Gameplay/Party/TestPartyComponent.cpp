// PartyComponentTest — 편성의 영입 · 편성 칸 · 명령 · 이탈 · 세이브 왕복(nogpu, 에셋 없음).
#include "pch.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Party/PartyComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestPartyComponent )

using namespace sw;

namespace
{
    struct PartyTestUtil
    {
        static constexpr const utf8* kDefinitionField = "_listDefinition";
        static constexpr const utf8* kMaxActiveField  = "_maxActive";

        static PartyMemberDef makeDef( const utf8* pID, PartyMemberKind kind, const utf8* pRecruitWhen = "", const utf8* pLeaveWhen = "" )
        {
            PartyMemberDef def;
            def._id          = hashed_string( pID );
            def._kind        = kind;
            def._recruitWhen = pRecruitWhen;
            def._leaveWhen   = pLeaveWhen;
            return def;
        }

        /** @brief 편성 칸 하나, 동료 둘 · 펫 하나 · 평판이 있어야 드는 동료 하나인 편성입니다. */
        static PartyComponent* spawnParty( GameObjectManager& manager )
        {
            PartyComponent* pParty = manager.createGameObject( hashed_string( "Party" ) )->addComponent<PartyComponent>();
            const vector<PartyMemberDef> listDefinition{ makeDef( "a", PartyMemberKind::Companion ), makeDef( "b", PartyMemberKind::Companion ),
                                                         makeDef( "pet", PartyMemberKind::Pet ), makeDef( "guild", PartyMemberKind::Companion, "reputation(town) >= 1" ) };
            test::ReflectedFieldRead::write( *pParty, kDefinitionField, listDefinition );
            test::ReflectedFieldRead::write( *pParty, kMaxActiveField, int32{ 1 } );
            manager.beginPlay();
            return pParty;
        }
    };
    using Util = PartyTestUtil;
} // namespace

/** @brief [PartyComponentTest] 편성 칸이 차면 동료는 대기로 들고 펫은 칸을 세지 않는다. 조건이 거짓이거나 모르는 id 는 거절한다 */
SW_TEST_CASE( PartyComponentTest, RecruitHonorsSlotsAndConditions )
{
    GameObjectManager manager;
    PartyComponent*   pParty = Util::spawnParty( manager );

    SW_EXPECT_TRUE( pParty->recruit( hashed_string( "a" ) ) == PartyResult::Joined );
    SW_EXPECT_TRUE( pParty->recruit( hashed_string( "a" ) ) == PartyResult::AlreadyMember );
    SW_EXPECT_TRUE( pParty->recruit( hashed_string( "b" ) ) == PartyResult::Reserved );
    SW_EXPECT_TRUE( pParty->recruit( hashed_string( "pet" ) ) == PartyResult::Joined );
    SW_EXPECT_TRUE( pParty->recruit( hashed_string( "guild" ) ) == PartyResult::ConditionFailed );
    SW_EXPECT_TRUE( pParty->recruit( hashed_string( "nobody" ) ) == PartyResult::Unknown );
    SW_EXPECT_TRUE( pParty->getActiveCount() == 2 && pParty->getMemberCount() == 3 );
    SW_EXPECT_FALSE( pParty->setMemberActive( hashed_string( "b" ), true ) );

    SW_EXPECT_TRUE( pParty->dismiss( hashed_string( "a" ) ) );
    SW_EXPECT_FALSE( pParty->dismiss( hashed_string( "a" ) ) );
    SW_EXPECT_TRUE( pParty->setMemberActive( hashed_string( "b" ), true ) );
}

/** @brief [PartyComponentTest] 명령은 따라와 → 공격 → 대기 → 따라와로 돌고 일원 목록은 상태 바이트를 왕복한다 */
SW_TEST_CASE( PartyComponentTest, OrdersCycleAndMembersRoundTrip )
{
    GameObjectManager manager;
    PartyComponent*   pParty = Util::spawnParty( manager );
    SW_REQUIRE_TRUE( pParty->recruit( hashed_string( "a" ) ) == PartyResult::Joined );
    pParty->cycleOrder();
    SW_EXPECT_TRUE( pParty->findOrder( hashed_string( "a" ) ) == optional<PartyOrder>( PartyOrder::Attack ) );
    pParty->cycleOrder();
    SW_EXPECT_TRUE( pParty->findOrder( hashed_string( "a" ) ) == optional<PartyOrder>( PartyOrder::Wait ) );

    Archive written;
    pParty->writeState( written );
    pParty->cycleOrder();
    SW_EXPECT_TRUE( pParty->findOrder( hashed_string( "a" ) ) == optional<PartyOrder>( PartyOrder::Follow ) );
    Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( pParty->readState( reading ) );
    SW_EXPECT_TRUE( pParty->findOrder( hashed_string( "a" ) ) == optional<PartyOrder>( PartyOrder::Wait ) );
}

SW_TEST_FILE_END()
