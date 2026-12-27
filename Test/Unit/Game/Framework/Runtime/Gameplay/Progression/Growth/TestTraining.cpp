// TrainingTest — 허수아비의 타수 · 콤보 · 되채움, 수련 과정의 시간 · 비용 · 피로 · 시험 · 승급.
#include "pch.h"

#include "Core/Base/Duration.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/TrainingComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/CombatAttributeTestUtil.h"

SW_TEST_FILE_BEGIN( TestTraining )

using namespace sw;

namespace
{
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
            (void)_pDummyAbility->addAttributeSet( test::CombatAttributeTestUtil::makeCombatAttributeSet() );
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
    TrainingFixture rig;
    SW_REQUIRE_TRUE( rig._pDummy->strike( 10.0f ) );
    rig.run( 0.5f );
    SW_REQUIRE_TRUE( rig._pDummy->strike( 10.0f ) );
    SW_EXPECT_EQUAL( 2, rig._pDummy->getHitCount() );
    SW_EXPECT_EQUAL( 2, rig._pDummy->getBestCombo() );
    SW_EXPECT_NEAR( 20.0f, rig._pDummy->getTotalDamage(), 1.0e-4f );
    SW_EXPECT_NEAR( 40.0f, rig._pDummy->computeDamagePerSecond(), 1.0e-3f );

    rig.run( 3.0f ); // 콤보 창을 넘긴다
    SW_EXPECT_NEAR( 100.0f, rig._pDummyAbility->getAttributeValue( CombatAttributes::health() ).value_or( 0.0f ), 1.0e-4f );
    SW_REQUIRE_TRUE( rig._pDummy->strike( 10.0f ) );
    SW_EXPECT_EQUAL( 2, rig._pDummy->getBestCombo() );
    SW_EXPECT_EQUAL( 1, rig._pDummy->getRecord()._combo );
    SW_REQUIRE_TRUE( rig._pDummy->resetRecord() );
    SW_EXPECT_EQUAL( 0, rig._pDummy->getHitCount() );
}

SW_TEST_CASE( TrainingTest, DrillTakesTimeCostAndFatigue )
{
    TrainingFixture rig;
    rig.addDrill( "drill", 30, 60 );
    SW_EXPECT_TRUE( rig._pTraining->evaluateStart( hashed_string( "drill" ) ) == TrainingResult::Started );
    SW_EXPECT_FALSE( rig._pTraining->isTraining() ); // 판정만 하고 시작 · 결제하지 않는다
    SW_EXPECT_TRUE( rig._pTraining->start( hashed_string( "nothing" ) ) == TrainingResult::UnknownDrill );
    SW_EXPECT_TRUE( rig._pTraining->start( hashed_string( "drill" ) ) == TrainingResult::Started );
    SW_EXPECT_TRUE( rig._pTraining->start( hashed_string( "drill" ) ) == TrainingResult::Busy );
    SW_EXPECT_EQUAL( 70, rig._pWallet->getWallet().getBalance( rig._pWallet->getCurrency() ) );
    rig.run( 0.5f );
    SW_EXPECT_TRUE( rig._pTraining->isTraining() );
    rig.run( 0.6f );
    SW_EXPECT_FALSE( rig._pTraining->isTraining() );
    SW_EXPECT_EQUAL( 1, rig._pTraining->getCompletedCount() );
    SW_EXPECT_EQUAL( 60, rig._pTraining->getFatigue() );
    SW_EXPECT_TRUE( rig._pTraining->start( hashed_string( "drill" ) ) == TrainingResult::Tired );
    rig.run( 30.0f ); // 쉬면서 피로가 빠진다
    SW_EXPECT_TRUE( rig._pTraining->start( hashed_string( "drill" ) ) == TrainingResult::Started );
    SW_REQUIRE_TRUE( rig._pTraining->cancel() );
    rig.run( 40.0f );
    rig._pWallet->getWallet().setBalance( rig._pWallet->getCurrency(), 0 );
    SW_EXPECT_TRUE( rig._pTraining->start( hashed_string( "drill" ) ) == TrainingResult::NotEnoughMoney );
}

/** @brief [TrainingTest] 수련 비용은 지갑이 적은 통화로 낸다. 결함: 비용이 늘 "Gold" 여서 다른 통화를 쓰는 게임은 수련하지 못했다 */
SW_TEST_CASE( TrainingTest, DrillCostIsPaidInTheWalletCurrency )
{
    TrainingFixture     rig;
    const hashed_string gold = rig._pWallet->getCurrency();
    const hashed_string token( "Token" );
    test::ReflectedFieldRead::edit<hashed_string>( *rig._pWallet, "_currency" ) = token;
    rig.addDrill( "drill", 30, 0 );
    SW_EXPECT_TRUE( rig._pTraining->start( hashed_string( "drill" ) ) == TrainingResult::NotEnoughMoney ); // 옛 통화 100 은 쓰지 않는다
    rig._pWallet->getWallet().setBalance( token, 40 );
    SW_EXPECT_TRUE( rig._pTraining->start( hashed_string( "drill" ) ) == TrainingResult::Started );
    SW_EXPECT_EQUAL( 10, rig._pWallet->getWallet().getBalance( token ) );
    SW_EXPECT_EQUAL( 100, rig._pWallet->getWallet().getBalance( gold ) );
}

