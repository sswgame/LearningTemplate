/**
 * @file TestEditorFileTransaction.cpp
 * @brief 여러 파일 연산의 디스크 저널(`EditorFileTransaction`)이 커밋 · 되돌리기 · 중단 뒤 복구에서 시작 전 상태를 지키는지 봅니다(nogpu).
 */
#include "pch.h"

#include "Core/Base/atomic.h"
#include "Core/Concurrency/thread.h"
#include "Core/File/FileSession.h"
#include "Core/File/FileUtil.h"
#include "Core/Path/PathRules.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Base/Asset/EditorFileTransaction.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Core/File/FileSessionTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestEditorFileTransaction )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorFileTransactionTestAccess @brief `EditorFileTransaction` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorFileTransactionTestAccess
    {
        static constexpr const utf8* kJournalPathField = "_journalPath";
        static constexpr const utf8* kListStepField = "_listStep";

        static const AbsolutePath&                        getJournalPath( const EditorFileTransaction& self ) { return test::ReflectedFieldRead::readReference<AbsolutePath>( self, kJournalPathField ); }
        static const vector<EditorFileTransaction::Step>& getSteps( const EditorFileTransaction& self ) { return test::ReflectedFieldRead::readReference<vector<EditorFileTransaction::Step>>( self, kListStepField ); }
    };

    struct EditorFileTransactionTestInternal
    {
        /** @brief 파일의 글입니다. 없으면 빈 글입니다. */
        static string readText( const AbsolutePath& path )
        {
            string text;
            (void)FileUtil::readOptionalTextFile( path, text ); // 없으면 빈 글 그대로다
            return text;
        }

        /** @brief 옮길 파일 · 고칠 참조 파일 · 지울 파일 셋을 만듭니다. */
        static void writeFixture( const AbsolutePath& root )
        {
            SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "a.txt" ), "A" ).has_value() );
            SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "r.txt" ), "R" ).has_value() );
            SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "old.txt" ), "O" ).has_value() );
        }

        /** @brief 셋이 시작 전 그대로인지 봅니다. */
        static void expectFixture( const AbsolutePath& root )
        {
            SW_EXPECT_TRUE( readText( root.join( "a.txt" ) ) == "A" );
            SW_EXPECT_FALSE( FileUtil::exists( root.join( "sub/b.txt" ) ) );
            SW_EXPECT_TRUE( readText( root.join( "r.txt" ) ) == "R" );
            SW_EXPECT_TRUE( readText( root.join( "old.txt" ) ) == "O" );
            SW_EXPECT_FALSE( FileUtil::exists( root.join( "new.txt" ) ) );
        }

        /** @brief 옮기기 · 덮어쓰기 · 지우기 · 만들기를 한 번씩 합니다. */
        static void runSteps( EditorFileTransaction& transaction, const AbsolutePath& root )
        {
            SW_REQUIRE_TRUE( transaction.begin() );
            SW_REQUIRE_TRUE( transaction.move( root.join( "a.txt" ), root.join( "sub/b.txt" ) ) );
            SW_REQUIRE_TRUE( transaction.prepareOverwrite( root.join( "r.txt" ) ) );
            SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "r.txt" ), "R2" ).has_value() );
            SW_REQUIRE_TRUE( transaction.remove( root.join( "old.txt" ) ) );
            SW_REQUIRE_TRUE( transaction.prepareOverwrite( root.join( "new.txt" ) ) );
            SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "new.txt" ), "N" ).has_value() );
        }
    };
} // namespace

