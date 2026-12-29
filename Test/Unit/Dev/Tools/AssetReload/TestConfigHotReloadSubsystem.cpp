// ConfigHotReloadSubsystemTest — 설정 리로드의 결과는 입구 하나가 집계에 적고, 저장한 쪽이 반영한 내용의 감시 사건은 다시 읽지 않는다(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/PathUtil.h"

#include "Dev/Tools/AssetReload/ConfigHotReloadSubsystem.h"
#include "Dev/Tools/AssetReload/HotReloadTrackerSubsystem.h"
#include "Dev/Tools/FileWatch/FileChangeWatcher.h"
#include "Dev/Tools/FileWatch/FileWatcher.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/System/Config/ConfigSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/AssetReload/HotReloadTrackerSubsystemTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestConfigHotReloadSubsystem )

using namespace sw;

namespace
{
    /** @struct ConfigHotReloadSubsystemTestAccess @brief `ConfigHotReloadSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ConfigHotReloadSubsystemTestAccess
    {
        static constexpr const utf8* kOnConfigFileChanged = "onConfigFileChanged";

        static void onConfigFileChanged( ConfigHotReloadSubsystem& self, const vector<FileChangeEvent>& listEvent ) { test::ReflectedMethod<void( const vector<FileChangeEvent>& )>::call( self, kOnConfigFileChanged, listEvent ); }
    };

    ConfigSubsystem& requireConfig()
    {
        ConfigSubsystem* const pConfig = engine::EngineScopeUtil::findSubsystem<ConfigSubsystem>(); // 정적 칸이 없는 기동 범위 서브시스템이다
        SW_EXPECT_TRUE( pConfig != nullptr ); // 테스트 호스트가 늘 세운다
        return *pConfig;
    }

    /** @brief 파일 하나를 맡는 처리기입니다 — 부른 횟수를 세고 정해 둔 결과를 돌려준다(편집기 도구 기본값 처리기의 모양). */
    struct CountingConfigReloadHandler
    {
        AbsolutePath _path;
        ReloadResult _result{ ReloadResult::Reloaded };
        uint32       _callCount{ 0 };
        string       _outsideText; ///< 비어 있지 않으면 다음 부름이 끝나기 전에 바깥 도구가 이 글을 쓴다(한 번)

        ReloadResult reload( string_view fullPath )
        {
            if ( PathUtil::isSameDiskPath( _path.str(), fullPath ) == false )
                return ReloadResult::NotTracked;
            ++_callCount;
            if ( _outsideText.empty() == false )
            {
                SW_EXPECT_TRUE( FileUtil::writeFile( _path, _outsideText ).has_value() );
                _outsideText.clear();
            }
            return _result;
        }
    };

    /** @brief @p path 의 감시 사건 하나짜리 묶음입니다(감시 폴더는 부모, 이름은 잎 — `FileWatcher::pushChange` 의 모양). */
    vector<FileChangeEvent> makeBatch( FileWatcherAction action, const AbsolutePath& path )
    {
        vector<FileChangeEvent> listEvent;
        listEvent.push_back( FileChangeEvent{ action, path.getParent().str(), string( PathUtil::getFileNamePart( path.str() ) ) } );
        return listEvent;
    }
} // namespace

/**
 * @brief [ConfigHotReloadSubsystemTest] 저장한 쪽의 부름이 결과를 집계에 적고, 그 저장의 감시 사건(같은 내용)은 다시 읽지 않는다. 바깥에서 내용이 바뀌면 감시 길이 다시 읽어 낡음을 푼다
 * @details 결함: 결과 적기가 감시 길에만 있어 설정 화면의 저장은 감시 사건이 와야(같은 파일을 한 번 더 읽고서야) 집계에 보였고, `Config/` 밖의 파일 · 감시가 꺼진 호스트의 저장은 적히지 않았다.
 */
