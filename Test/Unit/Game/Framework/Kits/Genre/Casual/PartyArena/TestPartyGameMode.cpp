// PartyGameModeTest — 파티 아레나 디렉터: 열기 전 명령 거절, 조작 명령과 상태 왕복, 무대 밖으로 나간 사람의 탈락 · 순위, 다음 라운드의 새 출발, 라운드 상한에서 끝나기. 봇 입력(nogpu).
#include "pch.h"

#include "Core/Serialization/BitWriter.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Casual/PartyArena/Component/PartyGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Casual/PartyArena/TrampolineArena.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Kits/Genre/Casual/PartyArena/TrampolineArenaTestAccess.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestPartyGameMode )

using namespace sw;

namespace
{
    /** @struct PartyGameModeComponentTestAccess @brief `PartyGameModeComponent` 의 비공개 값을 테스트에 엽니다. */
    struct PartyGameModeComponentTestAccess
    {
        static constexpr const utf8* kPhaseField = "_phase";

        static RoundSeriesPhase getPhase( const PartyGameModeComponent& self ) { return test::ReflectedFieldRead::readReference<RoundSeriesPhase>( self, kPhaseField ); }
    };

    constexpr float32 kPartyFrame     = 1.0f / 60.0f;
    constexpr int32   kMaxPartyFrames = 60 * 60; ///< 라운드 상한까지 하고도 남는 시뮬레이션 시간(프레임) — 벽시계와 무관하다

    /** @brief 우승자 번호입니다(`_winner` 는 `PROPERTY( RuntimeState )` 칸). */
    int32 getWinner( const PartyGameModeComponent& gameMode )
    { return test::ReflectedFieldRead::read<int32>( gameMode, "_winner" ); }

    constexpr const utf8* kPartyRoundXML = R"(<PartySeries winScore="100" placementPoints="3,2,1"><Round id="trampoline" timeLimit="3"/></PartySeries>)";

    /** @brief 3 초 라운드 시리즈를 건 게임 범위와 디렉터 하나입니다. */
    struct PartyGameModeTest
    {
        PartyRoundSeries                  _rounds{};
        RecordingSoundPlayer              _soundPlayer{};
        SubsystemCollection               _scope{};
        unique_ptr<game::ScopedGameScope> _pScopeBinding{};
        GameObjectManager                 _manager{};
        PartyGameModeComponent*           _pGameMode{ nullptr };

        PartyGameModeTest()
        {
            SW_REQUIRE_TRUE( _rounds.loadFromDetachedText( kPartyRoundXML, "PartyGameModeTest" ) );
            SW_REQUIRE_TRUE( _scope.registerBorrowed<ISoundPlayer>( &_soundPlayer ) && _scope.registerBorrowed<const PartyRoundSeries>( &_rounds ) );
            _pScopeBinding = make_unique<game::ScopedGameScope>( _scope );
            _pGameMode     = _manager.createGameObject( hashed_string( "Director" ) )->addComponent<PartyGameModeComponent>();
            SW_REQUIRE_NOT_NULL( _pGameMode );
            SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_roundLimit", "2" ) );
            SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_intermission", "0.5" ) );
            SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_resultHold", "0.5" ) );
            SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_roundSound", "PartyArenaRound" ) );
            SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_itemSpawnedSound", "PartyArenaItemSpawned" ) );
            SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_itemExpiredSound", "PartyArenaItemExpired" ) );
            SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_wonSound", "PartyArenaWon" ) );
            SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_lostSound", "PartyArenaLost" ) );
        }

        void advance( int32 frameCount )
        {
            for ( int32 frame = 0; frame < frameCount; ++frame )
            {
                _manager.update( GameSeconds{ kPartyFrame } );
            }
        }

        float32 getPlayerX() const { return _pGameMode->getPlayerPosition( PartyGameModeComponent::kLocalPlayer )._value._x; }
    };
} // namespace

