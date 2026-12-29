// 소스 컨트롤 잠금 조회 — 잠금 목록(갱신 결과 · `setLocks`)에서 절대 경로의 잠금과 상태 문구를 찾고, 공급자를 바꾸면 목록을 비운다(nogpu, git 을 띄우지 않는다).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Editor/Base/SourceControl/EditorSourceControlSubsystem.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEditorSourceControlLocks )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorSourceControlSubsystemTestAccess @brief `EditorSourceControlSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorSourceControlSubsystemTestAccess
    {
        static constexpr const utf8* kAssignLocks = "assignLocks";

        static void setLocks( EditorSourceControlSubsystem& self, vector<SourceControlLock>&& listLock ) { test::ReflectedMethod<void( vector<SourceControlLock>&& )>::call( self, kAssignLocks, std::move( listLock ) ); }
    };
} // namespace

/**
 * @brief [EditorSourceControlLocksTest] 저장소 안 절대 경로는 저장소 기준 경로로 잠금을 찾고 잠근 사람을 상태 문구에 보인다. 잠기지 않았거나 저장소 밖이면 없다
 */
SW_TEST_CASE( EditorSourceControlLocksTest, FindsTheLockOfARepositoryFile )
{
    const AbsolutePath           root = test::TestRunner::makeScratchPath( "repo" );
    EditorSourceControlSubsystem sourceControl{ root.str() };
    EditorSourceControlSubsystemTestAccess::setLocks( sourceControl, {
                                                                         SourceControlLock{ "Content/hero.prefab.xml", "alice", "7" }
    } );

    const AbsolutePath       lockedPath = root.join( "Content/hero.prefab.xml" );
    const SourceControlLock* pLock      = sourceControl.findLock( lockedPath );
    SW_REQUIRE_NOT_NULL( pLock );
    SW_EXPECT_EQUAL( string( "alice" ), pLock->_owner );
    const string expectedStatus = SW_LOCKEYFORMAT( "EdStatus", "SourceControlLockedBy", TextArgumentList().addText( "owner", "alice" ).addText( "provider", sourceControl.getProvider().getName() ) );
    const string lockedStatus   = sourceControl.describeStatus( lockedPath, false );
    SW_EXPECT_EQUAL( expectedStatus, lockedStatus );
    // 표가 없는 실행은 키 글로 물러서 인자 자리가 없다 — 자리가 있는 글을 읽었을 때만 잠근 사람이 보이는지 본다
    if ( string_view( SW_LOCKEY( "EdStatus", "SourceControlLockedBy" ) ).find( "{owner}" ) != string_view::npos )
        SW_EXPECT_TRUE( string_view( lockedStatus ).find( "alice" ) != string_view::npos );

    const AbsolutePath otherPath = root.join( "Content/other.prefab.xml" );
    SW_EXPECT_NULL( sourceControl.findLock( otherPath ) );
    SW_EXPECT_TRUE( sourceControl.describeStatus( otherPath, false ).empty() );
    SW_EXPECT_NULL( sourceControl.findLock( test::TestRunner::makeScratchPath( "elsewhere/hero.prefab.xml" ) ) );
}

/**
 * @brief [EditorSourceControlLocksTest] 공급자를 바꾸면 앞 공급자의 잠금 목록을 버린다 — 다른 서버의 잠금을 보이지 않는다
 */
SW_TEST_CASE( EditorSourceControlLocksTest, ChangingTheProviderDropsTheLocks )
{
    const AbsolutePath           root = test::TestRunner::makeScratchPath( "repo" );
    EditorSourceControlSubsystem sourceControl{ root.str() };
    EditorSourceControlSubsystemTestAccess::setLocks( sourceControl, {
                                                                         SourceControlLock{ "Content/hero.prefab.xml", "alice", "7" }
    } );
    sourceControl.setProvider( nullptr ); // 없음 공급자로 돌아간다
    SW_EXPECT_NULL( sourceControl.findLock( root.join( "Content/hero.prefab.xml" ) ) );
}

/**
 * @brief [EditorSourceControlLocksTest] 줄에 선 작업을 지금 공급자가 할 수 없으면 조용히 버리지 않고 실패로 알린 뒤 줄에서 뺀다
 */
SW_TEST_CASE( EditorSourceControlLocksTest, QueuedOperationWithoutCommandIsReportedAsFailed )
{
    const AbsolutePath           root = test::TestRunner::makeScratchPath( "repo" );
    EditorSourceControlSubsystem sourceControl{ root.str() };
    sourceControl.setProvider( make_unique<GitLfsSourceControlProvider>() );
    SW_REQUIRE_TRUE( sourceControl.requestLock( root.join( "Content/hero.prefab.xml" ) ) );
    sourceControl.setProvider( nullptr ); // 잠금 명령이 없는 공급자로 바뀐다

    SW_EXPECT_LOG( "SourceControl.SourceControlFailedExit" );
    sourceControl.update();
    SW_EXPECT_FALSE( sourceControl.isBusy() );
}

SW_TEST_FILE_END()