/** @brief [EditorFileTransactionTest] 커밋하면 바뀐 상태가 남고 저널 · 백업이 사라진다 */
SW_TEST_CASE( EditorFileTransactionTest, CommitKeepsChangesAndRemovesJournal )
{
    using Internal          = EditorFileTransactionTestInternal;
    const AbsolutePath root = test::TestRunner::makeScratchPath( "files" );
    Internal::writeFixture( root );
    EditorFileTransaction transaction{ test::TestRunner::makeScratchPath( "journal" ), "test" };
    Internal::runSteps( transaction, root );
    const AbsolutePath journalPath = EditorFileTransactionTestAccess::getJournalPath( transaction );
    SW_EXPECT_TRUE( FileUtil::isRegularFile( journalPath ) );
    SW_REQUIRE_TRUE( transaction.commit() );

    SW_EXPECT_FALSE( FileUtil::exists( journalPath ) );
    SW_EXPECT_FALSE( FileUtil::exists( journalPath.removeExtension() ) );
    SW_EXPECT_TRUE( Internal::readText( root.join( "sub/b.txt" ) ) == "A" );
    SW_EXPECT_TRUE( Internal::readText( root.join( "r.txt" ) ) == "R2" );
    SW_EXPECT_FALSE( FileUtil::exists( root.join( "old.txt" ) ) );
}

/** @brief [EditorFileTransactionTest] 도중에 되돌리면 모든 단계가 거꾸로 풀려 시작 전 상태다 */
SW_TEST_CASE( EditorFileTransactionTest, RollbackRestoresEveryStep )
{
    using Internal          = EditorFileTransactionTestInternal;
    const AbsolutePath root = test::TestRunner::makeScratchPath( "files" );
    Internal::writeFixture( root );
    EditorFileTransaction transaction{ test::TestRunner::makeScratchPath( "journal" ), "test" };
    Internal::runSteps( transaction, root );
    SW_EXPECT_TRUE( transaction.rollback().empty() );
    SW_EXPECT_FALSE( FileUtil::exists( EditorFileTransactionTestAccess::getJournalPath( transaction ) ) );
    Internal::expectFixture( root );
}

/**
 * @brief [EditorFileTransactionTest] 단계 중간에 끊긴 저널(커밋 없이 사라짐 · 덧붙이다 끊긴 마지막 줄)을 다시 시작한 쪽이 되돌린다. 두 번 되돌려도 같다
 */
SW_TEST_CASE( EditorFileTransactionTest, InterruptedJournalIsRecoveredOnRestart )
{
    using Internal          = EditorFileTransactionTestInternal;
    const AbsolutePath root = test::TestRunner::makeScratchPath( "files" );
    Internal::writeFixture( root );
    AbsolutePath journalPath;
    {
        SW_EXPECT_LOG( "EditorFileTransaction.LeftOpen" );
        EditorFileTransaction transaction{ test::TestRunner::makeScratchPath( "journal" ), "test" };
        Internal::runSteps( transaction, root );
        journalPath = EditorFileTransactionTestAccess::getJournalPath( transaction );
    } // 프로세스가 죽은 자리 — 커밋도 되돌리기도 없다
    SW_REQUIRE_TRUE( FileUtil::writeFile( journalPath, "D\tC:/half-written", FileUtil::WriteParams{ FileUtil::WriteParams::Mode::Append } ).has_value() ); // 줄바꿈 전에 끊긴 다음 단계(시작하지 않았다)

    SW_EXPECT_LOG( "EditorFileTransaction.Recovered" );
    SW_REQUIRE_TRUE( EditorFileTransaction::recoverJournal( journalPath ) );
    Internal::expectFixture( root );
    SW_EXPECT_FALSE( FileUtil::exists( journalPath ) );
    SW_EXPECT_FALSE( FileUtil::exists( journalPath.removeExtension() ) );
}

/**
 * @brief [EditorFileTransactionTest] 다른 파일 세션의 끊긴 저널은 그 주인이 살아 있는 동안 두고, 주인이 끝나면(OS 잠금이 풀리면) `recoverAbandoned` 가 되돌리고 세션 폴더를 거둔다
 * @details 주인은 이 프로세스 안의 파일 세션이다 — pid 가 같아도 잠금으로 가른다.
 */
