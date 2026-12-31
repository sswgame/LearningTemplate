// RaisingTest — 육성의 일정 칸 · 분기 형태 · 피로 실패 · 계승 · 세이브 왕복(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/String/StringBuilder.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AttributeSet.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/RaisingComponent.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/SceneNetLinkTestBinding.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponentTestAccess.h"

SW_TEST_FILE_BEGIN( TestRaising )

using namespace sw;

namespace
{
    /** @struct RaisingComponentTestAccess @brief `RaisingComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RaisingComponentTestAccess
    {
        static constexpr const utf8* kAdvanceDay = "advanceDay";
        static constexpr const utf8* kInheritFrom = "inheritFrom";

        static void advanceDay( RaisingComponent& self ) { test::ReflectedMethod<void()>::call( self, kAdvanceDay ); }
        static bool inheritFrom( RaisingComponent& self, const RaisingComponent& partner ) { return test::ReflectedMethod<bool( const RaisingComponent& )>::call( self, kInheritFrom, partner ); }

        static constexpr const utf8* kGenerationField = "_generation";

        static int32 getGeneration( const RaisingComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kGenerationField ); }
        static bool isForm( const RaisingComponent& self, const hashed_string& form ) { return self.getForm() == form; }
    };

    struct RaisingTestUtil
    {
        static constexpr const utf8* kActivityField = "_listActivity";
        static constexpr const utf8* kFormField     = "_listForm";

        static RaisingActivityDef makeActivity( const utf8* pID, int32 fatigue, const utf8* pStatID, int32 amount )
        {
            RaisingActivityDef activity;
            activity._id      = hashed_string( pID );
            activity._fatigue = fatigue;
            activity._listGain.push_back( RaisingGain{ hashed_string( pStatID ), amount } );
            return activity;
        }

        static RaisingFormDef makeForm( const utf8* pForm, const utf8* pFromForm, const utf8* pWhen )
        {
            RaisingFormDef formDef;
            formDef._form     = hashed_string( pForm );
            formDef._fromForm = hashed_string( pFromForm );
            formDef._when     = pWhen;
            return formDef;
        }

        /** @brief 힘 훈련 · 공부 · 휴식과, 힘이면 전사 · 지혜면 학자, 전사에서 힘이 더 오르면 기사가 되는 대상입니다. */
        static RaisingComponent* spawn( GameObjectManager& manager, const utf8* pName )
        {
            RaisingComponent* pSubject = manager.createGameObject( hashed_string( pName ) )->addComponent<RaisingComponent>();
            test::ReflectedFieldRead::edit<vector<RaisingActivityDef>>( *pSubject, kActivityField ) = vector<RaisingActivityDef>{
                makeActivity( "lift", 40, "str", 5 ), makeActivity( "study", 10, "int", 5 ), makeActivity( "rest", -50, "str", 0 ) };
            test::ReflectedFieldRead::edit<vector<RaisingFormDef>>( *pSubject, kFormField ) = vector<RaisingFormDef>{
                makeForm( "warrior", "", "raisingStat(str) >= 5" ), makeForm( "scholar", "", "raisingStat(int) >= 5" ),
                makeForm( "knight", "warrior", "raisingStat(str) >= 10" ) };
            return pSubject; // 조건은 `beginPlay` 가 컴파일한다 — 대상을 모두 세운 뒤 한 번 부른다
        }
    };
    using Util = RaisingTestUtil;
} // namespace

