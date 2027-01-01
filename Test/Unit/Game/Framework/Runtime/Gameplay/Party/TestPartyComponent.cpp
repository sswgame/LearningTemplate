// PartyComponentTest — 편성의 영입 · 편성 칸 · 명령 · 이탈 · 세이브 왕복(nogpu).
#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedCharacterCatalog`)가 엔진 서비스를 직접 쓴다

#include "Core/String/StringBuilder.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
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
#include "Unit/Game/Framework/Runtime/Gameplay/Character/ScopedCharacterCatalog.h"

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
        static constexpr const utf8* kCatalogField   = "_catalog";
        static constexpr const utf8* kMaxActiveField = "_maxActive";

        /** @brief 영입할 수 있는 캐릭터 하나의 글입니다. @p pAttributes 는 `<Recruit>` 의 속성입니다. */
        static string makeRecruit( const test::ScopedCharacterCatalog& files, const utf8* pID, const utf8* pAttributes )
        {
            StringBuilder<constant::buffer::kMax256> recruit;
            recruit.appendFormat( "<Recruit %#/>", pAttributes );
            return files.makeCharacter( pID, recruit.view() );
        }

        /** @brief 캐릭터 글 @p characters 를 @p pFile 로 쓰고, 그것에서 영입하는 편성 칸 하나짜리 편성을 시작합니다. */
        static PartyComponent* spawnCatalogParty( GameObjectManager& manager, const test::ScopedCharacterCatalog& files, const utf8* pFile, const string& characters )
        {
            PartyComponent* const pParty = manager.createGameObject( hashed_string( "Party" ) )->addComponent<PartyComponent>();
            test::ReflectedFieldRead::edit<AssetRef<CharacterCatalog>>( *pParty, kCatalogField ) = files.write( pFile, test::ScopedCharacterCatalog::makeText( characters ) );
            test::ReflectedFieldRead::write( *pParty, kMaxActiveField, int32{ 1 } );
            manager.beginPlay();
            return pParty;
        }

        /** @brief 편성 칸 하나, 동료 둘 · 펫 둘 · 평판이나 퀘스트가 있어야 드는 동료 둘 · 평판이 오르면 떠나는 동료 하나인 편성입니다. */
        static PartyComponent* spawnParty( GameObjectManager& manager, const test::ScopedCharacterCatalog& files )
        {
            string characters = makeRecruit( files, "a", "type=\"Companion\"" );
            characters += makeRecruit( files, "b", "type=\"Companion\"" );
            characters += makeRecruit( files, "pet", "type=\"Pet\"" );
            characters += makeRecruit( files, "guild", "recruitWhen=\"reputation(town) >= 1\"" );
            characters += makeRecruit( files, "scholar", "recruitWhen=\"questDone(intro)\"" );
            characters += makeRecruit( files, "rival", "leaveWhen=\"reputation(town) >= 5\"" );
            characters += makeRecruit( files, "pet2", "type=\"Pet\"" );
            return spawnCatalogParty( manager, files, "party.characters.xml", characters );
        }
    };
    using Util = PartyTestUtil;
} // namespace

/** @brief [PartyComponentTest] 편성 칸이 차면 동료는 대기로 들고 펫은 칸을 세지 않는다. 조건이 거짓이거나 모르는 id 는 거절한다 */
SW_TEST_CASE( PartyComponentTest, RecruitHonorsSlotsAndConditions )
{
    const test::ScopedCharacterCatalog files;
    GameObjectManager                  manager;
    PartyComponent* const              pParty = Util::spawnParty( manager, files );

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
    const test::ScopedCharacterCatalog files;
    GameObjectManager                  manager;
    PartyComponent* const              pParty = Util::spawnParty( manager, files );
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
    const test::ScopedCharacterCatalog files;
    GameObjectManager                  manager;
    PartyComponent* const              pParty = Util::spawnParty( manager, files );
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
    const test::ScopedCharacterCatalog files;
    GameObjectManager                  manager;
    PartyComponent* const              pParty = Util::spawnParty( manager, files );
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
    const test::ScopedCharacterCatalog files;
    GameObjectManager                  manager;
    PartyComponent* const              pParty = Util::spawnParty( manager, files );
    SW_REQUIRE_TRUE( pParty->recruit( hashed_string( "pet" ) ) == PartyResult::Joined );
    SW_EXPECT_TRUE( pParty->recruit( hashed_string( "pet2" ) ) == PartyResult::Reserved );
    SW_EXPECT_TRUE( PartyComponentTestAccess::setMemberActive( *pParty, hashed_string( "pet2" ), true ) );
    SW_EXPECT_FALSE( pParty->isMemberActive( hashed_string( "pet" ) ) );
    SW_EXPECT_TRUE( pParty->isMemberActive( hashed_string( "pet2" ) ) );
}