SW_TEST_CASE( EditorFileTransactionTest, JournalOfAnEndedSessionIsRolledBack )
{
    using Internal = EditorFileTransactionTestInternal;
    SW_EXPECT_LOG( "EditorFileTransaction.LeftOpen" );
    SW_EXPECT_LOG( "EditorFileTransaction.Recovered" );
    const AbsolutePath root = test::TestRunner::makeScratchPath( "files" );
    Internal::writeFixture( root );
    FileSession owner;
    SW_REQUIRE_TRUE( owner.open( FileSession::getDefaultRoot() ).has_value() );
    const AbsolutePath sessionFolder = owner.getFolder();
    {
        EditorFileTransaction transaction{ sessionFolder.join( EditorFileTransaction::kJournalFolderName ), "test" };
        Internal::runSteps( transaction, root );
    } // 커밋도 되돌리기도 없이 멈춘 자리

    EditorFileTransaction::recoverAbandoned();
    SW_EXPECT_TRUE( Internal::readText( root.join( "r.txt" ) ) == "R2" ); // 주인이 살아 있다 — 남의 트랜잭션이다

    FileSessionTestAccess::close( owner );
    EditorFileTransaction::recoverAbandoned();
    Internal::expectFixture( root );
    SW_EXPECT_FALSE( FileUtil::isFolder( sessionFolder ) );
}

/**
 * @brief [EditorFileTransactionTest] 이름을 미리 모르고 만든 파일(임포터의 옆 폴더)도 중간에 끊긴 뒤 되돌린다 — 앞 판은 돌아오고, 새 이름의 파일은 지워지고, 다른 원본의 자취는 남는다
 */
