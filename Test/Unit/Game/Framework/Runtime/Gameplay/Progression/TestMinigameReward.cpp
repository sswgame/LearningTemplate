// MinigameRewardTest — 미니게임 결과 값 → 허브 캐릭터의 어빌리티 이펙트(`MinigameRewardComponent`): 표의 이펙트를 값의 수(SetByCaller Data.Amount)로 걸고, 표에 없는 이름 · 카탈로그에 없는 이펙트는 오류다.
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEffectDef.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"
#include "Game/Framework/Runtime/Gameplay/Ability/TagCountContainer.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/MinigameRewardComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilityCatalogTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/CombatAttributeTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestMinigameReward )

using namespace sw;

namespace
{
    /** @struct MinigameRewardComponentTestAccess @brief `MinigameRewardComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MinigameRewardComponentTestAccess
    {
        static constexpr const utf8* kApplyResult = "applyResult";

        static bool applyResult( MinigameRewardComponent& self, const MinigameResult& result ) { return test::ReflectedMethod<bool( const MinigameResult& )>::call( self, kApplyResult, result ); }
    };

    /** @brief 전투 어트리뷰트 어빌리티 시스템과 보상 표를 단 허브 캐릭터 하나입니다. */
    struct MinigameRewardFixture
    {
        GameObjectManager        _manager;
        AbilityCatalog           _catalog;
        AbilitySystemComponent*  _pAbility{ nullptr };
        MinigameRewardComponent* _pReward{ nullptr };

        MinigameRewardFixture()
        {
            GameObject* const pHero = _manager.createGameObject( hashed_string( "HubPlayer" ) );
            _pAbility               = pHero->addComponent<AbilitySystemComponent>();
            _pReward                = pHero->addComponent<MinigameRewardComponent>();
            _pAbility->setCatalog( &_catalog );
            (void)AbilitySystemComponentTestAccess::addAttributeSet( *_pAbility, test::CombatAttributeTestUtil::makeCombatAttributeSet() );

            AbilityEffectDef heal;
            heal._id             = hashed_string( "GE_RewardHeal" );
            heal._durationPolicy = EffectDurationPolicy::Instant;
            AbilityEffectModifier healing;
            healing._attribute       = CombatAttributes::incomingHealing();
            healing._op              = AttributeModOp::Add;
            healing._magnitudeSource = EffectMagnitudeSource::SetByCaller;
            healing._setByCallerName = hashed_string( MinigameRewardComponent::kAmountName );
            heal._listModifier.push_back( healing );
            (void)AbilityCatalogTestAccess::addEffect( _catalog, heal );

            AbilityEffectDef haste;
            haste._id                  = hashed_string( "GE_RewardHaste" );
            haste._durationPolicy      = EffectDurationPolicy::HasDuration;
            haste._duration._baseValue = 60.0f;
            haste._grantedTags.addTag( "State.Hasted"_tag );
            (void)AbilityCatalogTestAccess::addEffect( _catalog, haste );

            vector<MinigameRewardEffect> listReward;
            listReward.push_back( makeReward( "heal", "GE_RewardHeal" ) );
            listReward.push_back( makeReward( "haste", "GE_RewardHaste" ) );
            listReward.push_back( makeReward( "ghost", "GE_NotInCatalog" ) );
            _pReward->setRewardTable( std::move( listReward ) );
        }

        static MinigameRewardEffect makeReward( const utf8* pValue, const utf8* pEffect )
        {
            MinigameRewardEffect reward;
            reward._value  = hashed_string( pValue );
            reward._effect = CatalogKey<AbilityEffectDef>( hashed_string( pEffect ) );
            return reward;
        }

        float32 health() const { return _pAbility->getAttributeValue( CombatAttributes::health() ).value_or( -9999.0f ); }

        static MinigameResult makeResult( std::initializer_list<MinigameResultValue> listValue )
        {
            MinigameResult result;
            result._minigame   = hashed_string( "arcade" );
            result._resultName = hashed_string( "win" );
            for ( const MinigameResultValue& value : listValue )
            {
                result._listValue.push_back( value );
            }
            return result;
        }
    };
} // namespace

