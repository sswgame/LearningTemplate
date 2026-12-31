// PartyComponentTest — 편성의 영입 · 편성 칸 · 명령 · 이탈 · 세이브 왕복(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/String/StringBuilder.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/PartyComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/CharacterGrowthComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LevelProgress.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestPartyComponent )

using namespace sw;

namespace
{
    /** @struct PartyComponentTestAccess @brief `PartyComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PartyComponentTestAccess
    {
        static constexpr const utf8* kDismiss = "dismiss";
        static constexpr const utf8* kSetMemberActive = "setMemberActive";
        static constexpr const utf8* kEvaluateLeave = "evaluateLeave";

        static bool  dismiss( PartyComponent& self, const hashed_string& id ) { return test::ReflectedMethod<bool( const hashed_string& )>::call( self, kDismiss, id ); }
        static bool  setMemberActive( PartyComponent& self, const hashed_string& id, bool bActive ) { return test::ReflectedMethod<bool( const hashed_string&, bool )>::call( self, kSetMemberActive, id, bActive ); }
        static int32 evaluateLeave( PartyComponent& self ) { return test::ReflectedMethod<int32()>::call( self, kEvaluateLeave ); }

        static optional<PartyOrder> findOrder( const PartyComponent& self, const hashed_string& id )
        {
            const PartyMember* pMember = self.findMember( id );
            if ( pMember == nullptr )
                return nullopt;
            return pMember->_order;
        }
        static int32 getActiveCount( const PartyComponent& self )
        {
            int32 count = 0;
            for ( const PartyMember& member : self.getMembers() )
            {
                count += member._bActive ? 1 : 0;
            }
            return count;
        }
    };

    struct PartyTestUtil
    {
        static constexpr const utf8* kDefinitionField = "_listDefinition";
        static constexpr const utf8* kMaxActiveField  = "_maxActive";

        static PartyMemberDef makeDef( const utf8* pID, PartyMemberType type, const utf8* pRecruitWhen = "", const utf8* pLeaveWhen = "" )
        {
            PartyMemberDef def;
            def._id          = hashed_string( pID );
            def._type        = type;
            def._recruitWhen = pRecruitWhen;
            def._leaveWhen   = pLeaveWhen;
            return def;
        }

        /** @brief 편성 칸 하나, 동료 둘 · 펫 하나 · 평판이 있어야 드는 동료 하나인 편성입니다. */
        static PartyComponent* spawnParty( GameObjectManager& manager )
        {
            PartyComponent* pParty = manager.createGameObject( hashed_string( "Party" ) )->addComponent<PartyComponent>();
            vector<PartyMemberDef> listDefinition{ makeDef( "a", PartyMemberType::Companion ), makeDef( "b", PartyMemberType::Companion ),
                                                         makeDef( "pet", PartyMemberType::Pet ), makeDef( "guild", PartyMemberType::Companion, "reputation(town) >= 1" ),
                                                         makeDef( "scholar", PartyMemberType::Companion, "questDone(intro)" ),
                                                         makeDef( "rival", PartyMemberType::Companion, "", "reputation(town) >= 5" ), makeDef( "pet2", PartyMemberType::Pet ) };
            test::ReflectedFieldRead::edit<vector<PartyMemberDef>>( *pParty, kDefinitionField ) = std::move( listDefinition ); // 정의에는 operator== 가 없어 setValue 대신 자리를 바꾼다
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
    SW_EXPECT_LOG( "Party.UnknownMember" );
    SW_EXPECT_TRUE( pParty->recruit( hashed_string( "nobody" ) ) == PartyResult::Unknown );
    SW_EXPECT_TRUE( PartyComponentTestAccess::getActiveCount( *pParty ) == 2 && static_cast<int32>( pParty->getMembers().size() ) == 3 );
    SW_EXPECT_FALSE( PartyComponentTestAccess::setMemberActive( *pParty, hashed_string( "b" ), true ) );

    SW_EXPECT_TRUE( PartyComponentTestAccess::dismiss( *pParty, hashed_string( "a" ) ) );
    SW_EXPECT_FALSE( PartyComponentTestAccess::dismiss( *pParty, hashed_string( "a" ) ) );
    SW_EXPECT_TRUE( PartyComponentTestAccess::setMemberActive( *pParty, hashed_string( "b" ), true ) );
}

/** @brief [PartyComponentTest] 명령은 따라와 → 공격 → 대기 → 따라와로 돌고 일원 목록은 상태 바이트를 왕복한다 */
SW_TEST_CASE( PartyComponentTest, OrdersCycleAndMembersRoundTrip )
{
    GameObjectManager manager;
    PartyComponent*   pParty = Util::spawnParty( manager );
    SW_REQUIRE_TRUE( pParty->recruit( hashed_string( "a" ) ) == PartyResult::Joined );
    pParty->cycleOrder();
    SW_EXPECT_TRUE( PartyComponentTestAccess::findOrder( *pParty, hashed_string( "a" ) ) == optional<PartyOrder>( PartyOrder::Attack ) );
    pParty->cycleOrder();
    SW_EXPECT_TRUE( PartyComponentTestAccess::findOrder( *pParty, hashed_string( "a" ) ) == optional<PartyOrder>( PartyOrder::Wait ) );

    Archive written;
    pParty->writeState( written );
    pParty->cycleOrder();
    SW_EXPECT_TRUE( PartyComponentTestAccess::findOrder( *pParty, hashed_string( "a" ) ) == optional<PartyOrder>( PartyOrder::Follow ) );
    Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( pParty->readState( reading ) );
    SW_EXPECT_TRUE( PartyComponentTestAccess::findOrder( *pParty, hashed_string( "a" ) ) == optional<PartyOrder>( PartyOrder::Wait ) );
}

/** @brief [PartyComponentTest] 지목한 대상은 상태 바이트를 왕복하고, 읽을 때 사라진 대상은 지목 없는 공격이 된다 */
SW_TEST_CASE( PartyComponentTest, AttackTargetRoundTripsByObjectID )
{
    GameObjectManager manager;
    PartyComponent*   pParty = Util::spawnParty( manager );
    SW_REQUIRE_TRUE( pParty->recruit( hashed_string( "a" ) ) == PartyResult::Joined );
    GameObject* const      pFoe      = manager.createGameObject( hashed_string( "Foe" ) );
    const GameObjectHandle foeHandle = pFoe->getHandle();
    manager.mergePendingAdds();
    pParty->orderAttack( foeHandle );

    Archive written;
    pParty->writeState( written );
    pParty->orderFollow();
    Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( pParty->readState( reading ) );
    SW_EXPECT_TRUE( pParty->findMember( hashed_string( "a" ) )->_attackTarget == foeHandle );

    manager.destroyGameObject( pFoe );
    manager.mergePendingAdds();
    Archive afterDestroy( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( pParty->readState( afterDestroy ) );
    SW_EXPECT_TRUE( PartyComponentTestAccess::findOrder( *pParty, hashed_string( "a" ) ) == optional<PartyOrder>( PartyOrder::Attack ) );
    SW_EXPECT_TRUE( manager.resolveGameObject( pParty->findMember( hashed_string( "a" ) )->_attackTarget ) == nullptr );
}

/** @brief [PartyComponentTest] 보내기 명령은 대기와 갈 자리를 남기고 다음 명령 바꾸기가 거둔다 */
SW_TEST_CASE( PartyComponentTest, SendToPostsUntilTheNextCycle )
{
    GameObjectManager manager;
    PartyComponent*   pParty = Util::spawnParty( manager );
    SW_REQUIRE_TRUE( pParty->recruit( hashed_string( "a" ) ) == PartyResult::Joined );

    pParty->sendTo( float3{ 3.0f, 0.0f, 4.0f } );
    SW_EXPECT_TRUE( PartyComponentTestAccess::findOrder( *pParty, hashed_string( "a" ) ) == optional<PartyOrder>( PartyOrder::Wait ) );
    SW_EXPECT_TRUE( pParty->findMember( hashed_string( "a" ) )->_bPosted );
    SW_EXPECT_EQUAL( 4.0f, pParty->findMember( hashed_string( "a" ) )->_post._z );

    pParty->cycleOrder();
    SW_EXPECT_FALSE( pParty->findMember( hashed_string( "a" ) )->_bPosted );
}

/** @brief [PartyComponentTest] 펫 소환 칸(기본 하나)이 차면 새 펫은 대기로 들고, 소환하면 먼저 나온 펫이 돌아간다 */
SW_TEST_CASE( PartyComponentTest, SummoningAnotherPetSwapsIt )
{
    GameObjectManager manager;
    PartyComponent*   pParty = Util::spawnParty( manager );
    SW_REQUIRE_TRUE( pParty->recruit( hashed_string( "pet" ) ) == PartyResult::Joined );
    SW_EXPECT_TRUE( pParty->recruit( hashed_string( "pet2" ) ) == PartyResult::Reserved );
    SW_EXPECT_TRUE( PartyComponentTestAccess::setMemberActive( *pParty, hashed_string( "pet2" ), true ) );
    SW_EXPECT_FALSE( pParty->isMemberActive( hashed_string( "pet" ) ) );
    SW_EXPECT_TRUE( pParty->isMemberActive( hashed_string( "pet2" ) ) );
}

/** @brief [PartyComponentTest] 요청은 모르는 일원 · 종류 · 유한하지 않은 좌표를 거절하고, 일원을 지정하면 그 일원의 명령만 바꾼다 */
SW_TEST_CASE( PartyComponentTest, CommandsValidateAndTargetOneMember )
{
    GameObjectManager manager;
    PartyComponent*   pParty = Util::spawnParty( manager );
    SW_REQUIRE_TRUE( pParty->recruit( hashed_string( "a" ) ) == PartyResult::Joined );
    SW_REQUIRE_TRUE( pParty->recruit( hashed_string( "pet" ) ) == PartyResult::Joined );

    SW_EXPECT_FALSE( pParty->execute( PartyCommand{ PartyCommandType::Dismiss, false, hashed_string( "nobody" ), float3{} } ) );
    SW_EXPECT_FALSE( pParty->execute( PartyCommand{ PartyCommandType::Count, false, hashed_string( "a" ), float3{} } ) );
    SW_EXPECT_FALSE( pParty->execute( PartyCommand{} ) ); // 종류를 정하지 않은 요청
    SW_EXPECT_FALSE( pParty->execute( PartyCommand{ PartyCommandType::SendTo, false, hashed_string{}, float3{ PartyComponent::kMaxPointCoordinate * 2.0f, 0.0f, 0.0f } } ) );
    SW_EXPECT_FALSE( pParty->execute( PartyCommand{ PartyCommandType::SendTo, false, hashed_string{}, float3{ std::numeric_limits<float32>::infinity(), 0.0f, 0.0f } } ) );
    SW_EXPECT_TRUE( pParty->submit( PartyCommand{ PartyCommandType::CycleOrder, false, hashed_string( "a" ), float3{} } ) );
    SW_EXPECT_TRUE( PartyComponentTestAccess::findOrder( *pParty, hashed_string( "a" ) ) == optional<PartyOrder>( PartyOrder::Attack ) );
    SW_EXPECT_TRUE( PartyComponentTestAccess::findOrder( *pParty, hashed_string( "pet" ) ) == optional<PartyOrder>( PartyOrder::Follow ) );
}

/** @brief [PartyComponentTest] 걷은 몸의 성장을 받아 두었다가 새 몸에 입힌다 */
SW_TEST_CASE( PartyComponentTest, BodyGrowthSurvivesRespawn )
{
    GameObjectManager manager;
    PartyComponent*   pParty = Util::spawnParty( manager );
    SW_REQUIRE_TRUE( pParty->recruit( hashed_string( "a" ) ) == PartyResult::Joined );
    ExperienceCurveParams curve;
    curve._linear   = 10.0f;
    curve._maxLevel = 10;

    GameObject*               pFirst  = manager.createGameObject( hashed_string( "First" ) );
    CharacterGrowthComponent* pGrowth = pFirst->addComponent<CharacterGrowthComponent>();
    pGrowth->setRules( curve, 1, 1, hashed_string{}, {} );
    SW_REQUIRE_TRUE( pGrowth->addExperience( 40 ) > 0 );
    const int32 level = pGrowth->getLevel();
    pParty->storeBody( hashed_string( "a" ), *pFirst );

    GameObject*               pSecond   = manager.createGameObject( hashed_string( "Second" ) );
    CharacterGrowthComponent* pRestored = pSecond->addComponent<CharacterGrowthComponent>();
    pRestored->setRules( curve, 1, 1, hashed_string{}, {} );
    pParty->restoreBody( hashed_string( "a" ), *pSecond );
    SW_EXPECT_EQUAL( level, pRestored->getLevel() );
}

/** @brief [PartyComponentTest] 시작 전인 새 몸의 장비 상태는 버리지 않고 들고 있다(시작할 때 적용) */
SW_TEST_CASE( PartyComponentTest, BodyEquipmentWaitsForBeginPlay )
{
    GameObjectManager manager;
    PartyComponent*   pParty = Util::spawnParty( manager );
    SW_REQUIRE_TRUE( pParty->recruit( hashed_string( "a" ) ) == PartyResult::Joined );
    GameObjectManager   bodies; // 시작하지 않는 월드
    const vector<uint8> saved{ 1, 2, 3 };

    CharacterEquipmentComponent* pFirst = bodies.createGameObject( hashed_string( "First" ) )->addComponent<CharacterEquipmentComponent>();
    ComponentStateCodec::restoreComponent( *pFirst, vector<uint8>( saved ) );
    pParty->storeBody( hashed_string( "a" ), pFirst->getOwner() );

    CharacterEquipmentComponent* pSecond = bodies.createGameObject( hashed_string( "Second" ) )->addComponent<CharacterEquipmentComponent>();
    pParty->restoreBody( hashed_string( "a" ), pSecond->getOwner() );
    SW_EXPECT_TRUE( pSecond->getDeferredStateRestore().getHeldBytes() == saved );
}

/** @brief [PartyComponentTest] 평판 · 퀘스트 조건은 거짓일 때 거절하고 참이 되면 받으며, 이탈 조건이 참인 일원은 나간다 */
SW_TEST_CASE( PartyComponentTest, ConditionsOpenRecruitAndDriveLeave )
{
    QuestCatalog quests;
    SW_REQUIRE_TRUE( quests.loadFromDetachedText( R"(<QuestCatalog><Quest id="intro"><Stage id="end" complete="true"/></Quest></QuestCatalog>)", "PartyTest" ) );
    GameObjectManager    manager;
    PartyComponent*      pParty      = Util::spawnParty( manager );
    ReputationComponent* pReputation = pParty->getOwner().addComponent<ReputationComponent>();
    QuestLogComponent*   pQuestLog   = pParty->getOwner().addComponent<QuestLogComponent>();
    (void)pReputation->initialize( ReputationCatalog::getEmpty() );
    (void)pQuestLog->initialize( quests );

    SW_EXPECT_TRUE( pParty->recruit( hashed_string( "guild" ) ) == PartyResult::ConditionFailed );
    SW_EXPECT_TRUE( pParty->recruit( hashed_string( "scholar" ) ) == PartyResult::ConditionFailed );
    (void)pReputation->requireReputation().changeValue( hashed_string( "town" ), 1 );
    SW_REQUIRE_TRUE( pQuestLog->requireQuestLog().start( "intro", 1 ) == QuestStartResult::Ok );
    SW_EXPECT_TRUE( pParty->recruit( hashed_string( "guild" ) ) == PartyResult::Joined );
    SW_EXPECT_TRUE( pParty->recruit( hashed_string( "scholar" ) ) == PartyResult::Reserved );

    SW_REQUIRE_TRUE( pParty->recruit( hashed_string( "rival" ) ) == PartyResult::Reserved );
    SW_EXPECT_EQUAL( 0, PartyComponentTestAccess::evaluateLeave( *pParty ) );
    (void)pReputation->requireReputation().changeValue( hashed_string( "town" ), 4 );
    SW_EXPECT_EQUAL( 1, PartyComponentTestAccess::evaluateLeave( *pParty ) );
    SW_EXPECT_TRUE( pParty->findMember( hashed_string( "rival" ) ) == nullptr );
    SW_EXPECT_TRUE( pParty->recruit( hashed_string( "rival" ) ) == PartyResult::ConditionFailed ); // 이탈 조건이 참인 동안은 받지 않는다
}

/** @brief [PartyComponentTest] 선행 퀘스트를 끝내야 영입하고, 실패는 재도전 정책이 없으면 영영 놓친다. 함께 지낸 날은 호감으로 쌓인다 */
SW_TEST_CASE( PartyComponentTest, RecruitQuestAndSharedDays )
{
    QuestCatalog quests;
    SW_REQUIRE_TRUE( quests.loadFromDetachedText(
        R"(<QuestCatalog>
  <Quest id="vow" retry="Never"><Stage id="a" next="b"><Objective type="Talk" target="x"/></Stage><Stage id="b" complete="true"/></Quest>
  <Quest id="errand"><Stage id="a" next="b"><Objective type="Talk" target="y"/></Stage><Stage id="b" complete="true"/></Quest>
</QuestCatalog>)",
        "PartyQuestTest" ) );
    ReputationCatalog friendship;
    SW_REQUIRE_TRUE( friendship.loadFromDetachedText( R"(<ReputationCatalog><Faction id="a" name="A"><Activity id="together" points="4" perDay="1"/></Faction></ReputationCatalog>)",
                                                      "PartyFriendshipTest" ) );
    GameObjectManager manager;
    PartyComponent*   pParty = Util::spawnParty( manager );
    vector<PartyMemberDef>& listDefinition = test::ReflectedFieldRead::edit<vector<PartyMemberDef>>( *pParty, Util::kDefinitionField );
    listDefinition[0]._recruitQuest        = CatalogKey<QuestDef>( hashed_string( "vow" ) );
    listDefinition[1]._recruitQuest        = CatalogKey<QuestDef>( hashed_string( "errand" ) );
    ReputationComponent* pReputation = pParty->getOwner().addComponent<ReputationComponent>();
    QuestLogComponent*   pQuestLog   = pParty->getOwner().addComponent<QuestLogComponent>();
    (void)pReputation->initialize( friendship );
    (void)pQuestLog->initialize( quests );
    QuestLog& log = pQuestLog->requireQuestLog();

    SW_EXPECT_TRUE( pParty->recruit( hashed_string( "a" ) ) == PartyResult::QuestRequired );
    SW_REQUIRE_TRUE( log.start( "vow", 1 ) == QuestStartResult::Ok );
    SW_REQUIRE_TRUE( log.start( "errand", 1 ) == QuestStartResult::Ok );
    SW_REQUIRE_TRUE( log.fail( "vow" ) );
    SW_REQUIRE_TRUE( log.fail( "errand" ) );
    SW_EXPECT_TRUE( pParty->recruit( hashed_string( "a" ) ) == PartyResult::QuestLost );
    SW_EXPECT_TRUE( pParty->recruit( hashed_string( "b" ) ) == PartyResult::QuestRequired );

    listDefinition[0]._recruitQuest = CatalogKey<QuestDef>();
    SW_REQUIRE_TRUE( pParty->recruit( hashed_string( "a" ) ) == PartyResult::Joined );
    pParty->recordSharedActivity( 1 );
    pParty->recordSharedActivity( 1 ); // 하루 한 번
    SW_EXPECT_EQUAL( 4, pReputation->requireReputation().getValue( hashed_string( "a" ) ) );
}

/** @brief [PartyComponentTest] 협동 기술 조건은 호감 단계가 오를 때 참이 된다 */
SW_TEST_CASE( PartyComponentTest, CoopSkillOpensAtTier )
{
    ReputationCatalog friendship;
    SW_REQUIRE_TRUE( friendship.loadFromDetachedText( R"(<ReputationCatalog><Faction id="a"><Tier name="Stranger" min="0"/><Tier name="Sworn" min="10"/></Faction></ReputationCatalog>)",
                                                      "PartyCoopTest" ) );
    GameObjectManager manager;
    PartyComponent*   pParty = manager.createGameObject( hashed_string( "Party" ) )->addComponent<PartyComponent>();
    PartyMemberDef    def    = Util::makeDef( "a", PartyMemberType::Companion );
    def._coopWhen            = "reputationTier(a) >= 1";
    test::ReflectedFieldRead::edit<vector<PartyMemberDef>>( *pParty, Util::kDefinitionField ).push_back( def );
    ReputationComponent* pReputation = pParty->getOwner().addComponent<ReputationComponent>();
    manager.beginPlay();
    (void)pReputation->initialize( friendship );

    SW_EXPECT_FALSE( pParty->isCoopReady( hashed_string( "a" ) ) );
    (void)pReputation->requireReputation().changeValue( hashed_string( "a" ), 10 );
    SW_EXPECT_TRUE( pParty->isCoopReady( hashed_string( "a" ) ) );
    SW_EXPECT_FALSE( pParty->isCoopReady( hashed_string( "nobody" ) ) );
}

/** @brief [PartyComponentTest] 일원 정의가 상한을 넘는 데이터는 읽기에서 거절해, 복제가 잘라 보낼 일원이 없다 */
SW_TEST_CASE( PartyComponentTest, TooManyMemberDefinitionsAreRejectedOnRead )
{
    StringBuilder text;
    text.append( "<PartyComponent><_listDefinition>" );
    for ( uint32 index = 0; index <= PartyComponent::kMaxMember; ++index )
    {
        text.appendFormat( "<PartyMemberDef _id=\"m%#\" />", index );
    }
    text.append( "</_listDefinition></PartyComponent>" );
    GameObjectManager     manager;
    PartyComponent* const pParty = manager.createGameObject( hashed_string( "Player" ) )->addComponent<PartyComponent>();
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_FALSE( XMLSerializer::deserialize( pParty, *PartyComponent::StaticType(), text.view() ).isRead() );
}

SW_TEST_FILE_END()