SW_TEST_CASE( EditorFileTransactionTest, InterruptedFillRemovesTheCreatedFiles )
{
    using Internal          = EditorFileTransactionTestInternal;
    const AbsolutePath side = test::TestRunner::makeScratchPath( "models/hero" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( side.join( "hero.anim" ), "previous" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( side.join( "sword.mesh" ), "other source" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( side.join( "sword/steel.material" ), "other source" ).has_value() );
    const string swordStemKey = EditorFileTransaction::makeStemKey( side.join( "sword" ).str() );
    AbsolutePath journalPath;
    {
        SW_EXPECT_LOG( "EditorFileTransaction.LeftOpen" );
        EditorFileTransaction transaction{ test::TestRunner::makeScratchPath( "journal" ), "test" };
        SW_REQUIRE_TRUE( transaction.begin() );
        SW_REQUIRE_TRUE( transaction.setAside( side.join( "hero.anim" ) ) );
        SW_REQUIRE_TRUE( transaction.recordFill( side, { swordStemKey } ) );
        SW_REQUIRE_TRUE( FileUtil::writeFile( side.join( "hero.anim" ), "half" ).has_value() );
        SW_REQUIRE_TRUE( FileUtil::writeFile( side.join( "parts/cape.mesh" ), "new name" ).has_value() );
        journalPath = EditorFileTransactionTestAccess::getJournalPath( transaction );
    } // 프로세스가 죽은 자리

    SW_EXPECT_LOG( "EditorFileTransaction.Recovered" );
    SW_REQUIRE_TRUE( EditorFileTransaction::recoverJournal( journalPath ) );
    SW_EXPECT_TRUE( Internal::readText( side.join( "hero.anim" ) ) == "previous" );
    SW_EXPECT_FALSE( FileUtil::exists( side.join( "parts/cape.mesh" ) ) );
    SW_EXPECT_TRUE( Internal::readText( side.join( "sword.mesh" ) ) == "other source" );
    SW_EXPECT_TRUE( Internal::readText( side.join( "sword/steel.material" ) ) == "other source" );
}

/**
 * @brief [EditorFileTransactionTest] 한 프로세스의 여러 스레드가 같은 저널 폴더에서 동시에 시작 · 커밋해도(병렬 임포트) 함께 열린 저널의 이름이 겹치지 않고,
 *        모두 커밋되며 저널 · 백업 폴더가 남지 않는다. 한 쪽이 커밋하며 저널을 지우는 사이 다른 쪽이 같은 번호를 다시 받으면 앞쪽이 남의 저널을 제 실패로 읽었다.
 */
SW_TEST_CASE( EditorFileTransactionTest, ConcurrentTransactionsNeverShareAJournal )
{
    constexpr int32        kThreadCount = 8;
    constexpr int32        kRoundCount  = 20;
    const AbsolutePath     journalRoot  = test::TestRunner::makeScratchPath( "journal" );
    const AbsolutePath     root         = test::TestRunner::makeScratchPath( "files" );
    vector<vector<string>> listPerThread( kThreadCount ); // 스레드마다 제 칸에만 쓴다(라운드마다 저널 경로 하나)
    atomic<int32>          arrivedCount{ 0 };
    atomic<int32>          failedCount{ 0 };
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( journalRoot ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root ).has_value() );
    {
        vector<thread> listThread;
        for ( int32 threadIndex = 0; threadIndex < kThreadCount; ++threadIndex )
        {
            // 제 칸은 띄우기 전에 잡는다 — 스레드 안에서 바깥 vector 의 operator[] 를 부르면 레이스 탐지가 그 vector 에 대한 동시 쓰기로 본다.
            vector<string>* const pListMine = &listPerThread[threadIndex];
            listThread.emplace_back( ThreadTestAccess::getKey(), "TestWorker", [&, threadIndex, pListMine]
            {
                StringBuilder<constant::buffer::kMax64> fileName;
                fileName.appendFormat( "%#.txt", threadIndex );
                const AbsolutePath file = root.join( fileName.view() );
                for ( int32 round = 0; round < kRoundCount; ++round )
                {
                    EditorFileTransaction transaction{ journalRoot, "test" };
                    const bool            bBegun = transaction.begin();
                    pListMine->push_back( EditorFileTransactionTestAccess::getJournalPath( transaction ).str() );
                    // 라운드의 모든 트랜잭션이 열린 뒤에 커밋한다 — 같이 열린 저널끼리 이름을 견줄 수 있고, 커밋(저널 지우기)과 다음 라운드의 시작이 겹친다.
                    arrivedCount.fetch_add( 1 );
                    const bool bAllArrived = test::TestRunner::waitUntil( [&arrivedCount, round]
                    { return arrivedCount.load() >= ( round + 1 ) * kThreadCount; } );
                    // 둘째 라운드부터 파일이 있어 백업이 이 트랜잭션의 폴더에 생긴다.
                    const bool bCommitted = bBegun && bAllArrived && transaction.prepareOverwrite( file ) && FileUtil::writeFile( file, "x" ).has_value() && transaction.commit();
                    if ( bCommitted == false )
                        failedCount.fetch_add( 1 );
                }
            } );
        }
    }
    SW_EXPECT_EQUAL( 0, failedCount.load() );
    bool bDistinct = true;
    for ( int32 round = 0; round < kRoundCount; ++round )
    {
        for ( int32 first = 0; first < kThreadCount; ++first )
        {
            const string& journalPath = listPerThread[first][round];
            bDistinct                 = bDistinct && journalPath.empty() == false;
            for ( int32 second = first + 1; second < kThreadCount; ++second )
            {
                bDistinct = bDistinct && journalPath != listPerThread[second][round];
            }
        }
    }
    SW_EXPECT_TRUE( bDistinct );
    vector<AbsolutePath> listLeftFile;
    vector<AbsolutePath> listLeftFolder;
    SW_REQUIRE_TRUE( FileUtil::collectFiles( journalRoot, "", listLeftFile, ScanDepth::Recursive ) );
    SW_REQUIRE_TRUE( FileUtil::collectFolders( journalRoot, listLeftFolder, ScanDepth::TopOnly ) );
    SW_EXPECT_TRUE( listLeftFile.empty() );
    SW_EXPECT_TRUE( listLeftFolder.empty() );
}

/** @brief [EditorFileTransactionTest] 자취 찾기는 `makeFootprint` 와 같은 글로 견준다 — 결과 파일(구분자 · 대소문자가 달라도), 옆 폴더 아래, 이름만 겹치는 이웃을 가른다 */
SW_TEST_CASE( EditorFileTransactionTest, FootprintHitMatchesMakeFootprint )
{
    const unordered_set<string> uniqueStemKey = { EditorFileTransaction::makeStemKey( "C:/Content/Models/Sword.glb" ) };
    SW_EXPECT_TRUE( EditorFileTransaction::findStemMatch( "C:\\Content\\models\\SWORD.mesh", uniqueStemKey ) == FileEntryType::File );
    SW_EXPECT_TRUE( EditorFileTransaction::findStemMatch( "C:/content/models/sword/parts/steel.material", uniqueStemKey ) == FileEntryType::Folder );
    SW_EXPECT_TRUE( EditorFileTransaction::findStemMatch( "C:/content/models/swordfish.mesh", uniqueStemKey ) == nullopt );
    SW_EXPECT_TRUE( EditorFileTransaction::findStemMatch( "C:/content/models/sword", uniqueStemKey ) == FileEntryType::File ); // 확장자 없는 같은 이름
}

/**
 * @brief [EditorFileTransactionTest] 이 OS 가 같은 파일로 보는 두 표기(대소문자만 다름)는 한 번만 백업한다. 둘째 백업은 이미 바꾼 글을 담는다.
 * @details 대소문자를 가리는 파일 시스템에서는 두 표기가 다른 파일이라 볼 것이 없다.
 */
SW_TEST_CASE( EditorFileTransactionTest, SameFileUnderTwoSpellingsIsBackedUpOnce )
{
    if constexpr ( PathRules::kPathsAreCaseInsensitive )
    {
        using Internal          = EditorFileTransactionTestInternal;
        const AbsolutePath root = test::TestRunner::makeScratchPath( "files" );
        SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "r.txt" ), "R" ).has_value() );
        EditorFileTransaction transaction{ test::TestRunner::makeScratchPath( "journal" ), "test" };
        SW_REQUIRE_TRUE( transaction.begin() );
        SW_REQUIRE_TRUE( transaction.prepareOverwrite( root.join( "r.txt" ) ) );
        SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "r.txt" ), "R2" ).has_value() );
        SW_REQUIRE_TRUE( transaction.prepareOverwrite( root.join( "R.TXT" ) ) );
        SW_EXPECT_TRUE( EditorFileTransactionTestAccess::getSteps( transaction ).size() == 1 );
        SW_EXPECT_TRUE( transaction.rollback().empty() );
        SW_EXPECT_TRUE( Internal::readText( root.join( "r.txt" ) ) == "R" );
    }
}