/** @brief [MinigameRewardTest] 결과 값 `heal 30` 은 표의 회복 이펙트로 체력을 30 채우고, `haste` 는 버프 태그를 건다 — 미니게임 디렉터는 캐릭터를 직접 고치지 않는다 */
SW_TEST_CASE( MinigameRewardTest, ResultValuesApplyAsEffects )
{
    MinigameRewardFixture fixture;
    SW_REQUIRE_TRUE( fixture._pAbility != nullptr && fixture._pReward != nullptr );
    SW_REQUIRE_TRUE( fixture._pAbility->setAttributeBaseValue( CombatAttributes::health(), 40.0f ) );

    const MinigameResult result = MinigameRewardFixture::makeResult( {
        MinigameResultValue{ hashed_string( "heal" ), 30},
        MinigameResultValue{hashed_string( "haste" ),  1}
    } );
    SW_EXPECT_TRUE( MinigameRewardComponentTestAccess::applyResult( *fixture._pReward, result ) );
    SW_EXPECT_NEAR( 70.0f, fixture.health(), 1.0e-4f );
    SW_EXPECT_TRUE( fixture._pAbility->getOwnedTagCounts().hasMatchingTag( "State.Hasted"_tag ) );
    SW_EXPECT_EQUAL( 2u, fixture._pReward->getAppliedCount().get() );
}

/** @brief [MinigameRewardTest] 표에 없는 이름은 오류이고 false 다 — 같은 결과의 다른 값(heal)은 그대로 걸린다 */
SW_TEST_CASE( MinigameRewardTest, UnknownValueNameIsError )
{
    SW_EXPECT_LOG( "MinigameReward.UnknownValue" );
    MinigameRewardFixture fixture;
    SW_REQUIRE_TRUE( fixture._pAbility != nullptr && fixture._pReward != nullptr );
    SW_REQUIRE_TRUE( fixture._pAbility->setAttributeBaseValue( CombatAttributes::health(), 40.0f ) );

    const MinigameResult result = MinigameRewardFixture::makeResult( {
        MinigameResultValue{hashed_string( "gold" ), 100},
        MinigameResultValue{hashed_string( "heal" ),  10}
    } );
    SW_EXPECT_FALSE( MinigameRewardComponentTestAccess::applyResult( *fixture._pReward, result ) );
    SW_EXPECT_NEAR( 50.0f, fixture.health(), 1.0e-4f );
    SW_EXPECT_EQUAL( 1u, fixture._pReward->getAppliedCount().get() );
}

/** @brief [MinigameRewardTest] 표의 이펙트가 카탈로그에 없으면 오류이고 아무것도 걸지 않는다 */
SW_TEST_CASE( MinigameRewardTest, EffectMissingFromCatalogIsError )
{
    SW_EXPECT_LOG( "MinigameReward.UnknownEffect" );
    MinigameRewardFixture fixture;
    SW_REQUIRE_TRUE( fixture._pAbility != nullptr && fixture._pReward != nullptr );
    SW_EXPECT_FALSE( MinigameRewardComponentTestAccess::applyResult( *fixture._pReward, MinigameRewardFixture::makeResult( {
                                                                                            MinigameResultValue{ hashed_string( "ghost" ), 1 }
    } ) ) );
    SW_EXPECT_EQUAL( 0u, fixture._pReward->getAppliedCount().get() );
}

