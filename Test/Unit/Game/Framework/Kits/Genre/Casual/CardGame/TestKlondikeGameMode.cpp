// KlondikeGameModeTest — 클론다이크 디렉터: 열기 전 명령 거절, 새 판의 장수, 뽑기 · 되돌리기, 어떤 명령을 섞어도 52 장이 그대로이고 모두 되돌리면 새 판으로 돌아옴, 쓴 상태 왕복, 없는 출발 자리 거절, 자동 플레이가 판을 끝냄, 씬의 씨앗 35 가 지는 판과 이기는 판(nogpu).
#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/Component/KlondikeGameModeComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/MatchGameModeComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestKlondikeGameMode )

using namespace sw;

namespace
{
    /** @struct KlondikeGameModeComponentTestAccess @brief `KlondikeGameModeComponent` 의 비공개 값을 테스트에 엽니다. */
    struct KlondikeGameModeComponentTestAccess
    {
        static constexpr const utf8* kGameField = "_game";

        static optional<int32> findFoundationCount( const KlondikeGameModeComponent& self ) { return test::ReflectedFieldRead::readReference<optional<KlondikeGame>>( self, kGameField ).transform( &KlondikeGame::getFoundationCardCount ); }
        static optional<int32> findMoveCount( const KlondikeGameModeComponent& self )
        {
            return test::ReflectedFieldRead::readReference<optional<KlondikeGame>>( self, kGameField ).transform( []( const KlondikeGame& game )
            { return game.getState()._moveCount; } );
        }
        static optional<int32> findStockCount( const KlondikeGameModeComponent& self )
        {
            return test::ReflectedFieldRead::readReference<optional<KlondikeGame>>( self, kGameField ).transform( []( const KlondikeGame& game )
            { return game.getState()._stock.getCount(); } );
        }
        static optional<int32> findUndoCount( const KlondikeGameModeComponent& self ) { return test::ReflectedFieldRead::readReference<optional<KlondikeGame>>( self, kGameField ).transform( &KlondikeGame::getUndoCount ); }
        static optional<int32> findWasteCount( const KlondikeGameModeComponent& self )
        {
            return test::ReflectedFieldRead::readReference<optional<KlondikeGame>>( self, kGameField ).transform( []( const KlondikeGame& game )
            { return game.getState()._waste.getCount(); } );
        }
    };

    constexpr float32 kKlondikeFrame = 1.0f / 60.0f;
    constexpr int32   kDeckCardCount = 52;
    constexpr int32   kDealtStock    = 24; // 28 장을 일곱 열에 나누고 남는다

    /** @brief 디렉터 원소입니다(`klondike.scene.xml` 과 같은 모양, 상금과 결과 시간만 다르다). */
    constexpr const utf8* kKlondikeDirectorXML = R"(<KlondikeGameModeComponent _seed="7" _resultHold="0.5" _winReward="30"
        _moveSound="CardBattlePlay" _drawSound="CardBattleEndTurn" _refusedSound="CardBattleRefused" _wonSound="CardBattleWon" _lostSound="CardBattleLost">
        <_rules _drawCount="1" _maxRecycle="-1" /></KlondikeGameModeComponent>)";

    /** @brief 게임 범위(소리 재생기)와 디렉터 하나입니다. */
    struct KlondikeGameModeTest
    {
        RecordingSoundPlayer              _soundPlayer{};
        SubsystemCollection               _scope{};
        unique_ptr<game::ScopedGameScope> _pScopeBinding{};
        GameObjectManager                 _manager{};
        KlondikeGameModeComponent*        _pGameMode{ nullptr };

        KlondikeGameModeTest()
        {
            SW_REQUIRE_TRUE( _scope.registerBorrowed<ISoundPlayer>( &_soundPlayer ) );
            _pScopeBinding = make_unique<game::ScopedGameScope>( _scope );
            _pGameMode     = _manager.createGameObject( hashed_string( "Director" ) )->addComponent<KlondikeGameModeComponent>();
            SW_REQUIRE_NOT_NULL( _pGameMode );
            SW_REQUIRE_TRUE( XMLSerializer::deserialize( _pGameMode, *KlondikeGameModeComponent::StaticType(), kKlondikeDirectorXML ).isRead() );
        }

        void advance( int32 frameCount )
        {
            for ( int32 frame = 0; frame < frameCount; ++frame )
            {
                _manager.update( GameSeconds{ kKlondikeFrame } );
            }
        }

        /** @brief 스톡 · 웨이스트 · 열 · 파운데이션에 있는 카드의 합입니다(어떤 명령을 해도 52 다). */
        int32 countCards() const
        {
            const KlondikeGame::State& state = _pGameMode->getGame().getState();
            int32                total = state._stock.getCount() + state._waste.getCount() + _pGameMode->getGame().getFoundationCardCount();
            for ( const CardPile& column : state._arrTableau )
            {
                total += column.getCount();
            }
            return total;
        }
    };
} // namespace

