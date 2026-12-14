// EditorSaveFileLockTest — 거절 시나리오가 잠근 파일은 시나리오가 어떻게 끝나든 쓰기 가능으로 돌아온다(감사 E-11, nogpu). 상태 저장소를 케이스마다 따로 건다.
#include "pch.h"

#include "Core/File/FileSession.h"
#include "Core/File/FileUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Editor/Common/Commands/Asset/EditorSaveFileLock.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Layout/EditorStateSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorSaveFileLock )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @brief 글 하나를 쓴 케이스 사본 파일의 경로입니다. */
    AbsolutePath makeLockTarget( const utf8* pName, const utf8* pText )
    {
        const AbsolutePath path = test::makeScratchPath( pName );
        (void)FileUtil::writeFile( path, pText );
        return path;
    }
} // namespace

/** @brief [EditorSaveFileLockTest] 잠금을 쥔 상태가 사라지면(체인 단계 초기화의 resetAll · 에디터 종료) `panel.unlockSaveFiles` 없이도 쓰기 가능으로 돌아온다 */
SW_TEST_CASE( EditorSaveFileLockTest, LockIsReleasedWhenTheStateGoes )
{
    EditorStateSubsystem store;
    SubsystemCollection  scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &store ) );
    const ScopedEditorScope scopedEditor( scope );

    const AbsolutePath path = makeLockTarget( "engineconfig.xml", "kept" );
    SW_REQUIRE_TRUE( EditorSaveFileLock::lock( { path } ).has_value() );
    SW_EXPECT_TRUE( FileUtil::isReadOnlyFile( path ) );
    SW_EXPECT_EQUAL( EditorSaveFileLock::getLockedCount(), 1u );

    store.resetAll(); // 시나리오가 끊긴 뒤 다음 단계 · 종료가 하는 일
    SW_EXPECT_FALSE( FileUtil::isReadOnlyFile( path ) );
    SW_EXPECT_EQUAL( EditorSaveFileLock::getLockedCount(), 0u );
}

/** @brief [EditorSaveFileLockTest] 풀기는 쓰기를 먼저 되돌리고, 잠긴 동안 바뀐 파일의 경로를 알린다 */
SW_TEST_CASE( EditorSaveFileLockTest, UnlockReportsAChangedFile )
{
    EditorStateSubsystem store;
    SubsystemCollection  scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &store ) );
    const ScopedEditorScope scopedEditor( scope );

    const AbsolutePath kept    = makeLockTarget( "kept.xml", "kept" );
    const AbsolutePath changed = makeLockTarget( "changed.xml", "before" );
    SW_REQUIRE_TRUE( EditorSaveFileLock::lock( { kept, changed } ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::setWritable( changed, true ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( changed, "after" ).has_value() );

    const optional<AbsolutePath> changedPath = EditorSaveFileLock::unlock();
    SW_REQUIRE_TRUE( changedPath.has_value() );
    SW_EXPECT_TRUE( *changedPath == changed );
    SW_EXPECT_FALSE( FileUtil::isReadOnlyFile( kept ) );
    SW_EXPECT_EQUAL( EditorSaveFileLock::getLockedCount(), 0u );
}

/** @brief [EditorSaveFileLockTest] 장부에 남은 잠금(소멸자가 돌지 못한 죽은 프로세스의 몫)은 releaseStaleLocks 가 푼다 */
SW_TEST_CASE( EditorSaveFileLockTest, LedgerLeftoversAreRestored )
{
    EditorStateSubsystem store;
    SubsystemCollection  scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &store ) );
    const ScopedEditorScope scopedEditor( scope );

    const AbsolutePath path = makeLockTarget( "leftover.xml", "kept" );
    SW_REQUIRE_TRUE( EditorSaveFileLock::lock( { path } ).has_value() );
    EditorSaveFileLock::releaseStaleLocks(); // 같은 장부를 다음 실행이 읽은 것과 같다
    SW_EXPECT_FALSE( FileUtil::isReadOnlyFile( path ) );
    SW_EXPECT_FALSE( EditorSaveFileLock::unlock().has_value() );
}

/**
 * @brief [EditorSaveFileLockTest] 다른 프로세스(파일 세션)의 장부는 그 주인이 살아 있는 동안 두고, 주인이 끝나면(OS 잠금이 풀리면) releaseStaleLocks 가 풀고 세션 폴더를 거둔다
 * @details 주인은 이 프로세스 안의 파일 세션이다 — pid 가 같아도 잠금으로 가른다. 잠금 핸들을 닫는 것이 프로세스가 죽을 때 커널이 하는 일과 같다.
 */
SW_TEST_CASE( EditorSaveFileLockTest, LedgerOfAnEndedSessionIsRestored )
{
    const AbsolutePath path = makeLockTarget( "ended_session.xml", "kept" );
    FileSession        owner;
    SW_REQUIRE_TRUE( owner.open( FileSession::getDefaultRoot() ).has_value() );
    const AbsolutePath sessionFolder = owner.getFolder();
    string             ledger{ path.str() };
    ledger.append( 1, '\n' );
    SW_REQUIRE_TRUE( FileUtil::writeFile( sessionFolder.join( EditorSaveFileLock::kLedgerFileName ), ledger ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::setWritable( path, false ).has_value() );

    EditorSaveFileLock::releaseStaleLocks();
    SW_EXPECT_TRUE( FileUtil::isReadOnlyFile( path ) ); // 주인이 살아 있다 — 남의 잠금이다

    owner.close();
    EditorSaveFileLock::releaseStaleLocks();
    SW_EXPECT_FALSE( FileUtil::isReadOnlyFile( path ) );
    SW_EXPECT_FALSE( FileUtil::isFolder( sessionFolder ) );
}

SW_TEST_FILE_END()
