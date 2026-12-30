// RhythmGameModeTest — 리듬 디렉터: 열기 전 명령 거절, 음악 시계(넘긴 시각까지만 흐르고 되감기지 않는다), 레인 명령 판정과 상태 왕복, 자동 플레이로 깬 곡의 결과(nogpu).
#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/File/FileUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Casual/Rhythm/Component/RhythmGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestRhythmGameMode )

using namespace sw;

namespace
{
    /** @struct RhythmGameModeComponentTestAccess @brief `RhythmGameModeComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RhythmGameModeComponentTestAccess
    {
        static constexpr const utf8* kHoldBreakCountField = "_holdBreakCount";

        static int32 getHoldBreakCount( const RhythmGameModeComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kHoldBreakCountField ); }

        static constexpr const utf8* kLastGradeField = "_lastGrade";

        static hashed_string getLastGrade( const RhythmGameModeComponent& self ) { return test::ReflectedFieldRead::read<hashed_string>( self, kLastGradeField ); }
    };

    constexpr float32 kRhythmFrame = 1.0f / 60.0f;

    // 레인 둘. 레인 0 의 롱노트(2 ~ 4 초), 레인 1 의 보통 노트(3 초). 판정은 셋이다.
    constexpr const utf8* kRhythmChartXML = R"(<Chart title="Song" artist="Band" level="1" lanes="2"><Bpm beat="0" bpm="120"/><Note lane="0" beat="4" endBeat="8"/><Note lane="1" beat="6"/></Chart>)";

    /** @brief 채보 파일을 가리키는 디렉터 하나입니다. */
    /** @brief 디렉터의 판 규칙입니다(`stage.scene.xml` 과 같은 값). */
    constexpr const utf8* kJudgeDataXML = R"(<_playSettings _failedRank="F" _missLifeDelta="-4" _maxLife="100" _initialLife="100" _comboBonusPerCombo="0" _comboBonusCap="100" _globalOffset="0" _scrollMode="ConstantSpeed"><_listWindow>
<RhythmJudgeWindow _lifeDelta="1"><_window _grade="Cool" early="0.045" late="0.045" _score="300" _bBreaksCombo="false" /></RhythmJudgeWindow>
<RhythmJudgeWindow _lifeDelta="0"><_window _grade="Good" early="0.09" late="0.09" _score="150" _bBreaksCombo="false" /></RhythmJudgeWindow>
<RhythmJudgeWindow _lifeDelta="-2"><_window _grade="Bad" early="0.14" late="0.14" _score="50" _bBreaksCombo="true" /></RhythmJudgeWindow>
</_listWindow>
<_listRank>
<GradeThreshold id="S" min="95" />
<GradeThreshold id="A" min="90" />
<GradeThreshold id="B" min="80" />
<GradeThreshold id="C" min="70" />
<GradeThreshold id="D" min="0" />
</_listRank></_playSettings>)";
    /** @brief 디렉터 원소입니다 — 차트 id, 판정 데이터. */
    constexpr const utf8* kDirectorXML = R"(<RhythmGameModeComponent _chart="%#" _resultHold="0.5" _winReward="25" _judgedSound="RhythmJudged" _missedSound="RhythmMissed" _emptyPressSound="RhythmEmptyPress">%#</RhythmGameModeComponent>)";

    struct RhythmGameModeTest
    {
        const test::ScopedScratchDomain   _domain;
        RecordingSoundPlayer              _soundPlayer{};
        SubsystemCollection               _scope{};
        unique_ptr<game::ScopedGameScope> _pScopeBinding{};
        GameObjectManager                 _manager{};
        RhythmGameModeComponent*          _pGameMode{ nullptr };

        RhythmGameModeTest()
        {
            SW_REQUIRE_TRUE( _scope.registerBorrowed<ISoundPlayer>( &_soundPlayer ) );
            _pScopeBinding = make_unique<game::ScopedGameScope>( _scope );
            SW_REQUIRE_TRUE( FileUtil::writeFile( _domain.makeDiskPath( "song.chart.xml" ), kRhythmChartXML ).has_value() );
            _pGameMode = _manager.createGameObject( hashed_string( "Director" ) )->addComponent<RhythmGameModeComponent>();
            SW_REQUIRE_NOT_NULL( _pGameMode );
            // 판정 창 · 등급 표는 씬 데이터다(필수 칸) — 씬이 적는 것과 같은 모양으로 읽힌다.
            StringBuilder<constant::buffer::kMax2048> xml;
            xml.appendFormat( kDirectorXML, test::ScopedScratchDomain::makeID( "song.chart.xml" ).str(), kJudgeDataXML );
            SW_REQUIRE_TRUE( XMLSerializer::deserialize( _pGameMode, *RhythmGameModeComponent::StaticType(), xml.view() ).isRead() );
        }

        void advance( int32 frameCount )
        {
            for ( int32 frame = 0; frame < frameCount; ++frame )
            {
                _manager.update( GameSeconds{ kRhythmFrame } );
            }
        }
    };
} // namespace

