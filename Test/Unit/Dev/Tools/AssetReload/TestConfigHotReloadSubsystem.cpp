// ConfigHotReloadSubsystemTest — 설정 리로드의 결과는 입구 하나가 집계에 적고, 저장한 쪽이 반영한 내용의 감시 사건은 다시 읽지 않는다(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/PathText.h"

#include "Dev/Tools/AssetReload/ConfigHotReloadSubsystem.h"
#include "Dev/Tools/AssetReload/HotReloadTrackerSubsystem.h"
#include "Dev/Tools/FileWatch/FileChangeWatcher.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/System/Config/ConfigSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestConfigHotReloadSubsystem )

using namespace sw;

namespace
{
    /** @brief 파일 하나를 맡는 처리기입니다 — 부른 횟수를 세고 정해 둔 결과를 돌려준다(편집기 도구 기본값 처리기의 모양). */
    struct ConfigReloadProbe
    {
        AbsolutePath _path;
        ReloadResult _result{ ReloadResult::Reloaded };
        uint32       _callCount{ 0 };

        ReloadResult reload( string_view fullPath )
        {
            if ( PathText::isSameDiskPath( _path.str(), fullPath ) == false )
                return ReloadResult::NotTracked;
            ++_callCount;
            return _result;
        }
    };

    /** @brief @p path 의 감시 사건 하나짜리 묶음입니다(감시 폴더는 부모, 이름은 잎 — `FileWatcher::pushChange` 의 모양). */
    vector<FileChangeEvent> makeBatch( FileWatcherAction action, const AbsolutePath& path )
    {
        vector<FileChangeEvent> listEvent;
        listEvent.push_back( FileChangeEvent{ action, path.getParent().str(), string( PathText::getFileNamePart( path.str() ) ) } );
        return listEvent;
    }
} // namespace

/**
 * @brief [ConfigHotReloadSubsystemTest] 저장한 쪽의 부름이 결과를 집계에 적고, 그 저장의 감시 사건(같은 내용)은 다시 읽지 않는다. 바깥에서 내용이 바뀌면 감시 길이 다시 읽어 낡음을 푼다
 * @details 결함: 결과 적기가 감시 길에만 있어 설정 화면의 저장은 감시 사건이 와야(같은 파일을 한 번 더 읽고서야) 집계에 보였고, `Config/` 밖의 파일 · 감시가 꺼진 호스트의 저장은 적히지 않았다.
 */
SW_TEST_CASE( ConfigHotReloadSubsystemTest, SavedFileIsRecordedOnceAndItsWatchEchoIsSkipped )
{
    HotReloadTrackerSubsystem* const pTracker = engine::findSubsystem<HotReloadTrackerSubsystem>();
    SW_REQUIRE_NOT_NULL( pTracker );
    FileChangeWatcher        fileWatch;
    ConfigHotReloadSubsystem configReload( engine::getSubsystem<ConfigSubsystem>(), fileWatch );
    ConfigReloadProbe        probe;
    probe._path = test::makeScratchPath( "probe.json" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( probe._path, "{ \"_value\": 1 }" ).has_value() );
    const Subscription handler = configReload.registerFileHandler( SW_DELEGATE_METHOD( ConfigFileReloadDelegate, &ConfigReloadProbe::reload, &probe ) );

    // 저장한 쪽의 부름: 감시 사건 없이도 실패가 집계에 낡음으로 남는다.
    const uint32 attemptsBefore = pTracker->getAttemptCount( HotReloadKind::Config );
    probe._result               = ReloadResult::Failed;
    SW_EXPECT_LOG( "ConfigReload.ConfigReloadKeptPrevious" );
    SW_EXPECT_TRUE( configReload.reloadChangedFile( probe._path ) == ReloadResult::Failed );
    SW_EXPECT_EQUAL( uint32( 1 ), probe._callCount );
    SW_EXPECT_EQUAL( attemptsBefore + 1, pTracker->getAttemptCount( HotReloadKind::Config ) );
    SW_EXPECT_TRUE( pTracker->isStale( HotReloadKind::Config, probe._path.str() ) );

    // 그 저장의 감시 사건: 내용이 그대로라 다시 읽지 않고 다시 적지 않는다.
    configReload.onConfigFileChanged( makeBatch( FileWatcherAction::Modified, probe._path ) );
    SW_EXPECT_EQUAL( uint32( 1 ), probe._callCount );
    SW_EXPECT_EQUAL( attemptsBefore + 1, pTracker->getAttemptCount( HotReloadKind::Config ) );

    // 바깥에서 고쳐 저장하면 감시 길이 다시 읽고 낡음이 풀린다.
    probe._result = ReloadResult::Reloaded;
    SW_REQUIRE_TRUE( FileUtil::writeFile( probe._path, "{ \"_value\": 2 }" ).has_value() );
    configReload.onConfigFileChanged( makeBatch( FileWatcherAction::Modified, probe._path ) );
    SW_EXPECT_EQUAL( uint32( 2 ), probe._callCount );
    SW_EXPECT_EQUAL( attemptsBefore + 2, pTracker->getAttemptCount( HotReloadKind::Config ) );
    SW_EXPECT_FALSE( pTracker->isStale( HotReloadKind::Config, probe._path.str() ) );

    // 바깥 저장은 기억하지 않는다 — 내용이 같은 바깥 저장도 다시 읽는다. 지운 사건은 읽지 않는다.
    configReload.onConfigFileChanged( makeBatch( FileWatcherAction::Modified, probe._path ) );
    SW_EXPECT_EQUAL( uint32( 3 ), probe._callCount );
    configReload.onConfigFileChanged( makeBatch( FileWatcherAction::Removed, probe._path ) );
    SW_EXPECT_EQUAL( uint32( 3 ), probe._callCount );
}

/** @brief [ConfigHotReloadSubsystemTest] 맡은 곳이 없는 파일은 NotTracked 이고 집계에 적지 않는다 */
SW_TEST_CASE( ConfigHotReloadSubsystemTest, UnhandledFileIsNotRecorded )
{
    HotReloadTrackerSubsystem* const pTracker = engine::findSubsystem<HotReloadTrackerSubsystem>();
    SW_REQUIRE_NOT_NULL( pTracker );
    FileChangeWatcher        fileWatch;
    ConfigHotReloadSubsystem configReload( engine::getSubsystem<ConfigSubsystem>(), fileWatch );
    const AbsolutePath       path = test::makeScratchPath( "unhandled.json" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "{}" ).has_value() );

    const uint32 attemptsBefore = pTracker->getAttemptCount( HotReloadKind::Config );
    SW_EXPECT_TRUE( configReload.reloadChangedFile( path ) == ReloadResult::NotTracked );
    SW_EXPECT_EQUAL( attemptsBefore, pTracker->getAttemptCount( HotReloadKind::Config ) );
}

SW_TEST_FILE_END()