/** @brief [KlondikeGameModeTest] 판이 열리기 전의 명령은 거절한다 */
SW_TEST_CASE( KlondikeGameModeTest, CommandsBeforeTheDealOpensAreRefused )
{
    GameObjectManager           manager;
    KlondikeGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<KlondikeGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_EXPECT_FALSE( MatchGameModeComponentTestAccess::isAwaitingPlayerCommand( *pGameMode ) );
    SW_EXPECT_FALSE( pGameMode->drawStock() );
    SW_EXPECT_FALSE( pGameMode->moveFrom( KlondikeGameModeComponent::kWasteSource ) );
    SW_EXPECT_FALSE( pGameMode->undo() );
    SW_EXPECT_FALSE( KlondikeGameModeComponentTestAccess::findStockCount( *pGameMode ).has_value() );
}

/** @brief [KlondikeGameModeTest] 새 판은 스톡 24 장이고, 뽑기는 웨이스트로 한 장 옮기며 되돌리면 새 판이다 */
SW_TEST_CASE_F( KlondikeGameModeTest, DrawAndUndoFollowTheRules )
{
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    SW_EXPECT_EQUAL( kDealtStock, *KlondikeGameModeComponentTestAccess::findStockCount( *_pGameMode ) );
    SW_EXPECT_EQUAL( 0, *KlondikeGameModeComponentTestAccess::findWasteCount( *_pGameMode ) );
    SW_EXPECT_EQUAL( 0, *KlondikeGameModeComponentTestAccess::findFoundationCount( *_pGameMode ) );
    SW_EXPECT_FALSE( _pGameMode->undo() ); // 되돌릴 것이 없다
    SW_EXPECT_TRUE( _pGameMode->drawStock() );
    SW_EXPECT_EQUAL( kDealtStock - 1, *KlondikeGameModeComponentTestAccess::findStockCount( *_pGameMode ) );
    SW_EXPECT_EQUAL( 1, *KlondikeGameModeComponentTestAccess::findWasteCount( *_pGameMode ) );
    SW_EXPECT_EQUAL( 1, *KlondikeGameModeComponentTestAccess::findUndoCount( *_pGameMode ) );
    SW_EXPECT_TRUE( _pGameMode->undo() );
    SW_EXPECT_EQUAL( kDealtStock, *KlondikeGameModeComponentTestAccess::findStockCount( *_pGameMode ) );
    SW_EXPECT_EQUAL( 0, *KlondikeGameModeComponentTestAccess::findMoveCount( *_pGameMode ) );
    _manager.endPlay();
}

/** @brief [KlondikeGameModeTest] 없는 출발 자리와 빈 웨이스트는 거절한다 */
SW_TEST_CASE_F( KlondikeGameModeTest, UnknownSourceAndEmptyWasteAreRefused )
{
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    SW_EXPECT_FALSE( _pGameMode->moveFrom( -1 ) );
    SW_EXPECT_FALSE( _pGameMode->moveFrom( KlondikeGameModeComponent::kSourceCount ) );
    SW_EXPECT_FALSE( _pGameMode->moveFrom( KlondikeGameModeComponent::kWasteSource ) ); // 웨이스트가 비었다
    SW_EXPECT_EQUAL( 0, *KlondikeGameModeComponentTestAccess::findMoveCount( *_pGameMode ) );
    _manager.endPlay();
}