SW_TEST_CASE( TrainingTest, TrialPromotesOnlyWithTheRecord )
{
    TrainingFixture rig;
    rig.addDrill( "trial", 0, 0 );
    rig.drillList().back()._trialDummy = hashed_string( "Dummy" );
    rig.drillList().back()._trialCombo = 2;
    rig.drillList().back()._bPromote = true;
    rig.addDrill( "advanced", 0, 0 );
    rig.drillList().back()._requiresRank = 1;

    SW_EXPECT_TRUE( rig._pTraining->start( hashed_string( "advanced" ) ) == TrainingResult::RankTooLow );
    SW_EXPECT_TRUE( rig._pTraining->start( hashed_string( "trial" ) ) == TrainingResult::Started );
    rig.run( 1.5f ); // 안 때렸다
    SW_EXPECT_FALSE( rig._pTraining->isLastPassed() );
    SW_EXPECT_EQUAL( 0, rig._pTraining->getRank() );

    SW_EXPECT_TRUE( rig._pTraining->start( hashed_string( "trial" ) ) == TrainingResult::Started );
    SW_REQUIRE_TRUE( rig._pDummy->strike( 5.0f ) );
    SW_REQUIRE_TRUE( rig._pDummy->strike( 5.0f ) );
    rig.run( 1.5f );
    SW_EXPECT_TRUE( rig._pTraining->isLastPassed() );
    SW_EXPECT_EQUAL( 1, rig._pTraining->getRank() );
    SW_EXPECT_TRUE( rig._pTraining->start( hashed_string( "advanced" ) ) == TrainingResult::Started );
}

/** @brief [TrainingTest] 게임을 끈 시간은 반복 과정을 비용 · 피로가 되는 만큼 끝내고, 상한을 넘는 시간과 시험 과정은 진행하지 않는다 */
SW_TEST_CASE( TrainingTest, OfflineTimeFinishesRepeatingDrills )
{
    TrainingFixture rig;
    rig.addDrill( "drill", 30, 40 ); // 1 초
    rig._pTraining->setDrillRepeat( true );
    SW_REQUIRE_TRUE( rig._pTraining->start( hashed_string( "drill" ) ) == TrainingResult::Started );
    rig._pTraining->advanceOffline( Duration::fromSeconds( 100.0f ) );
    SW_EXPECT_EQUAL( 2, rig._pTraining->getOfflineCompletedCount() ); // 피로 40 + 40, 셋째는 지친다
    SW_EXPECT_FALSE( rig._pTraining->isTraining() );
    SW_EXPECT_EQUAL( 40, rig._pWallet->getWallet().getBalance( rig._pWallet->getCurrency() ) );
    SW_EXPECT_EQUAL( 0, rig._pTraining->getFatigue() ); // 남은 시간은 쉰다

    rig.addDrill( "trial", 0, 0 );
    rig.drillList().back()._trialDummy = hashed_string( "Dummy" );
    SW_REQUIRE_TRUE( rig._pTraining->start( hashed_string( "trial" ) ) == TrainingResult::Started );
    rig._pTraining->advanceOffline( Duration::fromSeconds( 100.0f ) );
    SW_EXPECT_TRUE( rig._pTraining->isTraining() );
}

/** @brief [TrainingTest] 대련 상대에게 맞은 수가 한도를 넘으면 시험에 지고, 연습이라 체력은 1 아래로 내려가지 않는다 */
SW_TEST_CASE( TrainingTest, SparringHitsCountAgainstTheTrial )
{
    TrainingFixture rig;
    rig.addDrill( "bout", 0, 0 );
    rig.drillList().back()._trialDummy    = hashed_string( "Dummy" );
    rig.drillList().back()._trialHitLimit = 1;
    SW_EXPECT_FALSE( rig._pTraining->receiveSparHit( 5.0f ) ); // 대련 중이 아니다
    SW_REQUIRE_TRUE( rig._pTraining->start( hashed_string( "bout" ) ) == TrainingResult::Started );
    SW_EXPECT_TRUE( rig._pTraining->isSparringWith( hashed_string( "Dummy" ) ) );
    SW_EXPECT_TRUE( rig._pTraining->receiveSparHit( 5.0f ) );
    SW_EXPECT_TRUE( rig._pTraining->receiveSparHit( 5.0f ) );
    rig.run( 1.5f );
    SW_EXPECT_EQUAL( 2, rig._pTraining->getSparHits() );
    SW_EXPECT_FALSE( rig._pTraining->isLastPassed() );
}

SW_TEST_FILE_END()
