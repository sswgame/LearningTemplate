#include "pch.h"

#include "Core/File/FileSession.h"
#include "Core/File/FileUtil.h"

#include "Editor/Common/Commands/Scene/EditorAutosaveCommands.h"

#include "Framework/TestCaseRegistration.h"

// EditorAutosaveSessionTest — 자동 저장 세션 폴더의 디스크 규칙. 세션마다 폴더 하나라 다른 에디터가 begin · end 해도 살아 있는 세션의 사본은 남고,
// 주인 파일 세션이 끝난(OS 잠금이 풀린) 세션만 넘겨받아 지운다. 스크래치 폴더와 스크래치 파일 세션만 쓴다.

namespace
{
    struct EditorAutosaveSessionTestInternal
    {
        /** @brief 세션 폴더 안 씬 칸에 사본 파일 하나를 씁니다. 그 경로입니다. */
        static sw::AbsolutePath writeCopy( const sw::AbsolutePath& root, const sw::editor::EditorAutosaveSession& session )
        {
            const sw::AbsolutePath slotFolder = session.makeFolder( root ).join( "maps_test.scene.xml" );
            const sw::AbsolutePath copyPath   = slotFolder.join( "1.scene.xml" );
            SW_EXPECT_TRUE( sw::FileUtil::ensureFolderExists( slotFolder ).has_value() );
            SW_EXPECT_TRUE( sw::FileUtil::writeFile( copyPath, "<Scene/>" ).has_value() );
            return copyPath;
        }
    };
} // namespace

/**
 * @brief [EditorAutosaveSessionTest] 세션 A 가 사본을 쓴 뒤 세션 B 가 begin · end 해도 A 의 사본이 남는다
 * @details 잠금 · 사본 폴더가 모든 에디터에 하나면 둘째 에디터의 정상 종료가 첫 에디터의 사본을 지운다. A 의 파일 세션은 잠금을 쥐고 있다(살아 있다).
 */
SW_TEST_CASE( EditorAutosaveSessionTest, OtherSessionEndKeepsLiveSessionCopies )
{
    using Session                       = sw::editor::EditorAutosaveSession;
    using Internal                      = EditorAutosaveSessionTestInternal;
    const sw::AbsolutePath root         = sw::test::makeScratchPath( "Autosave" );
    const sw::AbsolutePath sessionsRoot = sw::test::makeScratchPath( "Sessions" );
    sw::FileSession        fileSessionA;
    sw::FileSession        fileSessionB;
    SW_REQUIRE_TRUE( fileSessionA.open( sessionsRoot ).has_value() );
    SW_REQUIRE_TRUE( fileSessionB.open( sessionsRoot ).has_value() );

    const Session                sessionA{ fileSessionA.getID() };
    sw::vector<sw::AbsolutePath> listRecoveredFolder;
    SW_REQUIRE_TRUE( sessionA.open( root, sessionsRoot, listRecoveredFolder ) );
    SW_EXPECT_TRUE( listRecoveredFolder.empty() );
    const sw::AbsolutePath copyA = Internal::writeCopy( root, sessionA );

    const Session sessionB{ fileSessionB.getID() };
    SW_REQUIRE_TRUE( sessionB.open( root, sessionsRoot, listRecoveredFolder ) );
    SW_EXPECT_TRUE( listRecoveredFolder.empty() ); // A 는 살아 있다 — 복구 후보가 아니다
    Session::removeOwned( root, sessionB._sessionID );

    SW_EXPECT_TRUE( sw::FileUtil::exists( copyA ) );
    SW_EXPECT_FALSE( sw::FileUtil::isFolder( sessionB.makeFolder( root ) ) );
}

/**
 * @brief [EditorAutosaveSessionTest] 주인 파일 세션이 끝난 세션만 넘겨받는다 — 주인 기록을 새 세션으로 고쳐 쓰고, 새 세션이 끝날 때 함께 지운다
 */
SW_TEST_CASE( EditorAutosaveSessionTest, EndedSessionIsRecoveredAndRemovedWithRecoveringSession )
{
    using Session                       = sw::editor::EditorAutosaveSession;
    using Internal                      = EditorAutosaveSessionTestInternal;
    const sw::AbsolutePath root         = sw::test::makeScratchPath( "Autosave" );
    const sw::AbsolutePath sessionsRoot = sw::test::makeScratchPath( "Sessions" );
    sw::FileSession        endedFileSession;
    SW_REQUIRE_TRUE( endedFileSession.open( sessionsRoot ).has_value() );

    const Session                endedSession{ endedFileSession.getID() };
    sw::vector<sw::AbsolutePath> listRecoveredFolder;
    SW_REQUIRE_TRUE( endedSession.open( root, sessionsRoot, listRecoveredFolder ) );
    const sw::AbsolutePath endedCopy = Internal::writeCopy( root, endedSession );
    endedFileSession.close(); // 주인 에디터가 끝났다(크래시면 커널이 잠금을 푸는 것과 같다)

    sw::FileSession recoveringFileSession;
    SW_REQUIRE_TRUE( recoveringFileSession.open( sessionsRoot ).has_value() );
    const Session recoveringSession{ recoveringFileSession.getID() };
    SW_REQUIRE_TRUE( recoveringSession.open( root, sessionsRoot, listRecoveredFolder ) );
    SW_REQUIRE_TRUE( listRecoveredFolder.size() == 1 );
    SW_EXPECT_TRUE( sw::PathText::isSameDiskPath( listRecoveredFolder[0].str(), endedSession.makeFolder( root ).str() ) );
    sw::string ownerID;
    SW_REQUIRE_TRUE( Session::readOwner( listRecoveredFolder[0], ownerID ) );
    SW_EXPECT_TRUE( ownerID == recoveringSession._sessionID );
    SW_EXPECT_TRUE( sw::FileUtil::exists( endedCopy ) ); // 넘겨받기는 사본을 지우지 않는다 — 복구 후보다

    Session::removeOwned( root, recoveringSession._sessionID );
    SW_EXPECT_FALSE( sw::FileUtil::exists( endedCopy ) );
}

/**
 * @brief [EditorAutosaveSessionTest] 폐기가 지울 수 있는 곳은 세션 폴더 안쪽뿐이다 — 뿌리 · 세션 폴더 통째 · 뿌리 밖 · `..` 로 빠지는 경로는 거절한다
 */
SW_TEST_CASE( EditorAutosaveSessionTest, DiscardTargetMustBeInsideSessionFolder )
{
    using Commands              = sw::editor::EditorAutosaveCommands;
    const sw::AbsolutePath root = sw::test::makeScratchPath( "autosave" );
    const sw::AbsolutePath slot = root.join( "123-456" ).join( "maps_test.scene.xml" );
    SW_EXPECT_TRUE( Commands::isInsideSessionFolder( root, slot ) );
    SW_EXPECT_TRUE( Commands::isInsideSessionFolder( root, slot.join( "1.scene.xml" ) ) );
    SW_EXPECT_FALSE( Commands::isInsideSessionFolder( root, root ) );
    SW_EXPECT_FALSE( Commands::isInsideSessionFolder( root, root.join( "123-456" ) ) );
    SW_EXPECT_FALSE( Commands::isInsideSessionFolder( root, root.getParent() ) );
    SW_EXPECT_FALSE( Commands::isInsideSessionFolder( root, root.getParent().join( "other" ).join( "slot" ) ) );
}