/** @brief [RhythmGameModeTest] 곡이 열리기 전의 시각 · 레인 명령은 거절한다 */
SW_TEST_CASE( RhythmGameModeTest, CommandsBeforeTheSongOpensAreRefused )
{
    GameObjectManager        manager;
    RhythmGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<RhythmGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_EXPECT_FALSE( pGameMode->submitMusicTime( 1.0f ) );
    SW_EXPECT_FALSE( pGameMode->setLaneHeld( 0, true ) );
    SW_EXPECT_FALSE( pGameMode->setLaneHeld( 0, false ) );
    SW_EXPECT_NULL( pGameMode->findChart() );
}

/** @brief [RhythmGameModeTest] 음악 시계의 곡은 넘긴 시각까지만 흐른다 — 프레임이 흘러도 놓치지 않고, 이른 시각을 넘겨도 되감기지 않는다 */
SW_TEST_CASE_F( RhythmGameModeTest, MusicClockAdvancesOnlyByTheSubmittedTime )
{
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    advance( 600 ); // 10 초 — 곡(4 초)보다 길다
    SW_EXPECT_EQUAL( 0, _pGameMode->getSession().getJudgedCount() );
    SW_EXPECT_NEAR( 0.0f, _pGameMode->getMusicTime(), 1.0e-6f );
    SW_EXPECT_TRUE( _pGameMode->submitMusicTime( 2.5f ) );
    advance( 1 );
    SW_EXPECT_EQUAL( 2, _pGameMode->getSession().getMissCount() ); // 머리를 놓친 롱노트는 끝도 놓친다
    SW_EXPECT_EQUAL( 2, _soundPlayer.countPosted( "RhythmMissed" ) );
    SW_EXPECT_EQUAL( 0, _soundPlayer.countPosted( "RhythmJudged" ) );
    SW_EXPECT_TRUE( _pGameMode->submitMusicTime( 1.0f ) );
    SW_EXPECT_NEAR( 2.5f, _pGameMode->getMusicTime(), 1.0e-6f );
    _manager.endPlay();
}