/** @brief [MinigameRewardTest] 경제 · 진행: 결과 값은 플레이어 상태 오브젝트의 지갑 · 평판 · 퀘스트 일지에 닿고, 같은 값을 여러 표에 적으면 모두 준다. 0 이하의 통화 · 없는 받는 쪽은 오류다 */
SW_TEST_CASE( MinigameRewardTest, ResultValuesReachThePlayerState )
{
    MinigameRewardFixture fixture;
    SW_REQUIRE_TRUE( fixture._pReward != nullptr );
    GameObject* const          pController = fixture._manager.createGameObject( hashed_string( "Controller" ) );
    WalletComponent* const     pWallet     = pController->addComponent<WalletComponent>();
    ReputationComponent* const pReputation = pController->addComponent<ReputationComponent>();
    QuestLogComponent* const   pQuestLog   = pController->addComponent<QuestLogComponent>();
    const ReputationCatalog    reputationCatalog{};
    const QuestCatalog         questCatalog{};
    SW_REQUIRE_TRUE( pReputation->initialize( reputationCatalog ) != GameStateInitResult::Refused );
    const hashed_string gold( "Gold" );
    const hashed_string town( "town" );
    fixture._pReward->setPlayerRewardTable( pController->getHandle(), vector<MinigameRewardCurrency>{
                                                                      MinigameRewardCurrency{ hashed_string( "prize" ), gold }
    },
                                        vector<MinigameRewardReputation>{ MinigameRewardReputation{ hashed_string( "prize" ), town }, MinigameRewardReputation{ hashed_string( "fame" ), town } }, vector<MinigameRewardQuest>{ MinigameRewardQuest{ hashed_string( "round" ), hashed_string( "Minigame" ), hashed_string( "arcade" ) } } );

    SW_EXPECT_TRUE( MinigameRewardComponentTestAccess::applyResult( *fixture._pReward, MinigameRewardFixture::makeResult( {
                                                                                           MinigameResultValue{hashed_string( "prize" ), 15},
                                                                                           MinigameResultValue{ hashed_string( "fame" ), -5}
    } ) ) );
    SW_EXPECT_EQUAL( int64{ 15 }, pWallet->getWallet().getBalance( gold ) );
    SW_EXPECT_EQUAL( 10, pReputation->requireReputation().getValue( town ) );
    SW_EXPECT_EQUAL( 3u, fixture._pReward->getAppliedCount().get() );

    SW_EXPECT_LOG( "MinigameReward.AmountNotPositive" );
    SW_EXPECT_FALSE( MinigameRewardComponentTestAccess::applyResult( *fixture._pReward, MinigameRewardFixture::makeResult( {
                                                                                            MinigameResultValue{ hashed_string( "prize" ), 0 }
    } ) ) );
    SW_EXPECT_EQUAL( int64{ 15 }, pWallet->getWallet().getBalance( gold ) );

    // 열리지 않은 일지는 받는 쪽이 아니다 — 열면 받는다.
    SW_EXPECT_LOG( "MinigameReward.NoReceiver" );
    SW_EXPECT_FALSE( MinigameRewardComponentTestAccess::applyResult( *fixture._pReward, MinigameRewardFixture::makeResult( {
                                                                                            MinigameResultValue{ hashed_string( "round" ), 1 }
    } ) ) );
    SW_REQUIRE_TRUE( pQuestLog->initialize( questCatalog ) != GameStateInitResult::Refused );
    SW_EXPECT_TRUE( MinigameRewardComponentTestAccess::applyResult( *fixture._pReward, MinigameRewardFixture::makeResult( {
                                                                                           MinigameResultValue{ hashed_string( "round" ), 1 }
    } ) ) );
}

/**
 * @brief [MinigameRewardTest] 쌓인 합으로 온 값은 이미 준 양을 빼고 주고, 준 양은 세이브 왕복에서 남는다. 받는 쪽이 없어 못 준 몫은 다음 결과에서 준다
 * @details 결함: 시즌 단계 보상이 오른 만큼만 나와, 통계는 저장되고 허브는 저장되지 않은 채 끝난 실행의 보상이 사라졌다.
 */
