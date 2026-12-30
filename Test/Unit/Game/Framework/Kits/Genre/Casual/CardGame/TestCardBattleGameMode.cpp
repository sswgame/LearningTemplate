// CardBattleGameModeTest — 덱 전투 디렉터: 열기 전 명령 거절, 없는 덱 거절, 카드 · 턴 명령과 상태 왕복, 이긴 판의 상금 · 끝내기, 카탈로그의 덱 · 상대 읽기, 음수 효과 양 거절(nogpu).
#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/Component/CardBattleGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestCardBattleGameMode )

using namespace sw;

namespace
{
    /** @struct CardBattleGameModeComponentTestAccess @brief `CardBattleGameModeComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CardBattleGameModeComponentTestAccess
    {
        static constexpr const utf8* kIsAwaitingCommand = "isAwaitingCommand";
        static constexpr const utf8* kGetEnemyHP = "getEnemyHP";

        static bool  isAwaitingCommand( const CardBattleGameModeComponent& self ) { return test::ReflectedMethod<bool()>::call( self, kIsAwaitingCommand ); }
        static int32 getEnemyHP( const CardBattleGameModeComponent& self ) { return test::ReflectedMethod<int32()>::call( self, kGetEnemyHP ); }

        static constexpr const utf8* kBattleField = "_battle";

        [[nodiscard]] static bool giveCard( CardBattleGameModeComponent& self, const hashed_string& cardID )
        {
            return test::ReflectedMethod<bool()>::call( self, kIsAwaitingCommand ) && test::ReflectedFieldRead::edit<optional<CardBattle>>( self, kBattleField ).value( SW_FUNCTION_SIGNATURE ).addCardToHand( cardID );
        }
    };

    constexpr float32 kCardFrame = 1.0f / 60.0f;

    constexpr const utf8* kCardCatalogXML = R"(<CardBattleCatalog><Card id="strike" name="Strike" cost="1"><Effect type="Damage" amount="6"/></Card>
        <Deck id="starter" cards="strike,strike,strike,strike,strike"/>
        <Enemy id="dummy" name="Dummy" hp="30"><Intent type="Damage" amount="5"/></Enemy></CardBattleCatalog>)";

    /** @brief 디렉터 원소입니다(전투 설정은 `table.scene.xml` 과 같은 값). */
    constexpr const utf8* kCardDirectorXML = R"(<CardBattleGameModeComponent _deckID="starter" _enemyID="dummy" _resultHold="0.5" _winReward="30"
        _playSound="CardBattlePlay" _hitSound="CardBattleHit" _blockSound="CardBattleBlock" _endTurnSound="CardBattleEndTurn" _hurtSound="CardBattleHurt" _refusedSound="CardBattleRefused"
        _wonSound="CardBattleWon" _lostSound="CardBattleLost">
        <_battleSettings _playerHP="50" _energyPerTurn="3" _drawPerTurn="5" _handLimit="10" /></CardBattleGameModeComponent>)";

    /** @brief 카드 카탈로그를 건 게임 범위와 디렉터 하나입니다. */
    struct CardBattleGameModeTest
    {
        CardBattleCatalog                 _catalog{};
        RecordingSoundPlayer              _soundPlayer{};
        SubsystemCollection               _scope{};
        unique_ptr<game::ScopedGameScope> _pScopeBinding{};
        GameObjectManager                 _manager{};
        CardBattleGameModeComponent*      _pGameMode{ nullptr };

        CardBattleGameModeTest()
        {
            SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( kCardCatalogXML, "CardBattleGameModeTest" ) );
            SW_REQUIRE_TRUE( _scope.registerBorrowed<ISoundPlayer>( &_soundPlayer ) && _scope.registerBorrowed<const CardBattleCatalog>( &_catalog ) );
            _pScopeBinding = make_unique<game::ScopedGameScope>( _scope );
            _pGameMode     = _manager.createGameObject( hashed_string( "Director" ) )->addComponent<CardBattleGameModeComponent>();
            SW_REQUIRE_NOT_NULL( _pGameMode );
            // 전투 설정은 씬 데이터다(필수 칸) — 씬이 적는 것과 같은 모양으로 읽힌다.
            SW_REQUIRE_TRUE( XMLSerializer::deserialize( _pGameMode, *CardBattleGameModeComponent::StaticType(), kCardDirectorXML ).isRead() );
        }

        void advance( int32 frameCount )
        {
            for ( int32 frame = 0; frame < frameCount; ++frame )
            {
                _manager.update( GameSeconds{ kCardFrame } );
            }
        }
    };
} // namespace