/** @brief [RaisingTest] 하루 칸을 다 쓰면 거절하고, 처음 채운 조건의 갈래로 형태가 갈라진다 */
SW_TEST_CASE( RaisingTest, ScheduleSlotsAndBranchingForms )
{
    GameObjectManager manager;
    RaisingComponent* pSubject = Util::spawn( manager, "Pupil" );
    manager.beginPlay();

    SW_EXPECT_LOG( "Raising.UnknownActivity" );
    SW_EXPECT_TRUE( pSubject->perform( hashed_string( "nothing" ) ) == RaisingResult::UnknownActivity );
    SW_REQUIRE_TRUE( pSubject->perform( hashed_string( "lift" ) ) == RaisingResult::Done );
    SW_EXPECT_TRUE( RaisingComponentTestAccess::isForm( *pSubject, hashed_string( "warrior" ) ) );
    SW_REQUIRE_TRUE( pSubject->perform( hashed_string( "study" ) ) == RaisingResult::Done );
    SW_EXPECT_TRUE( RaisingComponentTestAccess::isForm( *pSubject, hashed_string( "warrior" ) ) ); // 학자는 처음 형태에서만 갈라진다
    SW_EXPECT_TRUE( pSubject->perform( hashed_string( "study" ) ) == RaisingResult::NoSlot );

    RaisingComponentTestAccess::advanceDay( *pSubject );
    RaisingComponentTestAccess::advanceDay( *pSubject );
    SW_REQUIRE_TRUE( pSubject->perform( hashed_string( "lift" ) ) == RaisingResult::Done );
    SW_EXPECT_TRUE( RaisingComponentTestAccess::isForm( *pSubject, hashed_string( "knight" ) ) );
    SW_EXPECT_EQUAL( 10, pSubject->findStat( hashed_string( "str" ) ) );
}

/** @brief [RaisingTest] 지친 채 계속 몰아붙이면 실패하다 다쳐 쉬어야 하고, 휴식은 그래도 된다. 상태는 바이트를 왕복한다 */
SW_TEST_CASE( RaisingTest, ExhaustionInjuresAndStateRoundTrips )
{
    GameObjectManager manager;
    RaisingComponent* pSubject = Util::spawn( manager, "Pupil" );
    test::ReflectedFieldRead::write( *pSubject, "_slotsPerDay", int32{ 200 } );
    manager.beginPlay();

    RaisingResult result = RaisingResult::Done;
    for ( int32 attempt = 0; attempt < 100 && result != RaisingResult::Injured; ++attempt )
    {
        result = pSubject->perform( hashed_string( "lift" ) );
    }
    SW_REQUIRE_TRUE( result == RaisingResult::Injured );
    SW_EXPECT_TRUE( pSubject->perform( hashed_string( "lift" ) ) == RaisingResult::Resting );

    Archive written;
    pSubject->writeState( written );
    SW_REQUIRE_TRUE( pSubject->perform( hashed_string( "rest" ) ) == RaisingResult::Done );
    Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( pSubject->readState( reading ) );
    SW_EXPECT_EQUAL( RaisingComponent::kMaxFatigue, pSubject->getFatigue() );
}

/** @brief [RaisingTest] 다음 세대는 두 부모 평균의 일부를 물려받고 형태와 피로는 처음으로 돌아간다 */
SW_TEST_CASE( RaisingTest, InheritanceCarriesPartOfBothParents )
{
    GameObjectManager manager;
    RaisingComponent* pFirst  = Util::spawn( manager, "First" );
    RaisingComponent* pSecond = Util::spawn( manager, "Second" );
    test::ReflectedFieldRead::write( *pFirst, "_inheritSpread", int32{ 0 } );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pFirst->perform( hashed_string( "lift" ) ) == RaisingResult::Done );
    SW_REQUIRE_TRUE( pSecond->perform( hashed_string( "study" ) ) == RaisingResult::Done );

    SW_EXPECT_FALSE( pFirst->inheritByName( hashed_string( "First" ) ) );
    SW_REQUIRE_TRUE( pFirst->inheritByName( hashed_string( "Second" ) ) );
    SW_EXPECT_EQUAL( 1, pFirst->findStat( hashed_string( "str" ) ) ); // (5 + 0) * 50 / 200
    SW_EXPECT_EQUAL( 1, pFirst->findStat( hashed_string( "int" ) ) );
    SW_EXPECT_EQUAL( 1, RaisingComponentTestAccess::getGeneration( *pFirst ) );
    SW_EXPECT_EQUAL( 0, pFirst->getFatigue() );
}