/** @brief [PartyGameModeTest] 판이 열리기 전의 조작 명령은 거절한다 — 클라이언트가 먼저 와도 판을 바꾸지 않는다 */
SW_TEST_CASE( PartyGameModeTest, CommandsBeforeTheSeriesOpensAreRefused )
{
    GameObjectManager       manager;
    PartyGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<PartyGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_EXPECT_FALSE( pGameMode->isAcceptingInput() );
    SW_EXPECT_FALSE( pGameMode->submitPlayerInput( TrampolineInput{} ) );
    SW_EXPECT_EQUAL( PartyGameModeComponent::kNoWinner, getWinner( *pGameMode ) );
}

/** @brief [PartyGameModeTest] 사람은 명령으로 움직이고, 쓴 상태를 되살리면 같은 자리로 이어진다 */
SW_TEST_CASE_F( PartyGameModeTest, PlayerCommandsMoveAndTheStateRoundTrips )
{
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    const float32   startX = getPlayerX();
    TrampolineInput input;
    input._moveX = -1.0f;
    for ( int32 frame = 0; frame < 30; ++frame )
    {
        SW_EXPECT_TRUE( _pGameMode->submitPlayerInput( input ) );
        advance( 1 );
    }
    const float32 movedX = getPlayerX();
    SW_EXPECT_TRUE( movedX < startX - 0.5f );

    vector<uint8> bytes = StateBytesTestUtil::computeStateBytes( *_pGameMode );
    advance( 30 );
    sw::ComponentStateCodec::restoreComponent( *_pGameMode, std::move( bytes ) );
    SW_EXPECT_NEAR( movedX, getPlayerX(), 1.0e-4f );
    SW_EXPECT_EQUAL( 0, _pGameMode->getRound() );
    _manager.endPlay();
}

/** @brief [PartyGameModeTest] 락스텝 와이어로 받은 입력은 사람의 입력과 같은 길로 들어오고, 깨졌거나 남는 바이트는 버린다 */
SW_TEST_CASE_F( PartyGameModeTest, EncodedInputTakesTheSameWayAndBrokenBytesAreDropped )
{
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    TrampolineInput input;
    input._moveX = -1.0f;
    BitWriter writer;
    TrampolineArena::writeInput( writer, input );
    writer.alignToByte();
    const float32 startX = getPlayerX();
    for ( int32 frame = 0; frame < 30; ++frame )
    {
        SW_EXPECT_TRUE( _pGameMode->submitEncodedInput( PartyGameModeComponent::kLocalPlayer, writer.getBytes() ) );
        advance( 1 );
    }
    SW_EXPECT_TRUE( getPlayerX() < startX - 0.5f );

    SW_EXPECT_LOG( "PartyArena.InputUnreadable" );
    vector<uint8> tooShort( 1, uint8{ 0xFF } );
    SW_EXPECT_FALSE( _pGameMode->submitEncodedInput( PartyGameModeComponent::kLocalPlayer, tooShort ) );
    _manager.endPlay();
}

/** @brief [PartyGameModeTest] 무대 밖으로 나가면 떨어지고, 라운드 상한까지 하면 우승 점수가 없어도 끝나며, 미니게임을 한 번 끝낸다(흐름이 없으면 오류) */
SW_TEST_CASE_F( PartyGameModeTest, RunningOffFallsAndTheRoundLimitEndsTheSeries )
{
    SW_EXPECT_LOG( "GameMode.FinishWithoutMinigame" );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_winReward", "50" ) );
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    TrampolineInput input;
    input._moveX = 1.0f;
    for ( int32 frame = 0; frame < kMaxPartyFrames && PartyGameModeComponentTestAccess::getPhase( *_pGameMode ) != RoundSeriesPhase::Finished; ++frame )
    {
        (void)_pGameMode->submitPlayerInput( input ); // 쉬는 시간에는 받지 않는다
        advance( 1 );
    }
    SW_REQUIRE_TRUE( PartyGameModeComponentTestAccess::getPhase( *_pGameMode ) == RoundSeriesPhase::Finished );
    SW_EXPECT_TRUE( _pGameMode->getPlayerRingOutCount() > 0 );
    SW_EXPECT_TRUE( _pGameMode->getPlayerTotal() > 0 ); // 순위 점수는 꼴찌도 받는다
    SW_EXPECT_FALSE( _pGameMode->isAcceptingInput() );
    vector<MinigameResultValue> listValue;
    _pGameMode->collectMinigameResult( listValue );
    SW_EXPECT_EQUAL( getWinner( *_pGameMode ) == PartyGameModeComponent::kLocalPlayer ? size_t{ 1 } : size_t{ 0 }, listValue.size() );
    advance( 60 ); // 결과 0.5 초를 넘긴다
    _manager.endPlay();
}