SW_TEST_CASE( ConfigHotReloadSubsystemTest, SavedFileIsRecordedOnceAndItsWatchEchoIsSkipped )
{
    HotReloadTrackerSubsystem* const pTracker = engine::EngineScopeUtil::findSubsystem<HotReloadTrackerSubsystem>();
    SW_REQUIRE_NOT_NULL( pTracker );
    FileChangeWatcher        fileWatch;
    ConfigHotReloadSubsystem configReload( requireConfig(), fileWatch );
    CountingConfigReloadHandler        reloadHandler;
    reloadHandler._path = test::TestRunner::makeScratchPath( "probe.json" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( reloadHandler._path, "{ \"_value\": 1 }" ).has_value() );
    const Subscription handler = configReload.registerFileHandler( SW_DELEGATE_METHOD( ConfigFileReloadDelegate, &CountingConfigReloadHandler::reload, &reloadHandler ) );

    // 저장한 쪽의 부름: 감시 사건 없이도 실패가 집계에 낡음으로 남는다.
    const uint32 attemptsBefore = pTracker->getAttemptCount( HotReloadType::Config );
    reloadHandler._result               = ReloadResult::Failed;
    SW_EXPECT_LOG( "ConfigReload.ConfigReloadKeptPrevious" );
    SW_EXPECT_TRUE( configReload.reloadChangedFile( reloadHandler._path ) == ReloadResult::Failed );
    SW_EXPECT_EQUAL( uint32( 1 ), reloadHandler._callCount );
    SW_EXPECT_EQUAL( attemptsBefore + 1, pTracker->getAttemptCount( HotReloadType::Config ) );
    SW_EXPECT_TRUE( HotReloadTrackerSubsystemTestAccess::isStale( *pTracker, HotReloadType::Config, reloadHandler._path.str() ) );

    // 그 저장의 감시 사건: 내용이 그대로라 다시 읽지 않고 다시 적지 않는다.
    ConfigHotReloadSubsystemTestAccess::onConfigFileChanged( configReload, makeBatch( FileWatcherAction::Modified, reloadHandler._path ) );
    SW_EXPECT_EQUAL( uint32( 1 ), reloadHandler._callCount );
    SW_EXPECT_EQUAL( attemptsBefore + 1, pTracker->getAttemptCount( HotReloadType::Config ) );

    // 바깥에서 고쳐 저장하면 감시 길이 다시 읽고 낡음이 풀린다.
    reloadHandler._result = ReloadResult::Reloaded;
    SW_REQUIRE_TRUE( FileUtil::writeFile( reloadHandler._path, "{ \"_value\": 2 }" ).has_value() );
    ConfigHotReloadSubsystemTestAccess::onConfigFileChanged( configReload, makeBatch( FileWatcherAction::Modified, reloadHandler._path ) );
    SW_EXPECT_EQUAL( uint32( 2 ), reloadHandler._callCount );
    SW_EXPECT_EQUAL( attemptsBefore + 2, pTracker->getAttemptCount( HotReloadType::Config ) );
    SW_EXPECT_FALSE( HotReloadTrackerSubsystemTestAccess::isStale( *pTracker, HotReloadType::Config, reloadHandler._path.str() ) );

    // 바깥 저장은 기억하지 않는다 — 내용이 같은 바깥 저장도 다시 읽는다. 지운 사건은 읽지 않는다.
    ConfigHotReloadSubsystemTestAccess::onConfigFileChanged( configReload, makeBatch( FileWatcherAction::Modified, reloadHandler._path ) );
    SW_EXPECT_EQUAL( uint32( 3 ), reloadHandler._callCount );
    ConfigHotReloadSubsystemTestAccess::onConfigFileChanged( configReload, makeBatch( FileWatcherAction::Removed, reloadHandler._path ) );
    SW_EXPECT_EQUAL( uint32( 3 ), reloadHandler._callCount );
}

/**
 * @brief [ConfigHotReloadSubsystemTest] 저장한 쪽이 다시 읽는 동안 바깥 도구가 쓴 내용은 반영했다고 기억하지 않는다 — 그 쓰기의 감시 사건이 다시 읽는다
 * @details 결함: 다시 읽은 뒤에 내용 해시를 구해, 읽지 않은 내용을 반영했다고 기억하고 그 감시 사건을 건너뛰었다.
 */
