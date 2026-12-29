#include "pch.h"

#include "Core/File/FileSession.h"
#include "Core/File/FileUtil.h"
#include "Core/File/FileWriteTarget.h"

#include "Editor/Base/Commands/Scene/EditorAutosaveCommands.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/File/FileSessionTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEditorAutosaveSession )
using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorAutosaveCommandsTestAccess @brief `EditorAutosaveCommands` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorAutosaveCommandsTestAccess
    {
        static constexpr const utf8* kIsInsideSessionFolder = "isInsideSessionFolder";

        static bool isInsideSessionFolder( const AbsolutePath& autosaveRoot, const FileWriteTarget& target ) { return test::ReflectedMethod<bool( const AbsolutePath&, const FileWriteTarget& )>::callStatic<EditorAutosaveCommands>( kIsInsideSessionFolder, autosaveRoot, target ); }
    };

    /** @struct EditorAutosaveSessionTestAccess @brief `EditorAutosaveSession` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorAutosaveSessionTestAccess
    {
        static constexpr const utf8* kReadOwner = "readOwner";

        static bool readOwner( const AbsolutePath& sessionFolder, string& outSessionID ) { return test::ReflectedMethod<bool( const AbsolutePath&, string& )>::callStatic<EditorAutosaveSession>( kReadOwner, sessionFolder, outSessionID ); }
    };
} // namespace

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
    const sw::AbsolutePath root         = sw::test::TestRunner::makeScratchPath( "Autosave" );
    const sw::AbsolutePath sessionsRoot = sw::test::TestRunner::makeScratchPath( "Sessions" );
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
    sessionB.removeOwned( root, sessionsRoot );

    SW_EXPECT_TRUE( sw::FileUtil::exists( copyA ) );
    SW_EXPECT_FALSE( sw::FileUtil::isFolder( sessionB.makeFolder( root ) ) );
}

/**
 * @brief [EditorAutosaveSessionTest] 열기를 끝내지 못한 세션은 종료 때 넘겨받은 폴더를 지우지 않는다
 * @details 열기가 끝난 세션의 폴더를 넘겨받아 주인을 고친 뒤 지면 복구 후보를 보이지 못한다. 그 폴더를 종료가 지우면 사용자가 보지 못한 사본이 사라진다.
 */
SW_TEST_CASE( EditorAutosaveSessionTest, UnopenedSessionKeepsAdoptedFolders )
{
    SW_EXPECT_LOG( "EditorAutosaveSession.KeptUnopened" );
    using Session                       = sw::editor::EditorAutosaveSession;
    const sw::AbsolutePath root         = sw::test::TestRunner::makeScratchPath( "Autosave" );
    const sw::AbsolutePath sessionsRoot = sw::test::TestRunner::makeScratchPath( "Sessions" );
    sw::FileSession        fileSession;
    SW_REQUIRE_TRUE( fileSession.open( sessionsRoot ).has_value() );
    const Session session{ fileSession.getID() };

    // 넘겨받아 주인을 이 세션으로 고친 폴더(열기는 그 뒤에 졌다 — 자기 폴더의 주인 기록이 없다)
    const sw::AbsolutePath recovered = root.join( "recovered" );
    const sw::AbsolutePath copy      = recovered.join( "maps_test.scene.xml" ).join( "1.scene.xml" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( copy.getParent() ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( copy, "<Scene/>" ).has_value() );
    sw::string ownerText = "session=";
    ownerText.append( fileSession.getID() ).append( 1, '\n' );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( recovered.join( Session::kOwnerFileName ), ownerText ).has_value() );

    session.removeOwned( root, sessionsRoot );
    SW_EXPECT_TRUE( sw::FileUtil::exists( copy ) );
}

/**
 * @brief [EditorAutosaveSessionTest] 주인 파일 세션이 끝난 세션만 넘겨받는다 — 주인 기록을 새 세션으로 고쳐 쓰고, 새 세션이 끝날 때 함께 지운다
 */
