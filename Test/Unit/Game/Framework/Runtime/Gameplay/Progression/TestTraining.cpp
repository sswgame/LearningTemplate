// TrainingTest — 허수아비의 타수 · 콤보 · 되채움, 수련 과정의 시간 · 비용 · 피로 · 시험 · 승급.
#include "pch.h"

#include "Core/Base/Duration.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/TrainingComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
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
            (void)_catalog.loadFromDetachedText( "<AbilityCatalog/>", "training test abilities" );
            GameObject* const pDummyObject = _manager.createGameObject( hashed_string( "Dummy" ) );
            _pDummyAbility                 = pDummyObject->addComponent<AbilitySystemComponent>();
            _pDummyAbility->setCatalog( &_catalog );
            (void)_pDummyAbility->addAttributeSet( test::CombatAttributeTestUtil::makeCombatAttributeSet() );
            _pDummy = pDummyObject->addComponent<TrainingDummyComponent>();

            GameObject* const pHero = _manager.createGameObject( hashed_string( "Hero" ) );
            _pTraining              = pHero->addComponent<TrainingComponent>();
            _pWallet                = pHero->addComponent<WalletComponent>();
            _pWallet->getWallet().setBalance( Wallet::getDefaultCurrency(), 100 );
            _manager.beginPlay();
        }

        vector<TrainingDrillDef>& drillList()
        {
            return *_pTraining->getTypeInfo()->requireCodeProperty( hashed_string( "_listDrill" ) ).getValuePointer<vector<TrainingDrillDef>>( static_cast<void*>( _pTraining ) );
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
    SW_EXPECT_TRUE( rig._pTraining->start( hashed_string( "nothing" ) ) == TrainingResult::UnknownDrill );
    SW_EXPECT_TRUE( rig._pTraining->start( hashed_string( "drill" ) ) == TrainingResult::Started );
    SW_EXPECT_TRUE( rig._pTraining->start( hashed_string( "drill" ) ) == TrainingResult::Busy );
    SW_EXPECT_EQUAL( 70, rig._pWallet->getWallet().getBalance( Wallet::getDefaultCurrency() ) );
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
    rig._pWallet->getWallet().setBalance( Wallet::getDefaultCurrency(), 0 );
    SW_EXPECT_TRUE( rig._pTraining->start( hashed_string( "drill" ) ) == TrainingResult::NotEnoughMoney );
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

SW_TEST_FILE_END()
