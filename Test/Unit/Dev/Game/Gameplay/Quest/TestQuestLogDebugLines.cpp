// QuestLogDebugLinesTest — 퀘스트 디버거 줄: 진행 중 단계 · 목표 달성도, 받지 않은 퀘스트의 잠금 사유, 끝난 퀘스트, 줄 상한(nogpu).
#include "pch.h"

#include "Dev/Engine/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Game/Gameplay/Quest/QuestLogDebugLines.h"

#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Object/GameObject/SceneIterationTestAccess.h"

SW_TEST_FILE_BEGIN( TestQuestLogDebugLines )

using namespace sw;

namespace
{
    constexpr const utf8* kQuestXML = R"(<QuestCatalog>
  <Quest id="intro"><Stage id="talk" next="end"><Objective kind="Talk" target="elder"/></Stage><Stage id="end" complete="true"><Reward xp="10"/></Stage></Quest>
  <Quest id="wolves" level="2" requires="intro">
    <Stage id="hunt" next="report">
      <Objective kind="Kill" target="wolf" count="2"/>
      <Objective kind="Collect" target="pelt" count="3" optional="true"/>
    </Stage>
    <Stage id="report" complete="true"/>
  </Quest>
</QuestCatalog>)";

    struct QuestLogDebugLinesTest
    {
        QuestCatalog _catalog;
        QuestLog     _log;

        QuestLogDebugLinesTest()
            : _catalog{}
            , _log{}
        {
            SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( kQuestXML, "QuestLogDebugLinesTest" ) );
            _log.initialize( _catalog );
        }

        static string findLine( const DebugHUDSectionWriter& writer, string_view label )
        {
            for ( uint32 index = 0; index < writer.getLineCount(); ++index )
            {
                if ( writer.getLineAt( index )._label == label )
                    return writer.getLineAt( index )._value;
            }
            return "(missing)";
        }
    };
} // namespace

/** @brief [QuestLogDebugLinesTest] 받지 않은 퀘스트는 잠금 사유(빠진 선행 퀘스트 이름)를, 진행 중이면 단계와 목표 달성도(필수 · 선택)를, 끝난 퀘스트는 횟수를 적고 줄 상한에서 끊는다 */
SW_TEST_CASE_F( QuestLogDebugLinesTest, ExplainProgressAndLocks )
{
    DebugHUDSectionWriter before{ SceneIterationTestAccess::getKey() };
    QuestLogDebugLines::write( before, _log, 99, 64 );
    SW_EXPECT_EQUAL( string( "locked: RequirementMissing (intro)" ), findLine( before, "wolves" ) );
    SW_EXPECT_EQUAL( string( "available" ), findLine( before, "intro" ) );

    SW_REQUIRE_TRUE( _log.start( "intro", 1 ) == QuestStartResult::Ok );
    (void)_log.notify( "Talk", "elder" );
    SW_REQUIRE_TRUE( _log.start( "wolves", 2 ) == QuestStartResult::Ok );
    (void)_log.notify( "Kill", "wolf" );
    DebugHUDSectionWriter during{ SceneIterationTestAccess::getKey() };
    QuestLogDebugLines::write( during, _log, 99, 64 );
    SW_EXPECT_EQUAL( string( "Completed x1" ), findLine( during, "intro" ) );
    SW_EXPECT_EQUAL( string( "Active stage hunt t=0s" ), findLine( during, "wolves" ) );
    SW_EXPECT_EQUAL( string( "1/2" ), findLine( during, "  Kill wolf" ) );
    SW_EXPECT_EQUAL( string( "0/3 optional" ), findLine( during, "  Collect pelt" ) );

    DebugHUDSectionWriter capped{ SceneIterationTestAccess::getKey() };
    QuestLogDebugLines::write( capped, _log, 99, 2 );
    SW_EXPECT_EQUAL( uint32( 3 ), capped.getLineCount() ); // 두 줄 + "… N more"
    SW_EXPECT_EQUAL( string( "..." ), capped.getLineAt( 2 )._label );
}

SW_TEST_FILE_END()
