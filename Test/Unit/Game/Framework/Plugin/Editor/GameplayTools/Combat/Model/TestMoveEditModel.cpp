#include "pch.h"

#include "Editor/Common/Workspace/Undo/CommandStack.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Combat/Model/MoveEditModel.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMoveEditModel )

// MoveEditModelTest — 기술 프레임 데이터 편집 모델: 프레임 막대 경계 끌기(전체 길이 보존 · 하한에서 멈춤), 히트박스 사각형 · 구간, 기술 · 히트박스 더하기와 빼기.
// 명령마다 실행 → 되돌리기 한 단계 → 다시 하기를 보고, 고친 원문을 런타임 로더(`MoveCatalog`)로 다시 읽어 같은 값인지 본다(데이터 왕복). 원문의 주석은 남는다.

using namespace sw;
using namespace sw::editor;

namespace
{
    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 }; ///< 테스트마다 새로 만드는 되돌리기 스택의 한도

    /** @brief 기술 둘 — 지르기(발생 10 · 지속 2 · 후딜 14, 히트박스 하나 · 캔슬 창 하나)와 훅(히트박스 없음). */
    constexpr const utf8* kMoveXML = "<MoveCatalog>\n"
                                     "  <!-- 지르기 -->\n"
                                     "  <Move id=\"straight\" startup=\"10\" active=\"2\" recovery=\"14\" hitstun=\"20\" blockstun=\"12\">\n"
                                     "    <Hitbox x=\"0.6\" y=\"1.4\" w=\"1.4\" h=\"0.5\"/>\n"
                                     "    <Cancel moves=\"hook\" from=\"12\" to=\"22\" onHit=\"true\"/>\n"
                                     "  </Move>\n"
                                     "  <Move id=\"hook\" startup=\"15\" active=\"3\" recovery=\"20\"/>\n"
                                     "</MoveCatalog>\n";

    constexpr float32 kTolerance = 1.0e-5f;
} // namespace

// 지속과 후딜 사이 경계를 끌면 지속이 늘고 후딜이 줄어 전체 길이는 그대로다. 되돌리기 한 단계로 돌아오고, 고친 글을 런타임 로더가 같은 값으로 읽는다.
SW_TEST_CASE( MoveEditModelTest, FrameEdgeDragKeepsTheTotalAndRoundTrips )
{
    CommandStack  modelStack{ kTestLimit };
    MoveEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kMoveXML ) );
    SW_REQUIRE_EQUAL( 2u, model.getMoveCount() );
    SW_EXPECT_EQUAL( 25, model.computeSummary( 0 )._totalFrames );
    SW_EXPECT_EQUAL( 5, model.computeSummary( 0 )._hitAdvantage ); // 경직 20 - (전체 25 - 닿은 프레임 10)

    SW_REQUIRE_TRUE( model.moveFrameEdge( 0, MoveFrameEdge::ActiveEnd, 7 ) );
    SW_EXPECT_EQUAL( 9, model.getCatalog().getAt( 0 )._active );
    SW_EXPECT_EQUAL( 7, model.getCatalog().getAt( 0 )._recovery );
    SW_EXPECT_EQUAL( 25, model.computeSummary( 0 )._totalFrames );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<!-- 지르기 -->" ) != string::npos );
    SW_EXPECT_TRUE( model.getDocument().isUnsaved() );

    MoveCatalog reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( model.getDocument().getText(), "MoveEditModelTest" ) );
    SW_EXPECT_EQUAL( 9, reloaded.getAt( 0 )._active );
    SW_EXPECT_EQUAL( 10, reloaded.getAt( 0 )._startup );

    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( 2, model.getCatalog().getAt( 0 )._active );
    SW_EXPECT_EQUAL( string( kMoveXML ), model.getDocument().getText() );
    SW_REQUIRE_TRUE( modelStack.redo() );
    SW_EXPECT_EQUAL( 9, model.getCatalog().getAt( 0 )._active );
}