/** @brief [RaisingTest] 콘텐츠 규칙의 `_flag` 를 읽는 형태 조건은 규칙을 끈 판에서 열리지 않고, 켠 뒤의 다음 활동에서 열린다 */
SW_TEST_CASE( RaisingTest, ContentRuleGatesForm )
{
    GameObjectManager         manager;
    GameStateComponent* const pState = manager.createGameObject( hashed_string( "Town" ) )->addComponent<GameStateComponent>();
    SW_REQUIRE_TRUE( pState->initialize( GameStateDesc{} ) == GameStateInitResult::Fresh );
    ContentRulesComponent* const pRules = manager.createGameObject( hashed_string( "Rules" ) )->addComponent<ContentRulesComponent>();
    ContentRuleDef               rule;
    rule._id           = hashed_string( "evolution" );
    rule._defaultValue = 0;
    rule._flag         = test::TestRunner::declareTestFlag( "rules.evolution" );
    test::ReflectedFieldRead::edit<vector<ContentRuleDef>>( *pRules, "_listRule" ).push_back( rule );
    test::ReflectedMethod<void()>::call( *pRules, "mirrorFlags" );

    RaisingComponent* const pSubject = Util::spawn( manager, "Pupil" );
    test::ReflectedFieldRead::edit<vector<RaisingFormDef>>( *pSubject, Util::kFormField ) =
        vector<RaisingFormDef>{ Util::makeForm( "warrior", "", "raisingStat(str) >= 5 && flag(rules.evolution)" ) };
    manager.beginPlay();

    SW_REQUIRE_TRUE( pSubject->perform( hashed_string( "lift" ) ) == RaisingResult::Done );
    SW_EXPECT_FALSE( RaisingComponentTestAccess::isForm( *pSubject, hashed_string( "warrior" ) ) );
    SW_REQUIRE_TRUE( pRules->setRule( rule._id, 1 ) );
    test::ReflectedMethod<void()>::call( *pRules, "mirrorFlags" );
    SW_REQUIRE_TRUE( pSubject->perform( hashed_string( "study" ) ) == RaisingResult::Done );
    SW_EXPECT_TRUE( RaisingComponentTestAccess::isForm( *pSubject, hashed_string( "warrior" ) ) );
}

/** @brief [RaisingTest] 결함: 서버의 형태를 받은 넷 클라이언트가 형태 플래그를 자기 월드에 세웠다. 형태만 따라가고 플래그는 서버의 월드에서만 선다 */
SW_TEST_CASE( RaisingTest, OnlyTheServerMarksTheFormFlag )
{
    GameObjectManager         manager;
    const FlagName            reached = test::TestRunner::declareTestFlag( "raisingTest.warrior" );
    GameStateComponent* const pState  = manager.createGameObject( hashed_string( "Town" ) )->addComponent<GameStateComponent>();
    SW_REQUIRE_TRUE( pState->initialize( GameStateDesc{} ) == GameStateInitResult::Fresh );
    RaisingComponent* const pMirror  = Util::spawn( manager, "Mirror" );
    RaisingComponent* const pTrained = Util::spawn( manager, "Trained" );
    for ( RaisingComponent* const pSubject : { pMirror, pTrained } )
    {
        test::ReflectedFieldRead::edit<vector<RaisingFormDef>>( *pSubject, Util::kFormField )[0]._flag = reached;
    }
    manager.beginPlay();
    {
        const SceneNetLinkTestBinding client( manager, NetPeerRole::Client );
        RaisingNetState               state;
        state._formName = "warrior";
        pMirror->applyNetState( state );
        SW_EXPECT_TRUE( RaisingComponentTestAccess::isForm( *pMirror, hashed_string( "warrior" ) ) );
        SW_EXPECT_FALSE( pState->getFlags().hasFlag( reached ) );
    }
    const SceneNetLinkTestBinding server( manager, NetPeerRole::Server );
    SW_REQUIRE_TRUE( pTrained->perform( hashed_string( "lift" ) ) == RaisingResult::Done );
    SW_EXPECT_TRUE( pState->getFlags().hasFlag( reached ) );
}