/** @brief [KlondikeGameModeTest] 출발 자리를 돌며 옮기고 뽑아도 카드는 52 장 그대로이고, 모두 되돌리면 새 판으로 돌아온다 */
SW_TEST_CASE_F( KlondikeGameModeTest, EveryCommandKeepsTheDeckAndUndoReturnsToTheDeal )
{
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    constexpr int32 kRoundCount = 60;
    for ( int32 round = 0; round < kRoundCount; ++round )
    {
        for ( int32 source = KlondikeGameModeComponent::kWasteSource; source < KlondikeGameModeComponent::kSourceCount; ++source )
        {
            const int32 movesBefore = *KlondikeGameModeComponentTestAccess::findMoveCount( *_pGameMode );
            const bool  bMoved      = _pGameMode->moveFrom( source );
            // 옮기면 한 수 이상 늘고(남은 것이 올리기뿐이면 자동 완료가 한 수를 더한다) 거절은 판을 건드리지 않는다.
            const int32 movesAfter = *KlondikeGameModeComponentTestAccess::findMoveCount( *_pGameMode );
            SW_EXPECT_TRUE( bMoved ? movesAfter > movesBefore : movesAfter == movesBefore );
            SW_EXPECT_EQUAL( kDeckCardCount, countCards() );
        }
        (void)_pGameMode->drawStock(); // 스톡도 웨이스트도 비면 거절이다
        SW_EXPECT_EQUAL( kDeckCardCount, countCards() );
    }
    SW_EXPECT_EQUAL( *KlondikeGameModeComponentTestAccess::findMoveCount( *_pGameMode ), *KlondikeGameModeComponentTestAccess::findUndoCount( *_pGameMode ) );
    // 이겨서 끝난 판은 되돌리지 않는다(명령을 받지 않는다) — 이긴 판이면 새 판으로 돌아오는 검사는 건너뛴다.
    if ( _pGameMode->isMatchEnded() == false )
    {
        while ( _pGameMode->undo() )
        {
        }
        SW_EXPECT_EQUAL( kDealtStock, *KlondikeGameModeComponentTestAccess::findStockCount( *_pGameMode ) );
        SW_EXPECT_EQUAL( 0, *KlondikeGameModeComponentTestAccess::findWasteCount( *_pGameMode ) );
        SW_EXPECT_EQUAL( 0, *KlondikeGameModeComponentTestAccess::findFoundationCount( *_pGameMode ) );
        SW_EXPECT_EQUAL( 0, *KlondikeGameModeComponentTestAccess::findMoveCount( *_pGameMode ) );
    }
    _manager.endPlay();
}

/** @brief [KlondikeGameModeTest] 쓴 상태를 되살리면 그 판으로 이어진다 */
SW_TEST_CASE_F( KlondikeGameModeTest, StateRoundTripsToTheSameDeal )
{
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    SW_EXPECT_TRUE( _pGameMode->drawStock() );
    SW_EXPECT_TRUE( _pGameMode->drawStock() );
    vector<uint8> bytes = StateBytesTestUtil::computeStateBytes( *_pGameMode );
    SW_EXPECT_TRUE( _pGameMode->drawStock() );
    sw::ComponentStateCodec::restoreComponent( *_pGameMode, std::move( bytes ) );
    SW_EXPECT_EQUAL( kDealtStock - 2, *KlondikeGameModeComponentTestAccess::findStockCount( *_pGameMode ) );
    SW_EXPECT_EQUAL( 2, *KlondikeGameModeComponentTestAccess::findWasteCount( *_pGameMode ) );
    SW_EXPECT_EQUAL( 2, *KlondikeGameModeComponentTestAccess::findUndoCount( *_pGameMode ) ); // 되돌리기 기록도 함께 돌아온다
    _manager.endPlay();
}