/** @brief [RhythmGameModeTest] 레인 명령은 지금 시각에 판정하고, 쓴 상태를 되살리면 누르고 있는 롱노트까지 이어진다 */
SW_TEST_CASE_F( RhythmGameModeTest, LaneCommandsAreJudgedAndTheStateRoundTrips )
{
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    SW_EXPECT_FALSE( _pGameMode->setLaneHeld( 2, true ) ); // 없는 레인
    SW_EXPECT_TRUE( _pGameMode->submitMusicTime( 2.01f ) );
    SW_EXPECT_TRUE( _pGameMode->setLaneHeld( 0, true ) );
    advance( 1 );
    SW_EXPECT_EQUAL( 1, _pGameMode->getSession().getJudgedCount() );
    SW_EXPECT_EQUAL( 0, _pGameMode->getSession().getMissCount() );
    SW_EXPECT_EQUAL( 1, _soundPlayer.countPosted( "RhythmJudged" ) );
    SW_EXPECT_TRUE( _pGameMode->getSession().isHolding( 0 ) );

    vector<uint8> bytes = StateBytesTestUtil::computeStateBytes( *_pGameMode );
    SW_EXPECT_TRUE( _pGameMode->submitMusicTime( 3.9f ) );
    advance( 1 );
    SW_EXPECT_EQUAL( 2, _pGameMode->getSession().getJudgedCount() ); // 레인 1 을 놓쳤다
    sw::ComponentStateCodec::restoreComponent( *_pGameMode, std::move( bytes ) );
    SW_EXPECT_EQUAL( 1, _pGameMode->getSession().getJudgedCount() );
    SW_EXPECT_TRUE( _pGameMode->getSession().isHolding( 0 ) );
    SW_EXPECT_NEAR( 2.01f, _pGameMode->getMusicTime(), 1.0e-4f );
    _manager.endPlay();
}

/** @brief [RhythmGameModeTest] 롱노트를 끝 창보다 먼저 떼면 끊김 하나로 센다 — 머리를 놓친 롱노트의 끝 놓침은 세지 않는다 */
SW_TEST_CASE_F( RhythmGameModeTest, EarlyReleaseBreaksTheHold )
{
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    SW_EXPECT_TRUE( _pGameMode->submitMusicTime( 2.0f ) );
    SW_EXPECT_TRUE( _pGameMode->setLaneHeld( 0, true ) );
    advance( 1 );
    SW_EXPECT_EQUAL( hashed_string( "Cool" ), RhythmGameModeComponentTestAccess::getLastGrade( *_pGameMode ) );
    SW_EXPECT_TRUE( _pGameMode->submitMusicTime( 2.8f ) );
    SW_EXPECT_TRUE( _pGameMode->setLaneHeld( 0, false ) );
    advance( 1 );
    SW_EXPECT_EQUAL( 1, RhythmGameModeComponentTestAccess::getHoldBreakCount( *_pGameMode ) );
    SW_EXPECT_EQUAL( 1, _pGameMode->getSession().getMissCount() );
    SW_EXPECT_EQUAL( hashed_string( "Miss" ), RhythmGameModeComponentTestAccess::getLastGrade( *_pGameMode ) );
    _manager.endPlay();
}

/** @brief [RhythmGameModeTest] 시뮬레이션 시계 · 자동 플레이의 곡은 모두 맞혀 깨고, 결과를 보인 뒤 미니게임을 한 번 끝낸다(흐름이 없으면 오류) */
SW_TEST_CASE_F( RhythmGameModeTest, AutoPlayedSongIsClearedWithTheReward )
{
    SW_EXPECT_LOG( "GameMode.FinishWithoutMinigame" );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_clock", "Simulation" ) );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_bAutoPlay", "true" ) );
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    SW_EXPECT_FALSE( _pGameMode->submitMusicTime( 3.0f ) ); // 이 판의 시계가 아니다
    SW_EXPECT_FALSE( _pGameMode->setLaneHeld( 0, true ) );
    advance( 60 * 5 );
    SW_EXPECT_EQUAL( MatchResult::Win, _pGameMode->getSession().getState() );
    SW_EXPECT_EQUAL( 3, _pGameMode->getSession().getMaxCombo() );
    SW_EXPECT_EQUAL( 900, _pGameMode->getScore() ); // 기본 창의 가장 좁은 등급 300 점 셋
    vector<MinigameResultValue> listValue;
    _pGameMode->collectMinigameResult( listValue );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listValue.size() );
    SW_EXPECT_EQUAL( int64{ 25 }, listValue[0]._amount );
    advance( 60 );
    _manager.endPlay();
}