/** @brief [CardBattleGameModeTest] 판이 열리기 전의 카드 · 턴 명령은 거절한다 */
SW_TEST_CASE( CardBattleGameModeTest, CommandsBeforeTheBattleOpensAreRefused )
{
    GameObjectManager            manager;
    CardBattleGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<CardBattleGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_EXPECT_FALSE( CardBattleGameModeComponentTestAccess::isAwaitingCommand( *pGameMode ) );
    SW_EXPECT_FALSE( pGameMode->playCard( 0 ) );
    SW_EXPECT_FALSE( pGameMode->endTurn() );
    SW_EXPECT_FALSE( pGameMode->isPlayable( 0 ) );
}

/** @brief [CardBattleGameModeTest] 카탈로그는 덱 · 상대를 읽고, 없는 덱이면 오류를 남기고 판을 열지 않는다 */
SW_TEST_CASE_F( CardBattleGameModeTest, UnknownDeckDoesNotOpen )
{
    const CardBattleEnemyDef* const pEnemy = _catalog.findEnemy( CatalogKey<CardBattleEnemyDef>( hashed_string( "dummy" ) ) );
    SW_REQUIRE_NOT_NULL( pEnemy );
    SW_EXPECT_EQUAL( 30, pEnemy->_hp );
    SW_EXPECT_EQUAL( size_t{ 1 }, pEnemy->_listIntent.size() );
    SW_EXPECT_LOG( "CardBattle.DeckOrEnemyMissing" );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_deckID", "nowhere" ) );
    _manager.beginPlay();
    SW_EXPECT_FALSE( _pGameMode->isStarted() );
    _manager.endPlay();
}

/** @brief [CardBattleGameModeTest] 카드는 에너지만큼 내고 턴을 마치면 상대가 때린다. 쓴 상태를 되살리면 그 턴으로 이어진다 */
SW_TEST_CASE_F( CardBattleGameModeTest, CardsAndTurnsFollowTheRulesAndTheStateRoundTrips )
{
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    SW_EXPECT_EQUAL( 5, _pGameMode->getHandCount() );
    SW_EXPECT_TRUE( _pGameMode->playCard( 0 ) );
    SW_EXPECT_TRUE( _pGameMode->playCard( 0 ) );
    SW_EXPECT_TRUE( _pGameMode->playCard( 0 ) );
    SW_EXPECT_FALSE( _pGameMode->playCard( 0 ) ); // 에너지가 다했다
    SW_EXPECT_FALSE( _pGameMode->playCard( 9 ) ); // 없는 자리
    SW_EXPECT_EQUAL( 12, CardBattleGameModeComponentTestAccess::getEnemyHP( *_pGameMode ) );
    SW_EXPECT_TRUE( _pGameMode->endTurn() );
    SW_EXPECT_EQUAL( 45, _pGameMode->getPlayerHP() );
    SW_EXPECT_EQUAL( 2, _pGameMode->getTurn() );

    vector<uint8> bytes = StateBytesTestUtil::computeStateBytes( *_pGameMode );
    SW_EXPECT_TRUE( _pGameMode->playCard( 0 ) );
    sw::ComponentStateCodec::restoreComponent( *_pGameMode, std::move( bytes ) );
    SW_EXPECT_EQUAL( 12, CardBattleGameModeComponentTestAccess::getEnemyHP( *_pGameMode ) );
    SW_EXPECT_EQUAL( 5, _pGameMode->getHandCount() );
    SW_EXPECT_EQUAL( 3, _pGameMode->getEnergy() );
    _manager.endPlay();
}

/** @brief [CardBattleGameModeTest] 쥐여 준 카드는 덱의 한 장이 되어 상태를 왕복하고, 없는 카드 · 찬 손은 거절한다 */
SW_TEST_CASE_F( CardBattleGameModeTest, GivenCardJoinsTheDeck )
{
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    SW_EXPECT_FALSE( CardBattleGameModeComponentTestAccess::giveCard( *_pGameMode, hashed_string( "nothing" ) ) );
    for ( int32 given = 0; given < 5; ++given )
    {
        SW_EXPECT_TRUE( CardBattleGameModeComponentTestAccess::giveCard( *_pGameMode, hashed_string( "strike" ) ) );
    }
    SW_EXPECT_FALSE( CardBattleGameModeComponentTestAccess::giveCard( *_pGameMode, hashed_string( "strike" ) ) ); // 손의 상한은 열 장이다
    vector<uint8> bytes = StateBytesTestUtil::computeStateBytes( *_pGameMode );
    SW_EXPECT_TRUE( _pGameMode->playCard( 9 ) );
    sw::ComponentStateCodec::restoreComponent( *_pGameMode, std::move( bytes ) );
    SW_EXPECT_EQUAL( 10, _pGameMode->getHandCount() );
    SW_EXPECT_EQUAL( 30, CardBattleGameModeComponentTestAccess::getEnemyHP( *_pGameMode ) );
    _manager.endPlay();
}

