#include "pch.h"

#include "Core/File/FileSession.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/File/FileSessionTestAccess.h"

SW_TEST_FILE_BEGIN( TestFileSession )

// FileSessionTest — 프로세스 파일 세션: 주인이 살았는지는 세션의 OS 잠금으로만 가린다. 잠금을 쥔 세션은 거두지 않고, 끝난 세션은 기록에 남은 임시만 지운다
// (기록 밖의 같은 꼴 이름 · 사용자 파일 `x.tmp12_3` 은 남긴다). 첫 쓰기가 끊긴 임시(대상 없음)도 거둔다. 한 프로세스 안의 세션 둘(같은 pid)도 산 쪽과 끝난 쪽을 가른다(nogpu).

using namespace sw;

namespace
{
    struct FileSessionTestInternal
    {
        /** @brief @p session 으로 @p target 의 임시를 기록하고 그 파일을 만듭니다(바꿔 끼우기 전에 멈춘 원자적 쓰기). 임시 경로입니다. */
        static AbsolutePath writeRecordedTemp( FileSession& session, const AbsolutePath& target )
        {
            const expected<AbsolutePath> tempPath = session.beginTemp( target );
            SW_EXPECT_TRUE( tempPath.has_value() );
            if ( tempPath.has_value() == false )
                return {};
            SW_EXPECT_TRUE( FileUtil::writeFile( *tempPath, "partial" ).has_value() );
            return *tempPath;
        }

        /** @brief 회수가 기록 주인에게 넘긴 세션 수입니다(`recoverRecord`). */
        static inline uint32 s_recoveredRecordCount = 0;

        /** @brief 세션 폴더의 `record.txt` 를 거두는 기록 주인입니다. */
        static void recoverRecord( const AbsolutePath& sessionFolder )
        {
            ++s_recoveredRecordCount;
            SW_EXPECT_TRUE( FileUtil::removeFile( sessionFolder.join( "record.txt" ) ).has_value() );
        }
    };
} // namespace

