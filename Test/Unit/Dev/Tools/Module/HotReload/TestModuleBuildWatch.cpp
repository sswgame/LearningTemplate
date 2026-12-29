// ModuleBuildWatchTest — 바깥 빌드의 스탬프와 이 프로세스가 돌린 빌드의 끝을 게임 스레드에 넘기는 차례(nogpu). 폴더 사건은 가짜 감시자로 넣고 스탬프는 케이스 폴더에 쓴다.
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Dev/Tools/FileWatch/FileChangeWatcher.h"
#include "Dev/Tools/Module/HotReload/ModuleBuildWatch.h"

#include "sw/config/ConfigConstants.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/FileWatch/FakeFileWatcher.h"
#include "Unit/Dev/Tools/FileWatch/FileChangeWatcherTestAccess.h"

SW_TEST_FILE_BEGIN( TestModuleBuildWatch )

using namespace sw;

namespace
{
    /** @brief 가짜 감시자를 쓰는 파일 감시 창구와 그 위의 빌드 감시입니다. 조용함 시간은 0 이라 사건이 다음 묶음으로 바로 간다. */
    struct BuildWatchFixture
    {
        vector<FakeFileWatcher*> _listOpen;
        FileChangeWatcher        _fileWatch;
        ModuleBuildWatch         _buildWatch;
        AbsolutePath             _moduleFolder;
        MonotonicNanoseconds     _now{};

        explicit BuildWatchFixture( string_view folderName )
            : _listOpen{}
            , _fileWatch{ SW_DELEGATE_LAMBDA( FileChangeWatcher::CreateWatcherDelegate, [this]()
        { return unique_ptr<FileWatcher>{ make_unique<FakeFileWatcher>( _listOpen ) }; } ),
                          makePolicy() }
            , _buildWatch{ _fileWatch }
            , _moduleFolder{ test::TestRunner::makeScratchPath( folderName ) }
        {
        }

        static FileWatchPolicy makePolicy()
        {
            FileWatchPolicy policy{};
            policy._quietMilliseconds   = 0;
            policy._maxHoldMilliseconds = 1;
            return policy;
        }

        /** @brief 스탬프에 @p token 을 씁니다. */
        [[nodiscard]] bool writeBuildMarker( string_view token ) const
        {
            return FileUtil::writeFile( _moduleFolder.join( config::kFileModuleBuildMarker ), token ).has_value();
        }

        /** @brief 모듈 폴더가 바뀌었다는 사건을 넣고 받는 쪽에 갈 때까지 창구를 돌립니다(첫 스냅숏 짓기, 묶음 훑기, 나눠 주기가 저마다 한 `update` 씩). */
        void notifyFolderChanged()
        {
            _listOpen[0]->push( FileWatcherAction::Modified, config::kFileModuleBuildMarker );
            for ( uint32 round = 0; round < 3; ++round )
            {
                _fileWatch.update( _now );
                FileChangeWatcherTestAccess::waitForScan( _fileWatch );
                _now += Duration::fromMilliseconds( 1 );
            }
            _fileWatch.update( _now );
        }
    };
} // namespace

/** @brief [ModuleBuildWatchTest] 스탬프의 내용이 바뀐 폴더 사건만 바깥 빌드 한 번이다 — 같은 내용을 다시 쓴 사건은 빌드가 아니다 */
SW_TEST_CASE( ModuleBuildWatchTest, StampContentChangeIsOneOutsideBuild )
{
    BuildWatchFixture fixture{ "Modules" };
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( fixture._moduleFolder ).has_value() );
    SW_REQUIRE_TRUE( fixture.writeBuildMarker( "build-1" ) );
    fixture._buildWatch.watchModuleFolder( fixture._moduleFolder );
    SW_REQUIRE_TRUE( fixture._buildWatch.isWatching() );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._listOpen.size() );
    SW_EXPECT_FALSE( fixture._buildWatch.poll()._bRebuiltModulesReady );
    SW_EXPECT_TRUE( fixture._buildWatch.takeBuildFinishedTime() == MonotonicNanoseconds::min() );

    SW_REQUIRE_TRUE( fixture.writeBuildMarker( "build-2" ) );
    fixture.notifyFolderChanged();
    SW_EXPECT_TRUE( fixture._buildWatch.poll()._bRebuiltModulesReady );
    SW_EXPECT_FALSE( fixture._buildWatch.poll()._bRebuiltModulesReady ); // 한 번만 넘긴다
    SW_EXPECT_TRUE( fixture._buildWatch.takeBuildFinishedTime() != MonotonicNanoseconds::min() );
    SW_EXPECT_TRUE( fixture._buildWatch.takeBuildFinishedTime() == MonotonicNanoseconds::min() ); // 꺼내면 빈다

    SW_REQUIRE_TRUE( fixture.writeBuildMarker( "build-2" ) ); // 같은 내용 — 폴더의 다른 파일이 바뀌어도 이 길이다
    fixture.notifyFolderChanged();
    SW_EXPECT_FALSE( fixture._buildWatch.poll()._bRebuiltModulesReady );

    fixture._buildWatch.stopWatching();
    SW_EXPECT_FALSE( fixture._buildWatch.isWatching() );
}

