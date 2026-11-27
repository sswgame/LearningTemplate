/**
 * @file TestEditorFileTransaction.cpp
 * @brief 여러 파일 연산의 디스크 저널(`EditorFileTransaction`)이 커밋 · 되돌리기 · 중단 뒤 복구에서 시작 전 상태를 지키는지 봅니다(nogpu).
 */
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "Editor/Common/Asset/EditorFileTransaction.h"

using namespace sw;
using namespace sw::editor;

namespace
{
    struct EditorFileTransactionTestInternal
    {
        /** @brief 파일의 글입니다. 없으면 빈 글입니다. */
        static string readText( const AbsolutePath& path )
        {
            string text;
            (void)FileUtil::readOptionalTextFile( path, text );
            return text;
        }

        /** @brief 옮길 파일 · 고칠 참조 파일 · 지울 파일 셋을 만듭니다. */
        static void writeFixture( const AbsolutePath& root )
        {
            SW_REQUIRE_TRUE( FileUtil::writeTextFile( root.join( "a.txt" ), "A" ).has_value() );
            SW_REQUIRE_TRUE( FileUtil::writeTextFile( root.join( "r.txt" ), "R" ).has_value() );
            SW_REQUIRE_TRUE( FileUtil::writeTextFile( root.join( "old.txt" ), "O" ).has_value() );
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
            SW_REQUIRE_TRUE( FileUtil::writeTextFile( root.join( "r.txt" ), "R2" ).has_value() );
            SW_REQUIRE_TRUE( transaction.remove( root.join( "old.txt" ) ) );
            SW_REQUIRE_TRUE( transaction.prepareOverwrite( root.join( "new.txt" ) ) );
            SW_REQUIRE_TRUE( FileUtil::writeTextFile( root.join( "new.txt" ), "N" ).has_value() );
        }
    };
} // namespace

/** @brief [EditorFileTransactionTest] 커밋하면 바뀐 상태가 남고 저널 · 백업이 사라진다 */
SW_TEST_CASE( EditorFileTransactionTest, CommitKeepsChangesAndRemovesJournal )
{
    using Internal          = EditorFileTransactionTestInternal;
    const AbsolutePath root = test::makeScratchPath( "files" );
    Internal::writeFixture( root );
    EditorFileTransaction transaction{ test::makeScratchPath( "journal" ), "test" };
    Internal::runSteps( transaction, root );
    const AbsolutePath journalPath = transaction.getJournalPath();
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
    const AbsolutePath root = test::makeScratchPath( "files" );
    Internal::writeFixture( root );
    EditorFileTransaction transaction{ test::makeScratchPath( "journal" ), "test" };
    Internal::runSteps( transaction, root );
    SW_EXPECT_TRUE( transaction.rollback().empty() );
    SW_EXPECT_FALSE( FileUtil::exists( transaction.getJournalPath() ) );
    Internal::expectFixture( root );
}

/**
 * @brief [EditorFileTransactionTest] 단계 중간에 끊긴 저널(커밋 없이 사라짐 · 덧붙이다 끊긴 마지막 줄)을 다시 시작한 쪽이 되돌린다. 두 번 되돌려도 같다
 */
SW_TEST_CASE( EditorFileTransactionTest, InterruptedJournalIsRecoveredOnRestart )
{
    using Internal          = EditorFileTransactionTestInternal;
    const AbsolutePath root = test::makeScratchPath( "files" );
    Internal::writeFixture( root );
    AbsolutePath journalPath;
    {
        SW_EXPECT_LOG( "EditorFileTransaction.LeftOpen" );
        EditorFileTransaction transaction{ test::makeScratchPath( "journal" ), "test" };
        Internal::runSteps( transaction, root );
        journalPath = transaction.getJournalPath();
    } // 프로세스가 죽은 자리 — 커밋도 되돌리기도 없다
    SW_REQUIRE_TRUE( FileUtil::appendTextFile( journalPath, "D\tC:/half-written" ).has_value() ); // 줄바꿈 전에 끊긴 다음 단계(시작하지 않았다)

    SW_EXPECT_LOG( "EditorFileTransaction.Recovered" );
    SW_REQUIRE_TRUE( EditorFileTransaction::recoverJournal( journalPath ) );
    Internal::expectFixture( root );
    SW_EXPECT_FALSE( FileUtil::exists( journalPath ) );
    SW_EXPECT_FALSE( FileUtil::exists( journalPath.removeExtension() ) );
}