/** @brief [PartyComponentTest] 요청은 모르는 일원 · 종류 · 유한하지 않은 좌표를 거절하고, 일원을 지정하면 그 일원의 명령만 바꾼다 */
SW_TEST_CASE( PartyComponentTest, CommandsValidateAndTargetOneMember )
{
    const test::ScopedCharacterCatalog files;
    GameObjectManager                  manager;
    PartyComponent* const              pParty = Util::spawnParty( manager, files );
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
    const test::ScopedCharacterCatalog files;
    GameObjectManager                  manager;
    PartyComponent* const              pParty = Util::spawnParty( manager, files );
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
    const test::ScopedCharacterCatalog files;
    GameObjectManager                  manager;
    PartyComponent* const              pParty = Util::spawnParty( manager, files );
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
    const test::ScopedCharacterCatalog files;
    GameObjectManager                  manager;
    PartyComponent* const              pParty      = Util::spawnParty( manager, files );
    ReputationComponent* const         pReputation = pParty->getOwner().addComponent<ReputationComponent>();
    QuestLogComponent* const           pQuestLog   = pParty->getOwner().addComponent<QuestLogComponent>();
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
    SW_REQUIRE_TRUE( friendship.loadFromDetachedText( R"(<ReputationCatalog><Faction id="c" name="C"><Activity id="together" points="4" perDay="1"/></Faction></ReputationCatalog>)",
                                                      "PartyFriendshipTest" ) );
    const test::ScopedCharacterCatalog files;
    GameObjectManager                  manager;
    string                             characters = Util::makeRecruit( files, "a", "recruitQuest=\"vow\"" );
    characters += Util::makeRecruit( files, "b", "recruitQuest=\"errand\"" );
    characters += Util::makeRecruit( files, "c", "type=\"Companion\"" );
    PartyComponent* const pParty     = Util::spawnCatalogParty( manager, files, "party_quest.characters.xml", characters );
    ReputationComponent* pReputation =pParty->getOwner().addComponent<ReputationComponent>();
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

    SW_REQUIRE_TRUE( pParty->recruit( hashed_string( "c" ) ) == PartyResult::Joined );
    pParty->recordSharedActivity( 1 );
    pParty->recordSharedActivity( 1 ); // 하루 한 번
    SW_EXPECT_EQUAL( 4, pReputation->requireReputation().getValue( hashed_string( "c" ) ) );
}

/** @brief [PartyComponentTest] 협동 기술 조건은 호감 단계가 오를 때 참이 된다 */
SW_TEST_CASE( PartyComponentTest, CoopSkillOpensAtTier )
{
    ReputationCatalog friendship;
    SW_REQUIRE_TRUE( friendship.loadFromDetachedText( R"(<ReputationCatalog><Faction id="a"><Tier name="Stranger" min="0"/><Tier name="Sworn" min="10"/></Faction></ReputationCatalog>)",
                                                      "PartyCoopTest" ) );
    const test::ScopedCharacterCatalog files;
    GameObjectManager                  manager;
    PartyComponent* const              pParty      = Util::spawnCatalogParty( manager, files, "party_coop.characters.xml", Util::makeRecruit( files, "a", "coopWhen=\"reputationTier(a) >= 1\"" ) );
    ReputationComponent* const         pReputation = pParty->getOwner().addComponent<ReputationComponent>();
    (void)pReputation->initialize( friendship );

    SW_EXPECT_FALSE( pParty->isCoopReady( hashed_string( "a" ) ) );
    (void)pReputation->requireReputation().changeValue( hashed_string( "a" ), 10 );
    SW_EXPECT_TRUE( pParty->isCoopReady( hashed_string( "a" ) ) );
    SW_EXPECT_FALSE( pParty->isCoopReady( hashed_string( "nobody" ) ) );
}

/** @brief [PartyComponentTest] 카탈로그의 영입 대상이 상한을 넘으면 알리고 넘는 것은 영입하지 않아, 복제가 잘라 보낼 일원이 없다 */
SW_TEST_CASE( PartyComponentTest, RecruitsOverTheLimitAreRefused )
{
    const auto makeID = []( uint32 index )
    {
        StringBuilder<constant::buffer::kMax256> id;
        id.appendFormat( "m%#", index );
        return string( id.view() );
    };
    const test::ScopedCharacterCatalog files;
    string                             characters;
    for ( uint32 index = 0; index <= PartyComponent::kMaxMember; ++index )
    {
        characters += Util::makeRecruit( files, makeID( index ).c_str(), "type=\"Companion\"" );
    }
    SW_EXPECT_LOG( "Party.TooManyRecruits" );
    GameObjectManager     manager;
    PartyComponent* const pParty = Util::spawnCatalogParty( manager, files, "party_crowd.characters.xml", characters );
    SW_EXPECT_TRUE( pParty->recruit( hashed_string( makeID( PartyComponent::kMaxMember - 1 ).c_str() ) ) == PartyResult::Joined );
    SW_EXPECT_TRUE( pParty->recruit( hashed_string( makeID( PartyComponent::kMaxMember ).c_str() ) ) == PartyResult::ConditionFailed );
}

SW_TEST_FILE_END()