SW_TEST_CASE( EditorAutosaveSessionTest, EndedSessionIsRecoveredAndRemovedWithRecoveringSession )
{
    using Session                       = sw::editor::EditorAutosaveSession;
    using Internal                      = EditorAutosaveSessionTestInternal;
    const sw::AbsolutePath root         = sw::test::TestRunner::makeScratchPath( "Autosave" );
    const sw::AbsolutePath sessionsRoot = sw::test::TestRunner::makeScratchPath( "Sessions" );
    sw::FileSession        endedFileSession;
    SW_REQUIRE_TRUE( endedFileSession.open( sessionsRoot ).has_value() );

    const Session                endedSession{ endedFileSession.getID() };
    sw::vector<sw::AbsolutePath> listRecoveredFolder;
    SW_REQUIRE_TRUE( endedSession.open( root, sessionsRoot, listRecoveredFolder ) );
    const sw::AbsolutePath endedCopy = Internal::writeCopy( root, endedSession );
    sw::FileSessionTestAccess::close( endedFileSession ); // 주인 에디터가 끝났다(크래시면 커널이 잠금을 푸는 것과 같다)

    sw::FileSession recoveringFileSession;
    SW_REQUIRE_TRUE( recoveringFileSession.open( sessionsRoot ).has_value() );
    const Session recoveringSession{ recoveringFileSession.getID() };
    SW_REQUIRE_TRUE( recoveringSession.open( root, sessionsRoot, listRecoveredFolder ) );
    SW_REQUIRE_TRUE( listRecoveredFolder.size() == 1 );
    SW_EXPECT_TRUE( sw::PathUtil::isSameDiskPath( listRecoveredFolder[0].str(), endedSession.makeFolder( root ).str() ) );
    sw::string ownerID;
    SW_REQUIRE_TRUE( EditorAutosaveSessionTestAccess::readOwner( listRecoveredFolder[0], ownerID ) );
    SW_EXPECT_TRUE( ownerID == recoveringSession._sessionID );
    SW_EXPECT_TRUE( sw::FileUtil::exists( endedCopy ) ); // 넘겨받기는 사본을 지우지 않는다 — 복구 후보다
    SW_EXPECT_FALSE( sw::FileUtil::isFolder( sessionsRoot.join( endedSession._sessionID ) ) ); // 넘겨줄 기록이 없어진 끝난 파일 세션은 거뒀다

    recoveringSession.removeOwned( root, sessionsRoot );
    SW_EXPECT_FALSE( sw::FileUtil::exists( endedCopy ) );
}

/**
 * @brief [EditorAutosaveSessionTest] 동시에 기동한 두 에디터 가운데 끝난 세션의 잠금을 잡은 쪽만 넘겨받는다
 * @details 회수자 하나가 끝난 세션의 잠금을 쥔 동안(넘겨받는 중) 다른 에디터가 열면 그 세션을 잡지 못해 넘겨받지 않는다. 쥔 쪽이 놓은 뒤 연 에디터 A 가 넘겨받고,
 *          그 뒤 연 에디터 B 는 주인이 A(살아 있다)라 넘겨받지 않는다. 잠금 없이 "끝났는가" 를 묻고 넘겨받으면 둘이 같은 사본을 함께 넘겨받는다.
 */
