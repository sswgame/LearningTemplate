#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Common/Workspace/Undo/CommandStack.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/AI/Model/SpawnTableEditModel.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSpawnTableEditModel )

// SpawnTableEditModelTest — 스폰 표 편집 모델: 항목의 시작 시각과 예산 곡선 키 옮기기, 예산이 쌓이는 빠르기, 시간축의 끝, 곡선 없는 간격 방식 표.
// 고친 원문을 런타임 로더(`SpawnTable`)로 다시 읽어 같은 값인지 본다(데이터 왕복). 원문의 주석은 남는다.

using namespace sw;
using namespace sw::editor;

namespace
{
    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 }; ///< 테스트마다 새로 만드는 되돌리기 스택의 한도

    /** @brief 곡선의 키는 일부러 시각 순이 아니다. */
    constexpr const utf8* kSpawnXML = "<SpawnTable budgetPerMinute=\"6\" maxBudget=\"12\">\n"
                                      "  <!-- 늦게 나온다 -->\n"
                                      "  <Entry id=\"grunt\" cost=\"1\"/>\n"
                                      "  <Entry id=\"brute\" cost=\"3\" minTime=\"40\"/>\n"
                                      "  <Curve>\n"
                                      "    <Key time=\"80\" value=\"2\"/>\n"
                                      "    <Key time=\"0\" value=\"1\"/>\n"
                                      "  </Curve>\n"
                                      "</SpawnTable>\n";

    constexpr float32 kTolerance = MathUtil::kLooseEpsilon;
    constexpr uint32  kGrunt     = 0;
    constexpr uint32  kBrute     = 1;
} // namespace

// 시작 시각은 0 앞으로 가지 않고, 옮기기 한 번이 되돌리기 한 단계이며, 고친 글을 런타임 로더가 같은 값으로 읽는다.
SW_TEST_CASE( SpawnTableEditModelTest, EntryStartMovesAndRoundTrips )
{
    CommandStack        modelStack{ kTestLimit };
    SpawnTableEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kSpawnXML ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), model.getEntryElements().size() );
    SW_EXPECT_NEAR( 100.0f, model.computeViewEnd(), kTolerance ); // 가장 늦은 키 80 초의 1.25 배

    SW_REQUIRE_TRUE( model.moveEntryStart( kBrute, 25.04f ) );
    SW_EXPECT_NEAR( 65.0f, model.getTable().getEntries()[kBrute]._minTime.toSecondsFloat32(), kTolerance ); // 1/10 초 단위
    SW_EXPECT_TRUE( model.getDocument().getText().find( "minTime=\"65\"" ) != string::npos );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<!-- 늦게 나온다 -->" ) != string::npos );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( string( kSpawnXML ), model.getDocument().getText() );
    SW_REQUIRE_TRUE( modelStack.redo() );

    SpawnTable reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( model.getDocument().getText(), "SpawnTableEditModelTest" ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), reloaded.getEntries().size() );
    SW_EXPECT_NEAR( 65.0f, reloaded.getEntries()[kBrute]._minTime.toSecondsFloat32(), kTolerance );

    SW_REQUIRE_TRUE( model.moveEntryStart( kBrute, -1000.0f ) );
    SW_EXPECT_NEAR( 0.0f, model.getTable().getEntries()[kBrute]._minTime.toSecondsFloat32(), kTolerance );
    SW_EXPECT_FALSE( model.moveEntryStart( kGrunt, -5.0f ) ); // 이미 0 초다
    SW_EXPECT_FALSE( model.moveEntryStart( 9, 5.0f ) );       // 없는 항목
}

// 키 번호는 시각 순이라 문서 순서가 달라도 고른 키의 원소가 바뀐다. 예산이 쌓이는 빠르기는 분당 예산에 곡선 배율을 곱한 값이다.
SW_TEST_CASE( SpawnTableEditModelTest, CurveKeysMoveInTimeOrder )
{
    CommandStack        modelStack{ kTestLimit };
    SpawnTableEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kSpawnXML ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), model.getKeyElements().size() );
    SW_EXPECT_NEAR( 6.0f, model.computeBudgetRate( 0.0f ), kTolerance );
    SW_EXPECT_NEAR( 9.0f, model.computeBudgetRate( 40.0f ), kTolerance ); // 배율 1 → 2 의 가운데
    SW_EXPECT_NEAR( 12.0f, model.computeBudgetRate( 90.0f ), kTolerance );

    SW_REQUIRE_TRUE( model.moveCurveKey( 1, -40.0f ) );
    SW_EXPECT_NEAR( 40.0f, model.getTable().getCurve()._listKey[1]._time, kTolerance );
    SW_EXPECT_NEAR( 2.0f, model.getTable().getCurve()._listKey[1]._value, kTolerance );
    SW_EXPECT_NEAR( 12.0f, model.computeBudgetRate( 40.0f ), kTolerance );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "time=\"40\" value=\"2\"" ) != string::npos );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_NEAR( 80.0f, model.getTable().getCurve()._listKey[1]._time, kTolerance );
    SW_EXPECT_FALSE( model.moveCurveKey( 0, -1.0f ) ); // 0 앞으로는 가지 않는다
    SW_EXPECT_FALSE( model.moveCurveKey( 2, 1.0f ) );  // 없는 키
}

// 간격 방식 표는 곡선이 없어도 열리고 루트 칸을 그대로 든다.
SW_TEST_CASE( SpawnTableEditModelTest, IntervalTablesHaveNoCurve )
{
    CommandStack        modelStack{ kTestLimit };
    SpawnTableEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( "<SpawnTable pacing=\"Interval\" minInterval=\"4\" maxInterval=\"8\" maxAlive=\"2\"><Entry id=\"spring\"/></SpawnTable>" ) );
    SW_EXPECT_EQUAL( size_t( 1 ), model.getEntryElements().size() );
    SW_EXPECT_TRUE( model.getKeyElements().empty() );
    const SpawnTableRootParams params = model.makeRootParams();
    SW_EXPECT_TRUE( params._pacing == SpawnPacing::Interval );
    SW_EXPECT_NEAR( 4.0f, params._minInterval.toSecondsFloat32(), kTolerance );
    SW_EXPECT_NEAR( 8.0f, params._maxInterval.toSecondsFloat32(), kTolerance );
    SW_EXPECT_EQUAL( 2, params._maxAlive );
    SW_EXPECT_TRUE( model.computeViewEnd() > 0.0f );
}

SW_TEST_FILE_END()