/** @brief [PartyGameModeTest] 쉬는 시간 뒤의 다음 라운드는 라운드 점수 0 과 출발 무적으로 새로 시작하고, 총점은 이어진다 */
SW_TEST_CASE_F( PartyGameModeTest, NextRoundStartsFreshAndKeepsTheTotal )
{
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    for ( int32 frame = 0; frame < kMaxPartyFrames && PartyGameModeComponentTestAccess::getPhase( *_pGameMode ) == RoundSeriesPhase::RoundActive; ++frame )
    {
        advance( 1 );
    }
    SW_REQUIRE_TRUE( PartyGameModeComponentTestAccess::getPhase( *_pGameMode ) == RoundSeriesPhase::Intermission );
    const int32 firstRoundTotal = _pGameMode->getPlayerTotal();
    SW_EXPECT_TRUE( firstRoundTotal > 0 );
    for ( int32 frame = 0; frame < kMaxPartyFrames && PartyGameModeComponentTestAccess::getPhase( *_pGameMode ) == RoundSeriesPhase::Intermission; ++frame )
    {
        advance( 1 );
    }
    SW_REQUIRE_TRUE( PartyGameModeComponentTestAccess::getPhase( *_pGameMode ) == RoundSeriesPhase::RoundActive );
    SW_EXPECT_EQUAL( 1, _pGameMode->getRound() );
    SW_EXPECT_EQUAL( 0, _pGameMode->getPlayerRoundScore() );
    SW_EXPECT_EQUAL( firstRoundTotal, _pGameMode->getPlayerTotal() );
    const TrampolineArena::Player* const pPlayer = _pGameMode->getArena().findPlayer( PartyGameModeComponent::kLocalPlayer );
    SW_REQUIRE_NOT_NULL( pPlayer );
    SW_EXPECT_TRUE( pPlayer->_invulnerableTimer.isActive() );
    _manager.endPlay();
}

/** @brief [PartyGameModeTest] 봇은 가장자리에서 가운데로 돌아오고, 면에 닿은 동안 점프를 누르며, 없는 번호에는 빈 입력을 낸다 */
SW_TEST_CASE( PartyGameModeTest, BotReturnsFromTheEdge )
{
    TrampolineArena arena;
    SW_REQUIRE_TRUE( arena.initialize( TrampolineRules{}, 2, Duration::zero(), 0, 5u, nullptr, nullptr ) );
    arena.start();
    TrampolineInput push;
    push._moveX = 1.0f; // 사람 0 은 (4, 0) 에서 시작해 +X 로 나간다
    int32 steps = 0;
    while ( arena.findPlayer( 0 )->_position._x < 6.5f && steps < 600 )
    {
        arena.setInput( 0, push );
        TrampolineArenaTestAccess::step( arena );
        ++steps;
    }
    SW_REQUIRE_TRUE( arena.findPlayer( 0 )->_position._x >= 6.5f );
    SW_EXPECT_TRUE( arena.makeBotInput( 0 )._moveX < 0.0f );
    SW_EXPECT_NEAR( 0.0f, arena.makeBotInput( 7 )._moveX, 1.0e-6f );
}

SW_TEST_FILE_END()