/** @brief [RhythmGameModeTest] 사람이 친 곡은 입력 기록을 남기고, 끝난 판은 그 기록을 처음부터 다시 돌려도 같은 결과다(`Rhythm.ReplayDiverged` 오류가 나지 않는다) */
SW_TEST_CASE_F( RhythmGameModeTest, PlayedSongKeepsInputRecordsThatReplayToTheSameResult )
{
    SW_EXPECT_LOG( "GameMode.FinishWithoutMinigame" );
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    SW_REQUIRE_TRUE( _pGameMode->submitMusicTime( 2.01f ) );
    SW_REQUIRE_TRUE( _pGameMode->setLaneHeld( 0, true ) ); // 롱노트의 머리
    advance( 1 );
    SW_REQUIRE_TRUE( _pGameMode->submitMusicTime( 3.0f ) );
    SW_REQUIRE_TRUE( _pGameMode->setLaneHeld( 1, true ) );
    advance( 1 );
    SW_REQUIRE_TRUE( _pGameMode->submitMusicTime( 4.0f ) );
    SW_REQUIRE_TRUE( _pGameMode->setLaneHeld( 0, false ) ); // 롱노트의 끝 — 마지막 판정이라 판이 끝난다
    SW_EXPECT_EQUAL( MatchResult::Win, _pGameMode->getSession().getState() );
    SW_EXPECT_EQUAL( size_t{ 3 }, _pGameMode->getSession().getInputRecords().size() );
    advance( 1 ); // 끝난 판을 다시 돌려 견주는 것은 이 프레임이다
    advance( 60 );
    _manager.endPlay();
}

/** @brief [RhythmGameModeTest] 곡 중에 켠 자동 플레이가 남은 노트를 치고 누르던 롱노트를 끝낸다 — 그 누름도 기록에 남아 다시 돌리면 같은 결과다 */
SW_TEST_CASE_F( RhythmGameModeTest, AutoPlayTurnedOnMidSongPlaysTheRest )
{
    SW_EXPECT_LOG( "GameMode.FinishWithoutMinigame" );
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    SW_REQUIRE_TRUE( _pGameMode->submitMusicTime( 2.01f ) );
    SW_REQUIRE_TRUE( _pGameMode->setLaneHeld( 0, true ) ); // 롱노트의 머리는 손으로
    advance( 1 );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_bAutoPlay", "true" ) );
    SW_EXPECT_FALSE( _pGameMode->setLaneHeld( 1, true ) );
    SW_REQUIRE_TRUE( _pGameMode->submitMusicTime( 4.5f ) ); // 레인 1 의 판정 시각(3 초)과 롱노트의 끝(4 초)을 지난다
    advance( 1 );
    SW_EXPECT_EQUAL( MatchResult::Win, _pGameMode->getSession().getState() );
    SW_EXPECT_EQUAL( 0, _pGameMode->getSession().getMissCount() );
    SW_EXPECT_EQUAL( 3, _pGameMode->getSession().getMaxCombo() );
    SW_EXPECT_EQUAL( size_t{ 2 }, _pGameMode->getSession().getInputRecords().size() ); // 손의 누름 하나와 자동 누름 하나
    advance( 60 );
    _manager.endPlay();
}

/** @brief [RhythmGameModeTest] 판정 창 · 등급 표를 적지 않은 디렉터 데이터는 읽지 못한다 — 코드 기본 표로 조용히 돌지 않는다 */
SW_TEST_CASE( RhythmGameModeTest, JudgeDataIsRequired )
{
    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    // 빠진 칸의 초기값(0)은 반사의 `Min` 밖이라 읽기 공통 끝도 칸마다 알린다 — 빠졌다는 오류와 함께 난다.
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    GameObjectManager        manager;
    RhythmGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<RhythmGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    StringBuilder<constant::buffer::kMax2048> xml;
    xml.appendFormat( kDirectorXML, "game/none.chart.xml", "" );
    SW_EXPECT_FALSE( XMLSerializer::deserialize( pGameMode, *RhythmGameModeComponent::StaticType(), xml.view() ).isRead() );
}

SW_TEST_FILE_END()