/** @brief [KlondikeGameModeTest] 자동 플레이는 사람의 명령을 받지 않고, 판을 이기거나 막힐 때까지 두어 결과를 보인 뒤 미니게임을 한 번 끝낸다(흐름이 없으면 오류) */
SW_TEST_CASE_F( KlondikeGameModeTest, AutoPlayEndsTheDealWithAResult )
{
    SW_EXPECT_LOG( "GameMode.FinishWithoutMinigame" );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_bAutoPlay", "true" ) );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_autoPlayInterval", "0.01" ) );
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    SW_EXPECT_FALSE( _pGameMode->drawStock() ); // 사람이 하지 않는다
    SW_EXPECT_FALSE( _pGameMode->moveFrom( 1 ) );
    advance( 60 * 120 ); // 한 프레임에 한 수 — 올리기 · 놓기 백여 수 사이사이 스톡을 한 바퀴(25 수)까지 돌아도 넘는다
    SW_EXPECT_TRUE( _pGameMode->isMatchEnded() );
    const MatchResult result = _pGameMode->getMatchResult();
    SW_EXPECT_TRUE( result == MatchResult::Win || result == MatchResult::Lose );
    SW_EXPECT_EQUAL( kDeckCardCount, countCards() );
    if ( result == MatchResult::Win )
        SW_EXPECT_EQUAL( kDeckCardCount, *KlondikeGameModeComponentTestAccess::findFoundationCount( *_pGameMode ) );
    _manager.endPlay();
}

/** @brief [KlondikeGameModeTest] 씬(`klondike.scene.xml`)의 씨앗 35 는 뽑고 되돌린 새 판을 자동 플레이에 맡기면 여섯 장만 올리고 막혀 진다 */
SW_TEST_CASE_F( KlondikeGameModeTest, SceneSeedLosesWhenAutoPlayStartsFromTheDeal )
{
    SW_EXPECT_LOG( "GameMode.FinishWithoutMinigame" );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_seed", "35" ) );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_autoPlayInterval", "0.01" ) );
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->drawStock() );
    SW_REQUIRE_TRUE( _pGameMode->undo() );
    SW_EXPECT_TRUE( _pGameMode->getMatchResult() == MatchResult::Ongoing );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_bAutoPlay", "true" ) );
    advance( 60 * 10 );
    SW_EXPECT_TRUE( _pGameMode->getMatchResult() == MatchResult::Lose );
    SW_EXPECT_EQUAL( 6, *KlondikeGameModeComponentTestAccess::findFoundationCount( *_pGameMode ) );
    _manager.endPlay();
}

/** @brief [KlondikeGameModeTest] 같은 씨앗에서 두 장을 먼저 뽑고 맡기면 52 장을 모두 올려 이긴다 */
SW_TEST_CASE_F( KlondikeGameModeTest, SceneSeedWinsWhenAutoPlayStartsAfterTwoDraws )
{
    SW_EXPECT_LOG( "GameMode.FinishWithoutMinigame" );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_seed", "35" ) );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_autoPlayInterval", "0.01" ) );
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->drawStock() );
    SW_REQUIRE_TRUE( _pGameMode->drawStock() );
    SW_EXPECT_EQUAL( kDealtStock - 2, *KlondikeGameModeComponentTestAccess::findStockCount( *_pGameMode ) );
    SW_EXPECT_EQUAL( 2, *KlondikeGameModeComponentTestAccess::findWasteCount( *_pGameMode ) );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_bAutoPlay", "true" ) );
    advance( 60 * 10 );
    SW_EXPECT_TRUE( _pGameMode->getMatchResult() == MatchResult::Win );
    SW_EXPECT_EQUAL( kDeckCardCount, *KlondikeGameModeComponentTestAccess::findFoundationCount( *_pGameMode ) );
    _manager.endPlay();
}

SW_TEST_FILE_END()