SW_TEST_CASE( MinigameRewardTest, CumulativeValuePaysOnlyWhatIsUnpaid )
{
    GameObjectManager              manager;
    GameObject* const              pHero       = manager.createGameObject( hashed_string( "HubPlayer" ) );
    GameObject* const              pController = manager.createGameObject( hashed_string( "Controller" ) );
    MinigameRewardComponent* const pReward     = pHero->addComponent<MinigameRewardComponent>();
    SW_REQUIRE_NOT_NULL( pReward );
    const hashed_string valueName( "prize" );
    const hashed_string gold( "Gold" );
    const auto connectWallet = [&]( MinigameRewardComponent& reward )
    {
        reward.setPlayerRewardTable( pController->getHandle(), vector<MinigameRewardCurrency>{ MinigameRewardCurrency{ valueName, gold } }, vector<MinigameRewardReputation>{}, vector<MinigameRewardQuest>{} );
    };
    connectWallet( *pReward );
    const auto makeTotal = [&valueName]( int64 total )
    {
        MinigameResult result = MinigameRewardFixture::makeResult( {} );
        MinigameResultValue::addCumulative( result._listValue, hashed_string( "season" ), valueName, total );
        return result;
    };

    SW_EXPECT_LOG( "MinigameReward.NoReceiver" );
    SW_EXPECT_FALSE( MinigameRewardComponentTestAccess::applyResult( *pReward, makeTotal( 10 ) ) ); // 지갑이 아직 없다 — 준 것으로 적으면 이 10 이 사라진다
    WalletComponent* const pWallet = pController->addComponent<WalletComponent>();
    SW_EXPECT_TRUE( MinigameRewardComponentTestAccess::applyResult( *pReward, makeTotal( 10 ) ) );
    SW_EXPECT_EQUAL( int64{ 10 }, pWallet->getWallet().getBalance( gold ) );
    SW_EXPECT_TRUE( MinigameRewardComponentTestAccess::applyResult( *pReward, makeTotal( 10 ) ) ); // 모두 준 보상이다
    SW_EXPECT_EQUAL( int64{ 10 }, pWallet->getWallet().getBalance( gold ) );

    // 영웅만 저장 때로 되돌린다: 준 양이 10 으로 돌아오므로 같은 합 30 이 20 을 준다(실리지 않으면 30 이 남아 0 을 준다). 지갑 연결은 저작 값이라 이 테스트의 저장에서 뺀다.
    pReward->setPlayerRewardTable( GameObjectHandle{}, vector<MinigameRewardCurrency>{}, vector<MinigameRewardReputation>{}, vector<MinigameRewardQuest>{} );
    vector<uint8> saved;
    SW_REQUIRE_TRUE( ObjectStateSerializer::save( pHero, saved, ObjectSaveParams{ SerializePurpose::SaveGame } ) );
    connectWallet( *pReward );
    SW_EXPECT_TRUE( MinigameRewardComponentTestAccess::applyResult( *pReward, makeTotal( 30 ) ) );
    SW_EXPECT_EQUAL( int64{ 30 }, pWallet->getWallet().getBalance( gold ) );
    SW_REQUIRE_TRUE( ObjectStateSerializer::load( pHero, saved.data(), saved.size(), ObjectLoadContext{ SerializePurpose::SaveGame } ) != 0 );
    MinigameRewardComponent* const pRestored = pHero->getComponent<MinigameRewardComponent>();
    SW_REQUIRE_NOT_NULL( pRestored );
    connectWallet( *pRestored );
    SW_EXPECT_TRUE( MinigameRewardComponentTestAccess::applyResult( *pRestored, makeTotal( 30 ) ) );
    SW_EXPECT_EQUAL( int64{ 50 }, pWallet->getWallet().getBalance( gold ) );

    // 한 결과의 같은 이름 줄은 합으로 모인다 — 나뉘면 둘째 줄이 첫째 줄의 준 양에 가려 빠진다.
    MinigameResult result = makeTotal( 30 );
    MinigameResultValue::addCumulative( result._listValue, hashed_string( "season" ), valueName, 5 );
    SW_REQUIRE_EQUAL( size_t{ 1 }, result._listValue.size() );
    SW_EXPECT_TRUE( MinigameRewardComponentTestAccess::applyResult( *pRestored, result ) );
    SW_EXPECT_EQUAL( int64{ 55 }, pWallet->getWallet().getBalance( gold ) );
}

/** @brief [MinigameRewardTest] 값이 없는 결과(결과 없이 나옴)는 할 일이 없다 — 오류도 아니다 */
SW_TEST_CASE( MinigameRewardTest, EmptyResultIsNothing )
{
    MinigameRewardFixture fixture;
    SW_REQUIRE_TRUE( fixture._pReward != nullptr );
    SW_EXPECT_TRUE( MinigameRewardComponentTestAccess::applyResult( *fixture._pReward, MinigameRewardFixture::makeResult( {} ) ) );
    SW_EXPECT_EQUAL( 0u, fixture._pReward->getAppliedCount().get() );
}

SW_TEST_FILE_END()