// 경계는 로더의 하한(발생 · 지속 1, 후딜 0)에서 멈춘다 — 넘겨 끌어도 로더가 거절할 글을 만들지 않는다. 움직일 것이 없으면 단계를 남기지 않는다.
SW_TEST_CASE( MoveEditModelTest, FrameEdgesStopAtTheLoaderMinimums )
{
    CommandStack  modelStack{ kTestLimit };
    MoveEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kMoveXML ) );

    SW_REQUIRE_TRUE( model.moveFrameEdge( 0, MoveFrameEdge::StartupEnd, 100 ) ); // 지속이 한 프레임 남을 때까지
    SW_EXPECT_EQUAL( 11, model.getCatalog().getAt( 0 )._startup );
    SW_EXPECT_EQUAL( 1, model.getCatalog().getAt( 0 )._active );
    SW_EXPECT_FALSE( model.moveFrameEdge( 0, MoveFrameEdge::StartupEnd, 5 ) );

    SW_REQUIRE_TRUE( model.moveFrameEdge( 1, MoveFrameEdge::RecoveryEnd, -100 ) );
    SW_EXPECT_EQUAL( 0, model.getCatalog().getAt( 1 )._recovery );
    SW_REQUIRE_TRUE( model.moveFrameEdge( 1, MoveFrameEdge::ActiveSpan, -100 ) ); // 지속 구간을 맨 앞으로 — 발생 1, 줄어든 만큼 후딜이 는다
    SW_EXPECT_EQUAL( 1, model.getCatalog().getAt( 1 )._startup );
    SW_EXPECT_EQUAL( 14, model.getCatalog().getAt( 1 )._recovery );
}

// 히트박스의 사각형과 구간, 캔슬 창 구간을 적으면 런타임 값이 따라오고 되돌리기 한 단계로 돌아온다.
SW_TEST_CASE( MoveEditModelTest, HitboxAndCancelEditsFollowTheRuntime )
{
    CommandStack  modelStack{ kTestLimit };
    MoveEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kMoveXML ) );

    SW_REQUIRE_TRUE( model.setHitboxRectangle( 0, 0, float2{ 0.75f, 1.575f }, float2{ 1.7f, 0.85f } ) );
    SW_EXPECT_NEAR( 1.7f, model.getCatalog().getAt( 0 )._listHitbox[0]._width, kTolerance );
    SW_EXPECT_NEAR( 0.75f, model.getCatalog().getAt( 0 )._listHitbox[0]._x, kTolerance );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_NEAR( 1.4f, model.getCatalog().getAt( 0 )._listHitbox[0]._width, kTolerance );
    SW_REQUIRE_TRUE( modelStack.redo() );
    SW_EXPECT_FALSE( model.setHitboxRectangle( 0, 0, float2{ 0.75f, 1.575f }, float2{ 1.7f, 0.85f } ) ); // 같은 사각형

    // 구간을 적지 않은 히트박스는 지속 구간이다. 적으면 그 구간이고, 끝은 시작 앞으로 가지 않는다.
    SW_EXPECT_EQUAL( 10, model.getCatalog().getAt( 0 )._listHitbox[0]._fromFrame );
    SW_REQUIRE_TRUE( model.setHitboxFrames( 0, 0, 11, 5 ) );
    SW_EXPECT_EQUAL( 11, model.getCatalog().getAt( 0 )._listHitbox[0]._fromFrame );
    SW_EXPECT_EQUAL( 11, model.getCatalog().getAt( 0 )._listHitbox[0]._toFrame );
    SW_REQUIRE_TRUE( model.setCancelFrames( 0, 0, 13, 20 ) );
    SW_EXPECT_EQUAL( 13, model.getCatalog().getAt( 0 )._listCancel[0]._fromFrame );
    SW_EXPECT_EQUAL( 20, model.getCatalog().getAt( 0 )._listCancel[0]._toFrame );
    SW_EXPECT_FALSE( model.setHitboxFrames( 1, 0, 1, 2 ) ); // 훅에는 히트박스가 없다
}

// 히트박스 · 기술을 더하고 뺀다. 새 기술의 id 는 겹치지 않고, 히트박스가 없는 기술의 첫 상자는 지속 구간에 켜진다.
SW_TEST_CASE( MoveEditModelTest, AddsAndRemovesHitboxesAndMoves )
{
    CommandStack  modelStack{ kTestLimit };
    MoveEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kMoveXML ) );

    SW_REQUIRE_TRUE( model.addHitbox( 1 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), model.getCatalog().getAt( 1 )._listHitbox.size() );
    SW_EXPECT_EQUAL( 15, model.getCatalog().getAt( 1 )._listHitbox[0]._fromFrame );
    SW_REQUIRE_TRUE( model.removeHitbox( 1, 0 ) );
    SW_EXPECT_TRUE( model.getCatalog().getAt( 1 )._listHitbox.empty() );

    const optional<uint32> added = model.addMove();
    SW_REQUIRE_TRUE( added.has_value() );
    SW_EXPECT_EQUAL( 2u, *added );
    SW_EXPECT_EQUAL( 3u, model.getMoveCount() );
    const optional<uint32> second = model.addMove();
    SW_REQUIRE_TRUE( second.has_value() );
    SW_EXPECT_FALSE( model.getCatalog().getAt( 2 )._id == model.getCatalog().getAt( 3 )._id );
    SW_REQUIRE_TRUE( model.removeMove( *second ) );
    SW_EXPECT_EQUAL( 3u, model.getMoveCount() );
}

SW_TEST_FILE_END()
