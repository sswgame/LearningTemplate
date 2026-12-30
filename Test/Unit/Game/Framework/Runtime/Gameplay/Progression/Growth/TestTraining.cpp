// TrainingTest — 허수아비의 타수 · 콤보 · 되채움, 수련 과정의 시간 · 비용 · 피로 · 시험 · 승급.
#include "pch.h"

#include "Core/Time/Duration.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/CharacterGrowthComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/TrainingComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/CombatAttributeTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestTraining )

using namespace sw;

namespace
{
    /** @struct TrainingDummyComponentTestAccess @brief `TrainingDummyComponent` 의 비공개 값을 테스트에 엽니다. */
    struct TrainingDummyComponentTestAccess
    {
        static bool strike( TrainingDummyComponent& self, float32 amount )
        {
            AbilitySystemComponent* const pAbility = self.getOwner().getComponent<AbilitySystemComponent>();
            if ( pAbility == nullptr || amount <= 0.0f )
                return false;
            const optional<float32> health = pAbility->attributes().findBaseValue( pAbility->getHealthAttribute() );
            return health.has_value() && pAbility->setAttributeBaseValue( pAbility->getHealthAttribute(), *health - amount );
        }
    };

    /** @struct TrainingComponentTestAccess @brief `TrainingComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TrainingComponentTestAccess
    {
        static constexpr const utf8* kAdvanceOffline = "advanceOffline";

        static void advanceOffline( TrainingComponent& self, Duration away ) { test::ReflectedMethod<void( Duration )>::call( self, kAdvanceOffline, away ); }

        static constexpr const utf8* kCompletedCountField = "_completedCount";
        static constexpr const utf8* kSparHitsField = "_sparHits";
        static constexpr const utf8* kLastPassedField = "_bLastPassed";

        static int32 getCompletedCount( const TrainingComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kCompletedCountField ); }
        static int32 getSparHits( const TrainingComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kSparHitsField ); }
        static bool isLastPassed( const TrainingComponent& self ) { return test::ReflectedFieldRead::read<bool>( self, kLastPassedField ); }
    };

    struct TrainingFixture
    {
        GameObjectManager       _manager;
        AbilityCatalog          _catalog;
        TrainingDummyComponent* _pDummy{ nullptr };
        AbilitySystemComponent* _pDummyAbility{ nullptr };
        TrainingComponent*      _pTraining{ nullptr };
        WalletComponent*        _pWallet{ nullptr };

        TrainingFixture()
        {
            GameObject* const pDummyObject = _manager.createGameObject( hashed_string( "Dummy" ) );
            _pDummyAbility                 = pDummyObject->addComponent<AbilitySystemComponent>();
            _pDummyAbility->setCatalog( &_catalog );
            (void)AbilitySystemComponentTestAccess::addAttributeSet( *_pDummyAbility, test::CombatAttributeTestUtil::makeCombatAttributeSet() );
            _pDummy = pDummyObject->addComponent<TrainingDummyComponent>();

            GameObject* const pHero = _manager.createGameObject( hashed_string( "Hero" ) );
            _pTraining              = pHero->addComponent<TrainingComponent>();
            _pWallet                = pHero->addComponent<WalletComponent>();
            test::ReflectedFieldRead::edit<hashed_string>( *_pWallet, "_currency" ) = hashed_string( "Gold" );
            _pWallet->getWallet().setBalance( _pWallet->getCurrency(), 100 );
            _manager.beginPlay();
        }

        vector<TrainingDrillDef>& drillList()
        {
            return test::ReflectedFieldRead::edit<vector<TrainingDrillDef>>( *_pTraining, "_listDrill" );
        }

        void addDrill( const utf8* pID, int64 cost, int32 fatigue )
        {
            TrainingDrillDef drill;
            drill._id       = hashed_string( pID );
            drill._duration = Duration::fromMilliseconds( 1000 );
            drill._cost     = cost;
            drill._fatigue  = fatigue;
            drillList().push_back( drill );
        }

        void run( float32 seconds ) { _manager.update( GameSeconds{ seconds } ); }
    };
} // namespace

SW_TEST_CASE( TrainingTest, DummyMeasuresCombosAndRefills )
{
    TrainingFixture fixture;
    SW_REQUIRE_TRUE( TrainingDummyComponentTestAccess::strike( *fixture._pDummy, 10.0f ) );
    fixture.run( 0.5f );
    SW_REQUIRE_TRUE( TrainingDummyComponentTestAccess::strike( *fixture._pDummy, 10.0f ) );
    SW_EXPECT_EQUAL( 2, fixture._pDummy->getHitCount() );
    SW_EXPECT_EQUAL( 2, fixture._pDummy->getBestCombo() );
    SW_EXPECT_NEAR( 20.0f, fixture._pDummy->getTotalDamage(), 1.0e-4f );
    SW_EXPECT_NEAR( 40.0f, fixture._pDummy->computeDamagePerSecond(), 1.0e-3f );

    fixture.run( 3.0f ); // 콤보 창을 넘긴다
    SW_EXPECT_NEAR( 100.0f, fixture._pDummyAbility->getAttributeValue( CombatAttributes::health() ).value_or( 0.0f ), 1.0e-4f );
    SW_REQUIRE_TRUE( TrainingDummyComponentTestAccess::strike( *fixture._pDummy, 10.0f ) );
    SW_EXPECT_EQUAL( 2, fixture._pDummy->getBestCombo() );
    SW_EXPECT_EQUAL( 1, fixture._pDummy->getRecord()._combo );
    SW_REQUIRE_TRUE( fixture._pDummy->resetRecord() );
    SW_EXPECT_EQUAL( 0, fixture._pDummy->getHitCount() );
}

SW_TEST_CASE( TrainingTest, DrillTakesTimeCostAndFatigue )
{
    TrainingFixture fixture;
    fixture.addDrill( "drill", 30, 60 );
    SW_EXPECT_TRUE( fixture._pTraining->evaluateStart( hashed_string( "drill" ) ) == TrainingResult::Started );
    SW_EXPECT_FALSE( fixture._pTraining->isTraining() ); // 판정만 하고 시작 · 결제하지 않는다
    SW_EXPECT_TRUE( fixture._pTraining->start( hashed_string( "nothing" ) ) == TrainingResult::UnknownDrill );
    SW_EXPECT_TRUE( fixture._pTraining->start( hashed_string( "drill" ) ) == TrainingResult::Started );
    SW_EXPECT_TRUE( fixture._pTraining->start( hashed_string( "drill" ) ) == TrainingResult::Busy );
    SW_EXPECT_EQUAL( 70, fixture._pWallet->getWallet().getBalance( fixture._pWallet->getCurrency() ) );
    fixture.run( 0.5f );
    SW_EXPECT_TRUE( fixture._pTraining->isTraining() );
    fixture.run( 0.6f );
    SW_EXPECT_FALSE( fixture._pTraining->isTraining() );
    SW_EXPECT_EQUAL( 1, TrainingComponentTestAccess::getCompletedCount( *fixture._pTraining ) );
    SW_EXPECT_EQUAL( 60, fixture._pTraining->getFatigue() );
    SW_EXPECT_TRUE( fixture._pTraining->start( hashed_string( "drill" ) ) == TrainingResult::Tired );
    fixture.run( 30.0f ); // 쉬면서 피로가 빠진다
    SW_EXPECT_TRUE( fixture._pTraining->start( hashed_string( "drill" ) ) == TrainingResult::Started );
    SW_REQUIRE_TRUE( fixture._pTraining->cancel() );
    fixture.run( 40.0f );
    fixture._pWallet->getWallet().setBalance( fixture._pWallet->getCurrency(), 0 );
    SW_EXPECT_TRUE( fixture._pTraining->start( hashed_string( "drill" ) ) == TrainingResult::NotEnoughMoney );
}

/** @brief [TrainingTest] 수련 비용은 지갑이 적은 통화로 낸다. 결함: 비용이 늘 "Gold" 여서 다른 통화를 쓰는 게임은 수련하지 못했다 */
SW_TEST_CASE( TrainingTest, DrillCostIsPaidInTheWalletCurrency )
{
    TrainingFixture     fixture;
    const hashed_string gold = fixture._pWallet->getCurrency();
    const hashed_string token( "Token" );
    test::ReflectedFieldRead::edit<hashed_string>( *fixture._pWallet, "_currency" ) = token;
    fixture.addDrill( "drill", 30, 0 );
    SW_EXPECT_TRUE( fixture._pTraining->start( hashed_string( "drill" ) ) == TrainingResult::NotEnoughMoney ); // 옛 통화 100 은 쓰지 않는다
    fixture._pWallet->getWallet().setBalance( token, 40 );
    SW_EXPECT_TRUE( fixture._pTraining->start( hashed_string( "drill" ) ) == TrainingResult::Started );
    SW_EXPECT_EQUAL( 10, fixture._pWallet->getWallet().getBalance( token ) );
    SW_EXPECT_EQUAL( 100, fixture._pWallet->getWallet().getBalance( gold ) );
}

SW_TEST_CASE( TrainingTest, TrialPromotesOnlyWithTheRecord )
{
    TrainingFixture fixture;
    fixture.addDrill( "trial", 0, 0 );
    fixture.drillList().back()._trialDummy = hashed_string( "Dummy" );
    fixture.drillList().back()._trialCombo = 2;
    fixture.drillList().back()._bPromote = true;
    fixture.addDrill( "advanced", 0, 0 );
    fixture.drillList().back()._requiresRank = 1;

    SW_EXPECT_TRUE( fixture._pTraining->start( hashed_string( "advanced" ) ) == TrainingResult::RankTooLow );
    SW_EXPECT_TRUE( fixture._pTraining->start( hashed_string( "trial" ) ) == TrainingResult::Started );
    fixture.run( 1.5f ); // 안 때렸다
    SW_EXPECT_FALSE( TrainingComponentTestAccess::isLastPassed( *fixture._pTraining ) );
    SW_EXPECT_EQUAL( 0, fixture._pTraining->getRank() );

    SW_EXPECT_TRUE( fixture._pTraining->start( hashed_string( "trial" ) ) == TrainingResult::Started );
    SW_REQUIRE_TRUE( TrainingDummyComponentTestAccess::strike( *fixture._pDummy, 5.0f ) );
    SW_REQUIRE_TRUE( TrainingDummyComponentTestAccess::strike( *fixture._pDummy, 5.0f ) );
    fixture.run( 1.5f );
    SW_EXPECT_TRUE( TrainingComponentTestAccess::isLastPassed( *fixture._pTraining ) );
    SW_EXPECT_EQUAL( 1, fixture._pTraining->getRank() );
    SW_EXPECT_TRUE( fixture._pTraining->start( hashed_string( "advanced" ) ) == TrainingResult::Started );
}

/** @brief [TrainingTest] 게임을 끈 시간은 반복 과정을 비용 · 피로가 되는 만큼 끝내고, 상한을 넘는 시간과 시험 과정은 진행하지 않는다 */
SW_TEST_CASE( TrainingTest, OfflineTimeFinishesRepeatingDrills )
{
    TrainingFixture fixture;
    fixture.addDrill( "drill", 30, 40 ); // 1 초
    fixture._pTraining->setDrillRepeat( true );
    SW_REQUIRE_TRUE( fixture._pTraining->start( hashed_string( "drill" ) ) == TrainingResult::Started );
    TrainingComponentTestAccess::advanceOffline( *fixture._pTraining, Duration::fromSeconds( 100.0f ) );
    SW_EXPECT_EQUAL( 2, fixture._pTraining->getOfflineCompletedCount() ); // 피로 40 + 40, 셋째는 지친다
    SW_EXPECT_FALSE( fixture._pTraining->isTraining() );
    SW_EXPECT_EQUAL( 40, fixture._pWallet->getWallet().getBalance( fixture._pWallet->getCurrency() ) );
    SW_EXPECT_EQUAL( 0, fixture._pTraining->getFatigue() ); // 남은 시간은 쉰다

    fixture.addDrill( "trial", 0, 0 );
    fixture.drillList().back()._trialDummy = hashed_string( "Dummy" );
    SW_REQUIRE_TRUE( fixture._pTraining->start( hashed_string( "trial" ) ) == TrainingResult::Started );
    TrainingComponentTestAccess::advanceOffline( *fixture._pTraining, Duration::fromSeconds( 100.0f ) );
    SW_EXPECT_TRUE( fixture._pTraining->isTraining() );
}

/** @brief [TrainingTest] 대련 상대에게 맞은 수가 한도를 넘으면 시험에 지고, 연습이라 체력은 1 아래로 내려가지 않는다 */
SW_TEST_CASE( TrainingTest, SparringHitsCountAgainstTheTrial )
{
    TrainingFixture fixture;
    fixture.addDrill( "bout", 0, 0 );
    fixture.drillList().back()._trialDummy    = hashed_string( "Dummy" );
    fixture.drillList().back()._trialHitLimit = 1;
    SW_EXPECT_FALSE( fixture._pTraining->receiveSparHit( 5.0f ) ); // 대련 중이 아니다
    SW_REQUIRE_TRUE( fixture._pTraining->start( hashed_string( "bout" ) ) == TrainingResult::Started );
    SW_EXPECT_TRUE( fixture._pTraining->isSparringWith( hashed_string( "Dummy" ) ) );
    SW_EXPECT_TRUE( fixture._pTraining->receiveSparHit( 5.0f ) );
    SW_EXPECT_TRUE( fixture._pTraining->receiveSparHit( 5.0f ) );
    fixture.run( 1.5f );
    SW_EXPECT_EQUAL( 2, TrainingComponentTestAccess::getSparHits( *fixture._pTraining ) );
    SW_EXPECT_FALSE( TrainingComponentTestAccess::isLastPassed( *fixture._pTraining ) );
}

SW_TEST_FILE_END()
