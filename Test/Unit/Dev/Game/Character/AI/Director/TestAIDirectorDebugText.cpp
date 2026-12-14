// AIDirectorDebugTextTest — AI 감독 설명 글: 초기화 전 한 줄, 단계 · 나가는 길의 막은 절 · 항목의 +/-, 최근 사건 줄(nogpu).
#include "pch.h"

#include "Core/String/StringBuilder.h"

#include "Dev/Game/Character/AI/Director/AIDirectorDebugText.h"

#include "Game/Framework/Runtime/Character/AI/Director/AIDirector.h"
#include "Game/Framework/Runtime/Character/AI/Director/AIDirectorProfile.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAIDirectorDebugText )

using namespace sw;

namespace
{
    struct AIDirectorDebugTextTestUtil
    {
        /** @brief 단계 A(1000 초 뒤 B 로) · B 와 풀 @p poolXML 하나를 담은 프로필 글입니다. */
        static string makePoolProfile( string_view poolXML )
        {
            StringBuilder<constant::buffer::kMax1024> text;
            text.appendFormat( "<AIDirector startPhase=\"A\"><Phase id=\"A\"><Exit to=\"B\" minTime=\"1000\"/></Phase><Phase id=\"B\"/>%#</AIDirector>", poolXML );
            return string( text.view() );
        }
    };
} // namespace

SW_TEST_CASE( AIDirectorDebugTextTest, NoProfileSaysNotInitialized )
{
    AIDirector director;
    string     text;
    AIDirectorDebugText::describe( director, text );
    SW_EXPECT_TRUE( text.find( "not initialized" ) != string::npos );
}

SW_TEST_CASE( AIDirectorDebugTextTest, DescribeNamesThePhaseBlockedExitAndEncounters )
{
    const string      xml = AIDirectorDebugTextTestUtil::makePoolProfile( R"(<Pool id="p" trigger="Budget" maxBudget="1" pacing="A">
    <Encounter id="free"/>
    <Encounter id="weightless" weight="0"/>
  </Pool>)" );
    AIDirectorProfile profile;
    SW_REQUIRE_TRUE( profile.loadFromDetachedText( xml, "DirectorTest" ) );
    AIDirector director;
    director.initialize( &profile, nullptr, 1 );

    string text;
    AIDirectorDebugText::describe( director, text );
    SW_EXPECT_TRUE( text.find( "phase 'A'" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "[minTime 1000.00]" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "- weightless" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "+ free" ) != string::npos );
}

SW_TEST_CASE( AIDirectorDebugTextTest, TraceListsThePhaseChangeAndThePick )
{
    const string      xml = AIDirectorDebugTextTestUtil::makePoolProfile( R"(<Pool id="horde" trigger="PhaseEnter" phase="B" picks="1"><Encounter id="swarm"/></Pool>)" );
    AIDirectorProfile profile;
    SW_REQUIRE_TRUE( profile.loadFromDetachedText( xml, "DirectorTest" ) );
    AIDirector director;
    director.initialize( &profile, nullptr, 1 );
    SW_REQUIRE_TRUE( director.forcePhase( hashed_string( "B" ) ) );

    string text;
    AIDirectorDebugText::describeTrace( director, text );
    SW_EXPECT_TRUE( text.find( "PhaseChanged 'B' from 'A'" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "Encounter 'swarm' from 'horde'" ) != string::npos );
}

SW_TEST_FILE_END()