/** @brief [EditorFileTransactionTest] 복사는 끝났고 원본 지우기 전에 멈춘 옮기기(같은 GUID 의 두 벌)는 사본을 지워 원본 하나로 되돌린다 */
SW_TEST_CASE( EditorFileTransactionTest, MoveStoppedAfterCopyKeepsTheSource )
{
    using Internal                 = EditorFileTransactionTestInternal;
    const AbsolutePath source      = test::TestRunner::makeScratchPath( "a.txt" );
    const AbsolutePath copy        = test::TestRunner::makeScratchPath( "b.txt" );
    const AbsolutePath journalPath = test::TestRunner::makeScratchPath( "1.journal" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( source, "A" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::copyFile( source, copy ).has_value() );
    string journal{ "SWFJ1\ttest\nM\t" };
    journal.append( source.str() );
    journal.append( "\t" );
    journal.append( copy.str() );
    journal.append( "\t\n" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( journalPath, journal ).has_value() );

    SW_EXPECT_LOG( "EditorFileTransaction.Recovered" );
    SW_REQUIRE_TRUE( EditorFileTransaction::recoverJournal( journalPath ) );
    SW_EXPECT_TRUE( Internal::readText( source ) == "A" );
    SW_EXPECT_FALSE( FileUtil::exists( copy ) );
}

SW_TEST_FILE_END()