/** @brief [CardBattleGameModeTest] 자동 플레이가 이기면 상금을 내고, 결과를 보인 뒤 미니게임을 한 번 끝낸다(흐름이 없으면 오류) */
SW_TEST_CASE_F( CardBattleGameModeTest, AutoPlayedBattleIsWonWithTheReward )
{
    SW_EXPECT_LOG( "GameMode.FinishWithoutMinigame" );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_bAutoPlay", "true" ) );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_autoPlayInterval", "0.1" ) );
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    SW_EXPECT_FALSE( _pGameMode->playCard( 0 ) ); // 사람이 하지 않는다
    advance( 60 * 2 );                            // 여섯 수(세 장 · 턴 끝 · 두 장)와 결과 0.5 초를 넘긴다
    SW_EXPECT_EQUAL( MatchResult::Win, _pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 2, _pGameMode->getTurn() );
    SW_EXPECT_EQUAL( 45, _pGameMode->getPlayerHP() );
    vector<MinigameResultValue> listValue;
    _pGameMode->collectMinigameResult( listValue );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listValue.size() );
    SW_EXPECT_EQUAL( int64{ 30 }, listValue[0]._amount );
    _manager.endPlay();
}

/** @brief [CardBattleGameModeTest] 카드 효과 · 상대 의도의 음수 양은 `_amount` 의 Min 밖이라 카탈로그를 읽지 않는다(음수 공격은 방어를 채우고, 음수 방어 · 기력은 상태 읽기가 거절한다) */
SW_TEST_CASE( CardBattleGameModeTest, NegativeEffectAmountIsRefused )
{
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    CardBattleCatalog negativeCard;
    SW_EXPECT_FALSE( negativeCard.loadFromDetachedText( R"(<CardBattleCatalog><Card id="strike" name="Strike" cost="1"><Effect type="Damage" amount="6"/></Card>
        <Card id="leech" name="Leech" cost="0"><Effect type="Block" amount="-5"/></Card></CardBattleCatalog>)",
                                                        "NegativeEffectAmountIsRefused" ) );
    SW_EXPECT_FALSE( negativeCard.findIndex( hashed_string( "strike" ) ).has_value() ); // 틀린 원소가 있으면 카탈로그는 비어 있다

    CardBattleCatalog negativeIntent;
    SW_EXPECT_FALSE( negativeIntent.loadFromDetachedText( R"(<CardBattleCatalog><Card id="strike" name="Strike" cost="1"><Effect type="Damage" amount="6"/></Card>
        <Enemy id="medic" name="Medic" hp="30"><Intent type="Damage" amount="-3"/></Enemy></CardBattleCatalog>)",
                                                          "NegativeEffectAmountIsRefused" ) );

    CardBattleCatalog zeroAmount; // 경계: 0 은 받는다
    SW_EXPECT_TRUE( zeroAmount.loadFromDetachedText( R"(<CardBattleCatalog><Card id="wait" name="Wait" cost="0"><Effect type="Block" amount="0"/></Card></CardBattleCatalog>)", "NegativeEffectAmountIsRefused" ) );
}

/** @brief [CardBattleGameModeTest] 카드를 내지 않고 턴만 넘기면 상대의 피해가 쌓여 체력이 다한 턴에 지고, 끝난 판은 명령을 받지 않는다 */
SW_TEST_CASE_F( CardBattleGameModeTest, EndingEveryTurnLosesTheBattle )
{
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    for ( int32 turn = 1; turn < 10; ++turn ) // 체력 50 을 턴마다 5 씩 잃는다
    {
        SW_REQUIRE_TRUE( _pGameMode->endTurn() );
        SW_EXPECT_EQUAL( 50 - 5 * turn, _pGameMode->getPlayerHP() );
    }
    SW_EXPECT_EQUAL( MatchResult::Ongoing, _pGameMode->getPhase() );
    SW_REQUIRE_TRUE( _pGameMode->endTurn() );
    SW_EXPECT_EQUAL( 0, _pGameMode->getPlayerHP() );
    SW_EXPECT_EQUAL( MatchResult::Lose, _pGameMode->getPhase() );
    SW_EXPECT_FALSE( _pGameMode->endTurn() );
    _manager.endPlay();
}

SW_TEST_FILE_END()