/**
 * @brief [EditorFileTransactionTest] 이름을 미리 모르고 만든 파일(임포터의 옆 폴더)도 중간에 끊긴 뒤 되돌린다 — 앞 판은 돌아오고, 새 이름의 파일은 지워지고, 다른 원본의 자취는 남는다
 */
SW_TEST_CASE( EditorFileTransactionTest, InterruptedFillRemovesTheCreatedFiles )
{
    using Internal          = EditorFileTransactionTestInternal;
    const AbsolutePath side = test::makeScratchPath( "models/hero" );
    SW_REQUIRE_TRUE( FileUtil::writeTextFile( side.join( "hero.anim" ), "previous" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeTextFile( side.join( "sword.mesh" ), "other source" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeTextFile( side.join( "sword/steel.material" ), "other source" ).has_value() );
    const string swordFootprint = StringUtil::toLower( PathText::normalizeSeparators( side.join( "sword" ).str() ).c_str() );
    AbsolutePath journalPath;
    {
        SW_EXPECT_LOG( "EditorFileTransaction.LeftOpen" );
        EditorFileTransaction transaction{ test::makeScratchPath( "journal" ), "test" };
        SW_REQUIRE_TRUE( transaction.begin() );
        SW_REQUIRE_TRUE( transaction.setAside( side.join( "hero.anim" ) ) );
        SW_REQUIRE_TRUE( transaction.recordFill( side, { swordFootprint } ) );
        SW_REQUIRE_TRUE( FileUtil::writeTextFile( side.join( "hero.anim" ), "half" ).has_value() );
        SW_REQUIRE_TRUE( FileUtil::writeTextFile( side.join( "parts/cape.mesh" ), "new name" ).has_value() );
        journalPath = transaction.getJournalPath();
    } // 프로세스가 죽은 자리

    SW_EXPECT_LOG( "EditorFileTransaction.Recovered" );
    SW_REQUIRE_TRUE( EditorFileTransaction::recoverJournal( journalPath ) );
    SW_EXPECT_TRUE( Internal::readText( side.join( "hero.anim" ) ) == "previous" );
    SW_EXPECT_FALSE( FileUtil::exists( side.join( "parts/cape.mesh" ) ) );
    SW_EXPECT_TRUE( Internal::readText( side.join( "sword.mesh" ) ) == "other source" );
    SW_EXPECT_TRUE( Internal::readText( side.join( "sword/steel.material" ) ) == "other source" );
}

/** @brief [EditorFileTransactionTest] 복사는 끝났고 원본 지우기 전에 멈춘 옮기기(같은 GUID 의 두 벌)는 사본을 지워 원본 하나로 되돌린다 */
SW_TEST_CASE( EditorFileTransactionTest, MoveStoppedAfterCopyKeepsTheSource )
{
    using Internal                 = EditorFileTransactionTestInternal;
    const AbsolutePath source      = test::makeScratchPath( "a.txt" );
    const AbsolutePath copy        = test::makeScratchPath( "b.txt" );
    const AbsolutePath journalPath = test::makeScratchPath( "1.journal" );
    SW_REQUIRE_TRUE( FileUtil::writeTextFile( source, "A" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::copyFile( source, copy ).has_value() );
    string journal{ "SWFJ1\ttest\nM\t" };
    journal.append( source.str() );
    journal.append( "\t" );
    journal.append( copy.str() );
    journal.append( "\t\n" );
    SW_REQUIRE_TRUE( FileUtil::writeTextFile( journalPath, journal ).has_value() );

    SW_EXPECT_LOG( "EditorFileTransaction.Recovered" );
    SW_REQUIRE_TRUE( EditorFileTransaction::recoverJournal( journalPath ) );
    SW_EXPECT_TRUE( Internal::readText( source ) == "A" );
    SW_EXPECT_FALSE( FileUtil::exists( copy ) );
}