/** @brief [ModuleBuildWatchTest] 이 프로세스의 빌드가 도는 동안 바뀐 스탬프는 그 빌드가 끝난 `poll` 에서 함께 넘긴다 — 반쯤 완성된 모듈 집합을 올리지 않는다 */
SW_TEST_CASE( ModuleBuildWatchTest, OutsideBuildWaitsForTheBuildInProgress )
{
    BuildWatchFixture fixture{ "ModulesBusy" };
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( fixture._moduleFolder ).has_value() );
    SW_REQUIRE_TRUE( fixture.writeBuildMarker( "build-1" ) );
    fixture._buildWatch.watchModuleFolder( fixture._moduleFolder );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._listOpen.size() );

    fixture._buildWatch.notifyBuildStarted();
    SW_REQUIRE_TRUE( fixture.writeBuildMarker( "build-2" ) );
    fixture.notifyFolderChanged();
    const ModuleBuildPoll busy = fixture._buildWatch.poll();
    SW_EXPECT_TRUE( busy._bInProgress );
    SW_EXPECT_FALSE( busy._bFinished );
    SW_EXPECT_FALSE( busy._bRebuiltModulesReady );

    fixture._buildWatch.notifyBuildFinished( true, "SWGame" );
    const ModuleBuildPoll finished = fixture._buildWatch.poll();
    SW_EXPECT_FALSE( finished._bInProgress );
    SW_EXPECT_TRUE( finished._bFinished );
    SW_EXPECT_TRUE( finished._bSucceeded );
    SW_EXPECT_EQUAL( string( "SWGame" ), finished._finishedModuleName );
    SW_EXPECT_TRUE( finished._bRebuiltModulesReady );

    const ModuleBuildPoll idle = fixture._buildWatch.poll();
    SW_EXPECT_FALSE( idle._bFinished );
    SW_EXPECT_FALSE( idle._bRebuiltModulesReady );
    SW_EXPECT_TRUE( idle._finishedModuleName.empty() );
}

/** @brief [ModuleBuildWatchTest] 실패한 빌드는 끝났다고만 넘기고 빌드 끝 시각을 남기지 않는다 — 리로드 대기 구간은 성공한 빌드에서만 잰다 */
SW_TEST_CASE( ModuleBuildWatchTest, FailedBuildLeavesNoFinishedTime )
{
    BuildWatchFixture fixture{ "ModulesFailed" };
    fixture._buildWatch.notifyBuildStarted();
    fixture._buildWatch.notifyBuildFinished( false, "" );
    const ModuleBuildPoll failed = fixture._buildWatch.poll();
    SW_EXPECT_TRUE( failed._bFinished );
    SW_EXPECT_FALSE( failed._bSucceeded );
    SW_EXPECT_TRUE( failed._finishedModuleName.empty() );
    SW_EXPECT_FALSE( failed._bRebuiltModulesReady );
    SW_EXPECT_TRUE( fixture._buildWatch.takeBuildFinishedTime() == MonotonicNanoseconds::min() );
}

/** @brief [ModuleBuildWatchTest] 스탬프가 없던 빌드 트리는 경고만 남기고, 첫 스탬프가 생기면 바깥 빌드로 넘긴다 */
SW_TEST_CASE( ModuleBuildWatchTest, FirstStampAfterAMissingOneIsABuild )
{
    SW_EXPECT_LOG( "ModuleHotReloadManager.MissingOutsideBuildsNot" );
    BuildWatchFixture fixture{ "ModulesUnconfigured" };
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( fixture._moduleFolder ).has_value() );
    fixture._buildWatch.watchModuleFolder( fixture._moduleFolder );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._listOpen.size() );
    SW_EXPECT_FALSE( fixture._buildWatch.poll()._bRebuiltModulesReady );

    SW_REQUIRE_TRUE( fixture.writeBuildMarker( "build-1" ) );
    fixture.notifyFolderChanged();
    SW_EXPECT_TRUE( fixture._buildWatch.poll()._bRebuiltModulesReady );
}

SW_TEST_FILE_END()