SW_TEST_CASE( EditorAutosaveSessionTest, OnlyTheEditorHoldingTheEndedSessionTakesItOver )
{
    using Session                       = sw::editor::EditorAutosaveSession;
    using Internal                      = EditorAutosaveSessionTestInternal;
    const sw::AbsolutePath root         = sw::test::TestRunner::makeScratchPath( "Autosave" );
    const sw::AbsolutePath sessionsRoot = sw::test::TestRunner::makeScratchPath( "Sessions" );
    sw::FileSession        endedFileSession;
    SW_REQUIRE_TRUE( endedFileSession.open( sessionsRoot ).has_value() );
    const Session                endedSession{ endedFileSession.getID() };
    sw::vector<sw::AbsolutePath> listRecoveredFolder;
    SW_REQUIRE_TRUE( endedSession.open( root, sessionsRoot, listRecoveredFolder ) );
    (void)Internal::writeCopy( root, endedSession );
    sw::FileSessionTestAccess::close( endedFileSession );

    sw::FileSession editorA;
    sw::FileSession editorB;
    SW_REQUIRE_TRUE( editorA.open( sessionsRoot ).has_value() );
    SW_REQUIRE_TRUE( editorB.open( sessionsRoot ).has_value() );
    const Session sessionA{ editorA.getID() };
    const Session sessionB{ editorB.getID() };
    uint32        holdCount = 0;
    sw::FileSession::recoverAbandoned( sessionsRoot, [&]( const sw::AbsolutePath& /*endedSessionFolder*/ )
    {
        ++holdCount; // 이 회수자가 끝난 세션을 쥔 동안 B 가 연다
        sw::vector<sw::AbsolutePath> listHeldOut;
        SW_EXPECT_TRUE( sessionB.open( root, sessionsRoot, listHeldOut ) );
        SW_EXPECT_TRUE( listHeldOut.empty() );
    } );
    SW_REQUIRE_EQUAL( 1u, holdCount );

    SW_REQUIRE_TRUE( sessionA.open( root, sessionsRoot, listRecoveredFolder ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, listRecoveredFolder.size() );
    SW_REQUIRE_TRUE( sessionB.open( root, sessionsRoot, listRecoveredFolder ) );
    SW_EXPECT_TRUE( listRecoveredFolder.empty() ); // 주인이 A 다
    sw::string ownerID;
    SW_REQUIRE_TRUE( EditorAutosaveSessionTestAccess::readOwner( endedSession.makeFolder( root ), ownerID ) );
    SW_EXPECT_TRUE( ownerID == sessionA._sessionID );
}

/**
 * @brief [EditorAutosaveSessionTest] 끝난 세션의 기록에 적힌 폴더는 주인 기록이 없어도(열다 · 지우다 끊겼다) 넘겨받는다
 * @details 넘겨받지 않고 끝난 기록을 지우면 그 폴더를 가리키는 기록이 사라져 아무도 거두지 않는다. 사본이 들었으면 복구 후보에서도 빠진다.
 */
SW_TEST_CASE( EditorAutosaveSessionTest, EndedFolderWithoutOwnerRecordIsRecovered )
{
    using Session                       = sw::editor::EditorAutosaveSession;
    using Internal                      = EditorAutosaveSessionTestInternal;
    const sw::AbsolutePath root         = sw::test::TestRunner::makeScratchPath( "Autosave" );
    const sw::AbsolutePath sessionsRoot = sw::test::TestRunner::makeScratchPath( "Sessions" );
    sw::FileSession        endedFileSession;
    SW_REQUIRE_TRUE( endedFileSession.open( sessionsRoot ).has_value() );
    const Session                endedSession{ endedFileSession.getID() };
    sw::vector<sw::AbsolutePath> listRecoveredFolder;
    SW_REQUIRE_TRUE( endedSession.open( root, sessionsRoot, listRecoveredFolder ) );
    const sw::AbsolutePath endedCopy = Internal::writeCopy( root, endedSession );
    SW_REQUIRE_TRUE( sw::FileUtil::removeFile( endedSession.makeFolder( root ).join( Session::kOwnerFileName ) ).has_value() );
    sw::FileSessionTestAccess::close( endedFileSession );

    sw::FileSession recoveringFileSession;
    SW_REQUIRE_TRUE( recoveringFileSession.open( sessionsRoot ).has_value() );
    const Session recoveringSession{ recoveringFileSession.getID() };
    SW_REQUIRE_TRUE( recoveringSession.open( root, sessionsRoot, listRecoveredFolder ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listRecoveredFolder.size() );
    sw::string ownerID;
    SW_REQUIRE_TRUE( EditorAutosaveSessionTestAccess::readOwner( endedSession.makeFolder( root ), ownerID ) );
    SW_EXPECT_TRUE( ownerID == recoveringSession._sessionID );

    recoveringSession.removeOwned( root, sessionsRoot );
    SW_EXPECT_FALSE( sw::FileUtil::exists( endedCopy ) );
}

/**
 * @brief [EditorAutosaveSessionTest] 끝난 세션의 기록에 남은 옛 줄이 살아 있는 세션의 폴더를 가리켜도 넘겨받지 않는다
 * @details 넘겨받은 뒤 끝난 기록을 지우지 못하면 그 줄이 남는다. 다음 회수가 주인 기록을 보지 않고 넘겨받으면 살아 있는 에디터의 사본을 빼앗아 그 에디터가 끝날 때 지운다.
 */
SW_TEST_CASE( EditorAutosaveSessionTest, StaleEndedRecordDoesNotTakeOverLiveSessionFolder )
{
    using Session                       = sw::editor::EditorAutosaveSession;
    using Internal                      = EditorAutosaveSessionTestInternal;
    const sw::AbsolutePath root         = sw::test::TestRunner::makeScratchPath( "Autosave" );
    const sw::AbsolutePath sessionsRoot = sw::test::TestRunner::makeScratchPath( "Sessions" );
    sw::FileSession        liveFileSession;
    sw::FileSession        endedFileSession;
    SW_REQUIRE_TRUE( liveFileSession.open( sessionsRoot ).has_value() );
    SW_REQUIRE_TRUE( endedFileSession.open( sessionsRoot ).has_value() );
    const Session                liveSession{ liveFileSession.getID() };
    sw::vector<sw::AbsolutePath> listRecoveredFolder;
    SW_REQUIRE_TRUE( liveSession.open( root, sessionsRoot, listRecoveredFolder ) );
    const sw::AbsolutePath liveCopy = Internal::writeCopy( root, liveSession );
    // 끝난 세션의 기록에 살아 있는 세션의 폴더가 남았다
    const sw::AbsolutePath endedRecord = endedFileSession.getFolder().join( Session::kRecordFileName );
    sw::string             recordText{ liveSession.makeFolder( root ).str() };
    recordText.append( 1, '\n' );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( endedRecord, recordText ).has_value() );
    sw::FileSessionTestAccess::close( endedFileSession );

    sw::FileSession recoveringFileSession;
    SW_REQUIRE_TRUE( recoveringFileSession.open( sessionsRoot ).has_value() );
    const Session recoveringSession{ recoveringFileSession.getID() };
    SW_REQUIRE_TRUE( recoveringSession.open( root, sessionsRoot, listRecoveredFolder ) );
    SW_EXPECT_TRUE( listRecoveredFolder.empty() );
    sw::string ownerID;
    SW_REQUIRE_TRUE( EditorAutosaveSessionTestAccess::readOwner( liveSession.makeFolder( root ), ownerID ) );
    SW_EXPECT_TRUE( ownerID == liveSession._sessionID );
    SW_EXPECT_FALSE( sw::FileUtil::exists( endedRecord ) ); // 넘겨줄 것이 없는 기록은 지웠다

    recoveringSession.removeOwned( root, sessionsRoot );
    SW_EXPECT_TRUE( sw::FileUtil::exists( liveCopy ) );
}

/**
 * @brief [EditorAutosaveSessionTest] 폐기가 지울 수 있는 곳은 세션 폴더 안쪽뿐이다 — 뿌리 · 세션 폴더 통째 · 뿌리 밖 · `..` 로 빠지는 경로는 거절한다
 */
SW_TEST_CASE( EditorAutosaveSessionTest, DiscardTargetMustBeInsideSessionFolder )
{
    const sw::AbsolutePath root     = sw::test::TestRunner::makeScratchPath( "autosave" );
    const sw::AbsolutePath slot     = root.join( "123-456" ).join( "maps_test.scene.xml" );
    const auto             isInside = [&root]( const sw::AbsolutePath& path )
    {
        const sw::expected<sw::FileWriteTarget> target = sw::FileWriteTarget::open( path );
        return target.has_value() && EditorAutosaveCommandsTestAccess::isInsideSessionFolder( root, *target );
    };
    SW_EXPECT_TRUE( isInside( slot ) );
    SW_EXPECT_TRUE( isInside( slot.join( "1.scene.xml" ) ) );
    SW_EXPECT_FALSE( isInside( root ) );
    SW_EXPECT_FALSE( isInside( root.join( "123-456" ) ) );
    SW_EXPECT_FALSE( isInside( root.getParent() ) );
    SW_EXPECT_FALSE( isInside( root.getParent().join( "other" ).join( "slot" ) ) );
}

SW_TEST_FILE_END()