/** @brief [RaisingTest] 같은 이름의 어트리뷰트에는 기른 만큼이 타고난 값에 얹히고, 계승하면 새 세대의 몫으로 바뀐다 */
SW_TEST_CASE( RaisingTest, StatsAddToTheAttributeOfTheSameName )
{
    GameObjectManager             manager;
    RaisingComponent*             pSubject = Util::spawn( manager, "Pupil" );
    AbilitySystemComponent* const pAbility = pSubject->getOwner().addComponent<AbilitySystemComponent>();
    unique_ptr<AttributeSet>      pSet     = make_unique<AttributeSet>();
    pSet->defineAttribute( hashed_string( "str" ), 10.0f );
    SW_REQUIRE_TRUE( AbilitySystemComponentTestAccess::addAttributeSet( *pAbility, std::move( pSet ) ) != nullptr );
    test::ReflectedFieldRead::write( *pSubject, "_inheritSpread", int32{ 0 } );
    manager.beginPlay();

    SW_REQUIRE_TRUE( pSubject->perform( hashed_string( "lift" ) ) == RaisingResult::Done );
    SW_EXPECT_TRUE( pAbility->attributes().findBaseValue( hashed_string( "str" ) ) == optional<float32>{ 15.0f } );
    SW_REQUIRE_TRUE( RaisingComponentTestAccess::inheritFrom( *pSubject, *pSubject ) ); // 기른 5 의 두 부모 평균 50% = 2
    SW_EXPECT_TRUE( pAbility->attributes().findBaseValue( hashed_string( "str" ) ) == optional<float32>{ 12.0f } );
}

/** @brief [RaisingTest] 능력치 가짓수가 복제 상한을 넘는 데이터는 읽기 검사가 거절하고, 계승 · 활동은 말없이 자르지 않고 오류를 남긴다 */
SW_TEST_CASE( RaisingTest, StatCountNeverExceedsTheReplicatedLimit )
{
    GameObjectManager manager;
    RaisingComponent* pFirst  = Util::spawn( manager, "First" );
    RaisingComponent* pSecond = Util::spawn( manager, "Second" );
    const auto        hasReadError = []( const RaisingComponent& subject )
    {
        ValidationContext context;
        subject.validateRead( context );
        return context.hasError();
    };
    SW_EXPECT_FALSE( hasReadError( *pFirst ) );

    // 첫 대상은 상한만큼, 둘째는 다른 가짓수 하나를 올린다
    RaisingActivityDef all;
    all._id = hashed_string( "all" );
    for ( uint32 index = 0; index < RaisingNetState::kMaxStat; ++index )
    {
        StringBuilder statName;
        statName.appendFormat( "stat%#", index );
        all._listGain.push_back( RaisingGain{ hashed_string( statName.view() ), 1 } );
    }
    const RaisingActivityDef extra = Util::makeActivity( "extra", 0, "other", 1 );
    test::ReflectedFieldRead::edit<vector<RaisingActivityDef>>( *pFirst, Util::kActivityField )  = vector<RaisingActivityDef>{ all, extra };
    test::ReflectedFieldRead::edit<vector<RaisingActivityDef>>( *pSecond, Util::kActivityField ) = vector<RaisingActivityDef>{ extra };
    SW_EXPECT_TRUE( hasReadError( *pFirst ) );
    manager.beginPlay();

    SW_REQUIRE_TRUE( pFirst->perform( hashed_string( "all" ) ) == RaisingResult::Done );
    SW_REQUIRE_TRUE( pSecond->perform( hashed_string( "extra" ) ) == RaisingResult::Done );
    SW_EXPECT_EQUAL( static_cast<size_t>( RaisingNetState::kMaxStat ), pFirst->makeNetState()._listStat.size() );

    SW_EXPECT_LOG( "Raising.TooManyStats" );
    SW_EXPECT_FALSE( pFirst->inheritByName( hashed_string( "Second" ) ) );
    SW_EXPECT_EQUAL( 1, pFirst->findStat( hashed_string( "stat0" ) ) ); // 거절한 계승은 아무것도 바꾸지 않는다
    SW_REQUIRE_TRUE( pFirst->perform( hashed_string( "extra" ) ) == RaisingResult::Done );
    SW_EXPECT_EQUAL( 0, pFirst->findStat( hashed_string( "other" ) ) );
    SW_EXPECT_EQUAL( static_cast<size_t>( RaisingNetState::kMaxStat ), pFirst->getStats().size() );
}

SW_TEST_FILE_END()