/** @brief [FileSessionTest] 끝난 세션은 기록에 남은 임시만 지운다 — 있던 대상의 임시와 첫 쓰기가 끊긴 임시는 지우고, 기록 밖 파일은 이름이 임시 꼴이어도 남기고 세션 폴더를 거둔다 */
SW_TEST_CASE( FileSessionTest, EndedSessionRemovesOnlyRecordedTemps )
{
    using Internal                 = FileSessionTestInternal;
    const AbsolutePath root        = test::TestRunner::makeScratchPath( "sessions" );
    const AbsolutePath folder      = test::TestRunner::makeScratchPath( "files" );
    const AbsolutePath existing    = folder.join( "existing.bin" );
    const AbsolutePath neverWritten = folder.join( "first.bin" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( existing, "old" ).has_value() );

    FileSession ended;
    SW_REQUIRE_TRUE( ended.open( root ).has_value() );
    const AbsolutePath existingTemp = Internal::writeRecordedTemp( ended, existing );
    const AbsolutePath firstTemp    = Internal::writeRecordedTemp( ended, neverWritten );
    string             unrecordedName{ "existing.bin." };
    unrecordedName.append( ended.getID() ).append( "_99.tmp" );
    const AbsolutePath unrecordedTemp = folder.join( unrecordedName ); // 이 세션의 임시와 같은 꼴이지만 기록에 없다
    const AbsolutePath userFile  = folder.join( "x.tmp12_3" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( unrecordedTemp, "kept" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( userFile, "kept" ).has_value() );
    const AbsolutePath sessionFolder = ended.getFolder();
    FileSessionTestAccess::close( ended ); // 주인 프로세스가 끝났다(커널이 잠금을 푸는 것과 같다)

    FileSession::recoverAbandoned( root, []( const AbsolutePath& /*sessionFolder*/ ) {} );
    SW_EXPECT_FALSE( FileUtil::exists( existingTemp ) );
    SW_EXPECT_FALSE( FileUtil::exists( firstTemp ) );
    string text;
    SW_EXPECT_TRUE( FileUtil::readOptionalTextFile( existing, text ) == ReadResult::Read && text == "old" );
    SW_EXPECT_TRUE( FileUtil::exists( unrecordedTemp ) );
    SW_EXPECT_TRUE( FileUtil::exists( userFile ) );
    SW_EXPECT_FALSE( FileUtil::isFolder( sessionFolder ) );
}

/**
 * @brief [FileSessionTest] 한 프로세스(같은 pid)의 세션 둘 가운데 잠금을 쥔 쪽은 살아 있고 그 임시는 남으며, 잠금을 놓은 쪽만 거둔다
 * @details pid 로 판정하면 둘 다 살아 있다(끝난 주인의 pid 를 다른 프로세스가 다시 쓴 자리와 같다). 그러면 끝난 쪽의 임시가 영영 남는다.
 */
SW_TEST_CASE( FileSessionTest, SessionsOfTheSamePidAreJudgedByTheirLocks )
{
    using Internal          = FileSessionTestInternal;
    const AbsolutePath root = test::TestRunner::makeScratchPath( "sessions" );
    const AbsolutePath folder = test::TestRunner::makeScratchPath( "files" );
    FileSession        live;
    FileSession        ended;
    SW_REQUIRE_TRUE( live.open( root ).has_value() );
    SW_REQUIRE_TRUE( ended.open( root ).has_value() );
    const AbsolutePath liveTemp  = Internal::writeRecordedTemp( live, folder.join( "live.bin" ) );
    const AbsolutePath endedTemp   = Internal::writeRecordedTemp( ended, folder.join( "ended.bin" ) );
    const AbsolutePath endedFolder = ended.getFolder();
    FileSessionTestAccess::close( ended );

    FileSession::recoverAbandoned( root, []( const AbsolutePath& /*sessionFolder*/ ) {} );
    SW_EXPECT_TRUE( FileUtil::exists( liveTemp ) );
    SW_EXPECT_TRUE( FileUtil::isFolder( live.getFolder() ) );
    SW_EXPECT_FALSE( FileUtil::exists( endedTemp ) );
    SW_EXPECT_FALSE( FileUtil::isFolder( endedFolder ) );
}

/** @brief [FileSessionTest] 기동 회수(기록 주인 없음)는 다른 기록이 남은 세션 폴더를 두고, 기록 주인이 거둔 뒤에야 폴더를 지운다 */
SW_TEST_CASE( FileSessionTest, RecordsOfAnEndedSessionWaitForTheirOwner )
{
    using Internal          = FileSessionTestInternal;
    const AbsolutePath root = test::TestRunner::makeScratchPath( "sessions" );
    FileSession        ended;
    SW_REQUIRE_TRUE( ended.open( root ).has_value() );
    const AbsolutePath sessionFolder = ended.getFolder();
    SW_REQUIRE_TRUE( FileUtil::writeFile( sessionFolder.join( "record.txt" ), "undo" ).has_value() );
    FileSessionTestAccess::close( ended );

    FileSession::recoverAbandoned( root, []( const AbsolutePath& /*sessionFolder*/ ) {} );
    SW_EXPECT_TRUE( FileUtil::isRegularFile( sessionFolder.join( "record.txt" ) ) );
    Internal::s_recoveredRecordCount = 0;
    FileSession::recoverAbandoned( root, &Internal::recoverRecord );
    SW_EXPECT_EQUAL( 1u, Internal::s_recoveredRecordCount );
    SW_EXPECT_FALSE( FileUtil::isFolder( sessionFolder ) );
}

/** @brief [FileSessionTest] 진행 중인 임시가 없어지면 기록을 비운다 — 오래 도는 프로세스(쿠킹 · 에디터)의 기록이 쓰기마다 자라지 않는다 */
SW_TEST_CASE( FileSessionTest, JournalEmptiesWhenNoTempIsOpen )
{
    const AbsolutePath root   = test::TestRunner::makeScratchPath( "sessions" );
    const AbsolutePath target = test::TestRunner::makeScratchPath( "files/target.bin" );
    FileSession        session;
    SW_REQUIRE_TRUE( session.open( root ).has_value() );
    const expected<AbsolutePath> first  = session.beginTemp( target );
    const expected<AbsolutePath> second = session.beginTemp( target );
    SW_REQUIRE_TRUE( first.has_value() && second.has_value() );
    SW_EXPECT_TRUE( *first != *second );
    const AbsolutePath journalPath = session.getFolder().join( FileSession::kWriteJournalFileName );
    session.endTemp( *first );
    FileStat stat{};
    SW_REQUIRE_TRUE( FileUtil::tryGetFileStat( journalPath, stat ) );
    SW_EXPECT_TRUE( stat._sizeBytes > 0 );
    session.endTemp( *second );
    SW_REQUIRE_TRUE( FileUtil::tryGetFileStat( journalPath, stat ) );
    SW_EXPECT_EQUAL( uint64{ 0 }, stat._sizeBytes );
}

/**
 * @brief [FileSessionTest] 열지 못한 세션(배포본의 쓰기 불가 뿌리)도 원자적 쓰기를 막지 않는다. 겹치지 않는 임시 이름을 기록 없이 짓고, 빈 뿌리는 열기를 거절한다
 * @details 변이: 열지 않은 세션이 예전처럼 닫힌 기록 핸들에 쓰려 하면 `beginTemp` 가 져 모든 저장이 진다. id 를 만들 때 정하지 않으면 두 프로세스의 임시 이름이 겹친다.
 */
SW_TEST_CASE( FileSessionTest, UnopenedSessionNamesTempsWithoutRecording )
{
    const AbsolutePath target = test::TestRunner::makeScratchPath( "files/target.bin" );
    FileSession        unrecorded;
    const expected<void> opened = unrecorded.open( AbsolutePath{} );
    SW_REQUIRE_FALSE( opened.has_value() );
    SW_EXPECT_TRUE( opened.error().type() == Error::Type::NotFound );
    SW_REQUIRE_FALSE( unrecorded.isOpen() );
    SW_EXPECT_EQUAL( size_t{ 16 }, unrecorded.getID().size() );
    SW_EXPECT_TRUE( unrecorded.getFolder().empty() );

    const expected<AbsolutePath> first  = unrecorded.beginTemp( target );
    const expected<AbsolutePath> second = unrecorded.beginTemp( target );
    SW_REQUIRE_TRUE( first.has_value() && second.has_value() );
    SW_EXPECT_TRUE( *first != *second );
    SW_EXPECT_TRUE( first->str().find( unrecorded.getID() ) != string::npos );
    unrecorded.endTemp( *first ); // 기록에 없는 임시라 할 일이 없다

    FileSession other;
    SW_EXPECT_TRUE( other.getID() != unrecorded.getID() );
}

/**
 * @brief [FileSessionTest] 세션 뿌리는 소스 트리든 배포본이든 `<_state>/Sessions` 다. 배포본의 쓰기 자리는 ProcessRoots 가 정한다(`ProcessRootsTest.InstalledDataFolderIsUnderTheUserDataFolder`)
 * @details 변이: 배포본만 따로 사용자 폴더를 다시 셈하면 세션이 ProcessRoots 의 쓰기 뿌리와 다른 곳에 생긴다. 복구 기록이라 파생물 뿌리(`_cache`)에 두면 캐시 정리가 지울 수 있다.
 */
SW_TEST_CASE( FileSessionTest, RootFollowsTheStateRoot )
{
    ProcessRoots roots{};
    roots._state  = test::TestRunner::makeScratchPath( "project/State" );
    roots._bSourceTree = 1;
    SW_EXPECT_TRUE( FileSessionTestAccess::makeRoot( roots ) == roots._state.join( "Sessions" ) );
    roots._bSourceTree = 0;
    SW_EXPECT_TRUE( FileSessionTestAccess::makeRoot( roots ) == roots._state.join( "Sessions" ) );
}

/**
 * @brief [FileSessionTest] OS 파일 잠금이 없는 플랫폼(웹, `kHasProcessFileLock` 거짓)은 끝난 세션도 거두지 않는다. 잠금이 늘 잡혀 살아 있는 세션과 가를 수 없다
 * @details 변이: 회수가 능력 플래그를 보지 않으면 웹에서 이 폴더가 지워진다(살아 있는 자기 세션도 같은 길로 지워진다).
 */
SW_TEST_CASE( FileSessionTest, RecoveryRunsOnlyWhereLocksTellEndedOwners )
{
    const AbsolutePath root = test::TestRunner::makeScratchPath( "sessions" );
    FileSession        ended;
    SW_REQUIRE_TRUE( ended.open( root ).has_value() );
    const AbsolutePath endedFolder = ended.getFolder();
    FileSessionTestAccess::close( ended );
    FileSession::recoverAbandoned( root, []( const AbsolutePath& /*sessionFolder*/ ) {} );
    SW_EXPECT_EQUAL( FileSession::kHasProcessFileLock == false, FileUtil::isFolder( endedFolder ) );
}

SW_TEST_FILE_END()