SW_TEST_CASE( ConfigHotReloadSubsystemTest, OutsideWriteDuringTheReloadIsReadAgain )
{
    FileChangeWatcher        fileWatch;
    ConfigHotReloadSubsystem configReload( requireConfig(), fileWatch );
    CountingConfigReloadHandler        reloadHandler;
    reloadHandler._path        = test::TestRunner::makeScratchPath( "raced.json" );
    reloadHandler._outsideText = "{ \"_value\": 2 }";
    SW_REQUIRE_TRUE( FileUtil::writeFile( reloadHandler._path, "{ \"_value\": 1 }" ).has_value() );
    const Subscription handler = configReload.registerFileHandler( SW_DELEGATE_METHOD( ConfigFileReloadDelegate, &CountingConfigReloadHandler::reload, &reloadHandler ) );

    SW_EXPECT_TRUE( configReload.reloadChangedFile( reloadHandler._path ) == ReloadResult::Reloaded );
    SW_EXPECT_EQUAL( uint32( 1 ), reloadHandler._callCount );
    ConfigHotReloadSubsystemTestAccess::onConfigFileChanged( configReload, makeBatch( FileWatcherAction::Modified, reloadHandler._path ) );
    SW_EXPECT_EQUAL( uint32( 2 ), reloadHandler._callCount );
}

/** @brief [ConfigHotReloadSubsystemTest] 저장이 진 뒤 바깥에서 같은 내용으로 다시 저장하면 다시 읽는다 — 원인이 다른 파일에서 풀렸을 수 있다 */
SW_TEST_CASE( ConfigHotReloadSubsystemTest, OutsideSaveOfTheSameContentIsReadAgain )
{
    FileChangeWatcher        fileWatch;
    ConfigHotReloadSubsystem configReload( requireConfig(), fileWatch );
    CountingConfigReloadHandler        reloadHandler;
    reloadHandler._path   = test::TestRunner::makeScratchPath( "resaved.json" );
    reloadHandler._result = ReloadResult::Failed;
    SW_REQUIRE_TRUE( FileUtil::writeFile( reloadHandler._path, "{ \"_value\": 1 }" ).has_value() );
    const Subscription handler = configReload.registerFileHandler( SW_DELEGATE_METHOD( ConfigFileReloadDelegate, &CountingConfigReloadHandler::reload, &reloadHandler ) );
    SW_EXPECT_LOG( "ConfigReload.ConfigReloadKeptPrevious" );
    SW_EXPECT_TRUE( configReload.reloadChangedFile( reloadHandler._path ) == ReloadResult::Failed );

    // 파일 시각은 OS 시계의 눈금으로 적힌다 — 같은 눈금 안의 다시 쓰기는 같은 파일로 보이므로 시각이 넘어갈 때까지 쓴다.
    FileStat savedStat{};
    FileStat currentStat{};
    SW_REQUIRE_TRUE( FileUtil::tryGetFileStat( reloadHandler._path, savedStat ) );
    do
    {
        SW_REQUIRE_TRUE( FileUtil::writeFile( reloadHandler._path, "{ \"_value\": 1 }" ).has_value() );
        SW_REQUIRE_TRUE( FileUtil::tryGetFileStat( reloadHandler._path, currentStat ) );
    } while ( currentStat == savedStat );

    reloadHandler._result = ReloadResult::Reloaded;
    ConfigHotReloadSubsystemTestAccess::onConfigFileChanged( configReload, makeBatch( FileWatcherAction::Modified, reloadHandler._path ) );
    SW_EXPECT_EQUAL( uint32( 2 ), reloadHandler._callCount );
}

/** @brief [ConfigHotReloadSubsystemTest] 맡은 곳이 없는 파일은 NotTracked 이고 집계에 적지 않는다 */
SW_TEST_CASE( ConfigHotReloadSubsystemTest, UnhandledFileIsNotRecorded )
{
    HotReloadTrackerSubsystem* const pTracker = engine::EngineScopeUtil::findSubsystem<HotReloadTrackerSubsystem>();
    SW_REQUIRE_NOT_NULL( pTracker );
    FileChangeWatcher        fileWatch;
    ConfigHotReloadSubsystem configReload( requireConfig(), fileWatch );
    const AbsolutePath       path = test::TestRunner::makeScratchPath( "unhandled.json" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "{}" ).has_value() );

    const uint32 attemptsBefore = pTracker->getAttemptCount( HotReloadType::Config );
    SW_EXPECT_TRUE( configReload.reloadChangedFile( path ) == ReloadResult::NotTracked );
    SW_EXPECT_EQUAL( attemptsBefore, pTracker->getAttemptCount( HotReloadType::Config ) );
}

SW_TEST_FILE_END()
