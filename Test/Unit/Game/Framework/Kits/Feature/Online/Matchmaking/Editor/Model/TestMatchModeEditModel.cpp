#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Common/Workspace/Undo/CommandStack.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Editor/Model/MatchModeEditModel.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMatchModeEditModel )

// MatchModeEditModelTest — 매칭 규칙 편집 모델: 겹치지 않는 새 모드, 기다린 초마다의 실력 범위, 매칭 규칙이 거절하는 편집.
// 고친 원문을 서버가 읽는 카탈로그(`MatchModeCatalog`)로 다시 읽어 같은 값인지 본다. 원문의 주석은 남는다.

using namespace sw;
using namespace sw::editor;

namespace
{
    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 }; ///< 테스트마다 새로 만드는 되돌리기 스택의 한도

    constexpr const utf8* kModeXML = "<MatchModeCatalog>\n"
                                     "  <!-- 일대일 -->\n"
                                     "  <Mode id=\"mode\" teamCount=\"2\" teamSize=\"1\" maxWait=\"4000\" matchTimeLimit=\"600000\" baseRatingWindow=\"100\" ratingWindowPerSecond=\"50\" maxRatingWindow=\"220\"/>\n"
                                     "</MatchModeCatalog>\n";

    constexpr float32 kTolerance = MathUtil::kCoarseEpsilon;
} // namespace

// 새 모드는 겹치지 않는 id 와 앞 모드의 경기 시한으로 끝에 서고, 서버가 읽는 카탈로그가 그대로 읽는다. 되돌리면 원문이 그대로 돌아온다.
SW_TEST_CASE( MatchModeEditModelTest, AddedModeIsReadableByTheServer )
{
    CommandStack       modelStack{ kTestLimit };
    MatchModeEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kModeXML ) );

    SW_REQUIRE_TRUE( model.addMode() );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<!-- 일대일 -->" ) != string::npos );
    MatchModeCatalog reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( model.getDocument().getText(), "MatchModeEditModelTest" ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), reloaded.getModes().size() );
    SW_EXPECT_EQUAL( string( "mode_2" ), reloaded.getModes()[1]._modeID );
    SW_EXPECT_EQUAL( int64( 600000 ), reloaded.getModes()[1]._matchTimeLimit.toMilliseconds() );

    SW_REQUIRE_TRUE( model.removeMode( 0 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), model.getModeElements().size() );
    SW_EXPECT_EQUAL( string( "mode_2" ), model.getCatalog().getModes()[0]._modeID );
    SW_EXPECT_FALSE( model.removeMode( 9 ) );

    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( string( kModeXML ), model.getDocument().getText() );
}

// 실력 범위의 표본은 0 초부터 가장 오래 기다리는 초까지 하나씩이고, 초마다 넓어지다 상한에서 멈춘다. 없는 모드는 표본이 없다.
SW_TEST_CASE( MatchModeEditModelTest, RatingWindowsWidenEverySecondUpToTheCap )
{
    CommandStack       modelStack{ kTestLimit };
    MatchModeEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kModeXML ) );

    vector<float32> listWindow;
    model.collectRatingWindows( 0, listWindow );
    SW_REQUIRE_EQUAL( size_t( 5 ), listWindow.size() );
    SW_EXPECT_NEAR( 100.0f, listWindow[0], kTolerance );
    SW_EXPECT_NEAR( 200.0f, listWindow[2], kTolerance );
    SW_EXPECT_NEAR( 220.0f, listWindow[3], kTolerance );
    SW_EXPECT_NEAR( 220.0f, listWindow[4], kTolerance );
    model.collectRatingWindows( 9, listWindow );
    SW_EXPECT_TRUE( listWindow.empty() );
}

// 정원보다 큰 시작 인원과 모드 안 필수 칸을 비우는 편집은 매칭 규칙이 거절한다. 문서와 행은 그대로고 까닭이 남는다.
SW_TEST_CASE( MatchModeEditModelTest, MatchRulesRefuseTheEdit )
{
    CommandStack       modelStack{ kTestLimit };
    MatchModeEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kModeXML ) );

    SW_EXPECT_LOG( "MatchModeCatalog.ModeBreaksRule" ); // 틀린 후보를 로더가 읽어 보며 내는 오류가 이 테스트가 보려는 판정이다
    const int32     element = model.getModeElements()[0];
    CatalogFieldRow field{};
    field._name = "minStartMemberCount";
    SW_EXPECT_FALSE( model.commitField( element, field, "3" ) );
    SW_EXPECT_FALSE( model.getDocument().getError().empty() );
    field._name = "matchTimeLimit";
    SW_EXPECT_FALSE( model.commitField( element, field, "" ) );
    SW_EXPECT_EQUAL( string( kModeXML ), model.getDocument().getText() );
    SW_EXPECT_EQUAL( size_t( 1 ), model.getModeElements().size() );

    field._name = "minStartMemberCount";
    SW_REQUIRE_TRUE( model.commitField( element, field, "2" ) ); // 정원과 같으면 받는다
    SW_EXPECT_EQUAL( 2, model.getCatalog().getModes()[0]._minStartMemberCount );
}

// 조건(`_when`)이 원소를 뺀 문서는 원문의 원소 수와 런타임 값의 수가 달라 번호로 짝지을 수 없다. 행을 모두 비우고 편집을 거절하며 까닭을 남긴다.
SW_TEST_CASE( MatchModeEditModelTest, ConditionRemovedModeEmptiesTheRows )
{
    constexpr const utf8* kConditionalXML = "<MatchModeCatalog>"
                                            "<Mode id=\"gone\" matchTimeLimit=\"600000\"><_when _if=\"!platform.android\" _op=\"Remove\"/></Mode>"
                                            "<Mode id=\"kept\" matchTimeLimit=\"600000\"/>"
                                            "</MatchModeCatalog>";
    CommandStack       modelStack{ kTestLimit };
    MatchModeEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kConditionalXML ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), model.getCatalog().getModes().size() );
    SW_EXPECT_TRUE( model.hasRowMismatch() );
    SW_EXPECT_TRUE( model.getModeElements().empty() );
    SW_EXPECT_FALSE( model.addMode() );
    SW_EXPECT_FALSE( model.getDocument().getError().empty() );
    SW_EXPECT_EQUAL( string( kConditionalXML ), model.getDocument().getText() );
}

SW_TEST_FILE_END()
