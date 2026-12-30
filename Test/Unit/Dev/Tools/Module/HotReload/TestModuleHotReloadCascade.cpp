// ModuleHotReloadCascadeTest — 연쇄 리로드의 교체 뒤 규칙: 새 이미지가 서지 못하면 옛 이미지로 되돌리고, 되돌리지 못하면 그래프를 막는다. 진 빌드의 낡음은 다음 성공이 푼다(nogpu).
// 실제 모듈 DLL 대신 `IModuleImageSource` 대역이 시스템 라이브러리 둘을 옛 · 새 이미지로 내준다(옛 것과 새 것은 핸들로 가른다).
#include "pch.h"

#include "Core/Container/unordered_map.h"
#include "Core/File/FileUtil.h"
#include "Core/Module/DynamicLibrary.h"
#include "Core/Path/AbsolutePath.h"

#include "Dev/Tools/AssetReload/HotReloadTrackerSubsystem.h"
#include "Dev/Tools/FileWatch/FileChangeWatcher.h"
#include "Dev/Tools/Module/HotReload/DynamicGameModuleLoader.h"
#include "Dev/Tools/Module/HotReload/IModuleImageSource.h"
#include "Dev/Tools/Module/HotReload/IReloadableModuleClient.h"
#include "Dev/Tools/Module/HotReload/ModuleBuildWatch.h"
#include "Dev/Tools/Module/HotReload/ModuleHotReloadManager.h"
#include "Dev/Tools/Module/HotReload/ModuleShadowCopy.h"
#include "Dev/Tools/Module/ModuleLibrary.h"

#include "Engine/Base/CommandletRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/View/FrameViewports.h"
#include "Engine/System/Module/IHostModule.h"
#include "Engine/System/Module/ModuleCatalog.h"

#include "sw/config/ConfigConstants.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/AssetReload/HotReloadTrackerSubsystemTestAccess.h"
#include "Unit/Dev/Tools/Module/HotReload/ModuleShadowCopyTestAccess.h"

SW_TEST_FILE_BEGIN( TestModuleHotReloadCascade )

using namespace sw;

namespace
{
    constexpr const utf8* kBaseModule    = "CascadeProbeBase";
    constexpr const utf8* kUserModule    = "CascadeProbeUser";    ///< `kBaseModule` 에 의존한다
    constexpr const utf8* kLeafModule    = "CascadeProbeLeaf";    ///< `kUserModule` 만 직접 의존으로 적는다
    constexpr const utf8* kFeatureModule = "CascadeProbeFeature"; ///< 적재기가 올리는 개발 기능(GameFrameworkDev 자리)
    constexpr const utf8* kKitModule     = "CascadeProbeKit";     ///< 적재기가 올리는 키트(게임 범위)
    constexpr const utf8* kBuildTarget   = "CascadeProbeTarget";  ///< 모듈이 아닌 빌드 대상(운영의 `EditorAll` 자리)

    /** @brief 이미지 얻기의 대역입니다. 원본은 케이스 폴더의 파일이고, 모듈마다 첫 이미지와 그 뒤 이미지로 서로 다른 시스템 라이브러리를 올린다. */
    class FakeImageSource final : public IModuleImageSource
    {
    public:
        FakeImageSource( const AbsolutePath& folder, vector<string>& listCopiedDependencyName )
            : _folder{ folder }
            , _listCopiedDependencyName{ listCopiedDependencyName }
            , _mapOpenCount{}
        {
        }

        /** @brief @p folder 아래 @p moduleName 원본의 자리입니다. */
        static AbsolutePath makeModulePath( const AbsolutePath& folder, string_view moduleName ) { return folder.join( "Modules" ).join( moduleName ).appendSuffix( ".bin" ); }

        [[nodiscard]] AbsolutePath getModuleFolder() const override { return _folder.join( "Modules" ); }
        [[nodiscard]] AbsolutePath findModulePath( string_view moduleName ) const override { return makeModulePath( _folder, moduleName ); }
        [[nodiscard]] bool         writeShadowCopy( const ShadowCopyParams& params, ShadowCopySerials& inoutSerials, ShadowLibraryNameState& inoutLibraryName, AbsolutePath& outShadowPath ) override
        {
            _listCopiedDependencyName.clear();
            for ( const ShadowCopyParams::ModuleLibrary& dependency : params._listDependencyLibrary )
            {
                _listCopiedDependencyName.push_back( string{ dependency._moduleName } );
            }
            ++inoutSerials._libraryNameGeneration;
            inoutLibraryName._current = ModuleShadowCopyTestAccess::makeCopyName( params._moduleName, inoutSerials._libraryNameGeneration );
            outShadowPath             = _folder.join( "Shadow" ).join( inoutLibraryName._current ).appendSuffix( ".bin" );
            return FileUtil::writeFile( outShadowPath, "shadow" ).has_value();
        }
        [[nodiscard]] ModuleLibrary openLibrary( string_view moduleName, const AbsolutePath& /*libraryPath*/ ) override
        {
            uint32&    openCount = _mapOpenCount[string( moduleName )];
            const bool bFirst    = openCount == 0;
            ++openCount;
#if defined( SW_PLATFORM_WINDOWS )
            const string_view libraryName = bFirst ? "kernel32.dll" : "ntdll.dll";
#elif defined( SW_PLATFORM_LINUX )
            const string_view libraryName = bFirst ? "libc.so.6" : "libm.so.6";
#else
    #error "Unsupported platform"
#endif
            return ModuleLibrary{ moduleName, DynamicLibrary::loadSystem( libraryName ), engine::ModuleAutoRegisterHeads{} };
        }

    private:
        AbsolutePath                  _folder;
        vector<string>&               _listCopiedDependencyName; ///< 마지막 복사본이 이름을 바꿀 의존(`ShadowCopyParams::_listDependencyLibrary`)
        unordered_map<string, uint32> _mapOpenCount;
    };

    /** @brief 불린 차례를 적고, 청한 수만큼 시작에 지는 모듈 주인입니다. */
    class RecordingReloadClient final : public IReloadableModuleClient
    {
    public:
        RecordingReloadClient( string_view name, vector<string>& listEvent )
            : _name{ name }
            , _listEvent{ listEvent }
            , _startedLibrary{}
            , _failingStartCount{ 0 }
        {
        }

        void               setFailingStartCount( uint32 count ) { _failingStartCount = count; }
        DynamicLibraryView getStartedLibrary() const { return _startedLibrary; }

        void onBeforeReload() override
        {
            record( ".before" );
            _startedLibrary = DynamicLibraryView{};
        }
        [[nodiscard]] expected<void> onAfterReload( DynamicLibraryView library ) override
        {
            record( ".after" );
            if ( _failingStartCount > 0 )
            {
                --_failingStartCount;
                return sw::unexpected( Error{ Error::Type::ExternalFailure, "probe refused to start" } );
            }
            _startedLibrary = library;
            return {};
        }
        void               onReloadFault( uint32 /*faultCode*/ ) override { record( ".fault" ); }
        [[nodiscard]] bool isLibraryUsable( DynamicLibraryView /*library*/ ) const override { return true; }

    private:
        /** @brief 이름 뒤에 @p event 를 붙여 적습니다. */
        void record( string_view event )
        {
            string text{ _name };
            text.append( event );
            _listEvent.push_back( std::move( text ) );
        }

    private:
        string             _name;
        vector<string>&    _listEvent;
        DynamicLibraryView _startedLibrary; ///< 지금 인스턴스가 선 이미지(서지 않았으면 빈 뷰)
        uint32             _failingStartCount;
    };

    /** @brief 게임 범위를 내린 수만 세는 루프입니다. 적재기의 리로드 길은 나머지를 부르지 않는다. */
    class CountingHostLoop final : public IHostLoop
    {
    public:
        CountingHostLoop()
            : _frameState{}
            , _views{}
            , _gameSuspendCount{ 0 }
        {
        }

        uint32 getGameSuspendCount() const { return _gameSuspendCount; }

        [[nodiscard]] bool           restartGame( const GameInstanceEndedDelegate& /*onInstanceEnded*/ ) override { return false; }
        void                         suspendModules( ModuleScope /*scope*/, bool /*bReleaseAPITable*/, FlushReason /*reason*/ ) override { ++_gameSuspendCount; }
        void                         relinkModuleSubsystems( void ( * /*registerService*/ )( const ISubsystemLocator* pService ), unique_ptr<SubsystemCollection>& /*inoutServices*/, bool /*bGameModule*/ ) const override {}
        ModuleFrameState&            getMutableFrameState() override { return _frameState; }
        FrameViewports&              getMutableViews() override { return _views; }
        RHI*                         getRHI() const override { return nullptr; }
        GenericWindow*               getWindow() const override { return nullptr; }
        void                         waitRenderThreadIdle() override {}
        void                         flushRenderWorkers( FlushReason /*reason*/ ) override {}
        [[nodiscard]] expected<void> onAfterGameReload( DynamicLibraryView /*library*/ ) override { return {}; }
        void                         onGameReloadFault( uint32 /*faultCode*/ ) override {}
        [[nodiscard]] bool           suspendGameForReload() override
        {
            ++_gameSuspendCount;
            return true;
        }

    private:
        ModuleFrameState _frameState;
        FrameViewports   _views;
        uint32           _gameSuspendCount;
    };

    HotReloadTrackerSubsystem& requireTracker()
    {
        HotReloadTrackerSubsystem* const pTracker = engine::EngineScopeUtil::findSubsystem<HotReloadTrackerSubsystem>();
        SW_EXPECT_TRUE( pTracker != nullptr ); // 테스트 호스트가 늘 세운다
        return *pTracker;
    }

    void flushNothing()
    {
    }

    /** @brief 모듈 둘(User 가 Base 에 의존)을 올린 매니저입니다. 엔진의 리로드 집계는 앞뒤로 비운다(케이스 순서는 섞인다). */
    struct CascadeFixture
    {
        AbsolutePath               _folder;
        string                     _baseText;
        vector<string>             _listEvent;
        vector<string>             _listCopiedDependencyName;
        RecordingReloadClient      _baseClient;
        RecordingReloadClient      _userClient;
        FileChangeWatcher          _fileWatch;
        ModuleHotReloadManager     _manager;
        HotReloadTrackerSubsystem& _tracker;

        CascadeFixture()
            : _folder{ test::TestRunner::makeScratchPath( "ReloadCascade" ) }
            , _baseText{ "base" }
            , _listEvent{}
            , _listCopiedDependencyName{}
            , _baseClient{ "Base", _listEvent }
            , _userClient{ "User", _listEvent }
            , _fileWatch{}
            , _manager{ _fileWatch, ModuleOpenMode::ShadowCopy, make_unique<FakeImageSource>( _folder, _listCopiedDependencyName ) }
            , _tracker{ requireTracker() }
        {
            _manager.rebindFlushWorkers( SW_DELEGATE_FUNCTION( ModuleHotReloadManager::FlushWorkersDelegate, flushNothing ) );
            _tracker.clear();
            // 빌드 스탬프가 없으면 첫 등록이 구성하지 않은 빌드 트리로 보고 경고한다
            SW_REQUIRE_TRUE( FileUtil::writeFile( _folder.join( "Modules" ).join( config::kFileModuleBuildMarker ), "stamp" ).has_value() );
            SW_REQUIRE_TRUE( FileUtil::writeFile( FakeImageSource::makeModulePath( _folder, kBaseModule ), _baseText ).has_value() );
            SW_REQUIRE_TRUE( FileUtil::writeFile( FakeImageSource::makeModulePath( _folder, kUserModule ), "user" ).has_value() );
            SW_REQUIRE_TRUE( _manager.registerModule( kBaseModule ) );
            SW_REQUIRE_TRUE( _manager.registerModule( kUserModule, { kBaseModule } ) );
            // 운영처럼 올린 뒤에 주인을 건다. 첫 시작은 `runAfterReload` 다.
            _manager.rebindModuleClient( kBaseModule, _baseClient );
            _manager.rebindModuleClient( kUserModule, _userClient );
        }
        ~CascadeFixture() { _tracker.clear(); }
        CascadeFixture( const CascadeFixture& )            = delete;
        CascadeFixture& operator=( const CascadeFixture& ) = delete;

        /** @brief 두 모듈을 처음 세우고 적힌 차례를 비웁니다. */
        void startModules()
        {
            SW_REQUIRE_TRUE( _manager.runAfterReload( kBaseModule ) );
            SW_REQUIRE_TRUE( _manager.runAfterReload( kUserModule ) );
            _listEvent.clear();
        }
        /** @brief Base 원본을 다시 쓴 것처럼 크기를 바꿉니다(도장이 달라진다). */
        void rewriteBase()
        {
            _baseText.append( "+" );
            SW_REQUIRE_TRUE( FileUtil::writeFile( FakeImageSource::makeModulePath( _folder, kBaseModule ), _baseText ).has_value() );
        }
        /** @brief 빌드 하나를 끝내고 매니저를 한 번 돌립니다. */
        void finishBuild( bool bSucceeded )
        {
            _manager.getBuildWatch().notifyBuildStarted();
            _manager.getBuildWatch().notifyBuildFinished( bSucceeded, kBuildTarget );
            _manager.update();
        }
    };
} // namespace

/** @brief [ModuleHotReloadCascadeTest] 원본이 바뀐 모듈과 그것에 의존하는 모듈이 의존 순서로 새 이미지로 바뀌고, 성공 수 · 끝난 수가 함께 오른다 */
SW_TEST_CASE( ModuleHotReloadCascadeTest, DependentsMoveToTheNewImages )
{
    CascadeFixture fixture;
    fixture.startModules();
    const DynamicLibraryView oldBase = fixture._manager.getModuleHandle( kBaseModule );
    const DynamicLibraryView oldUser = fixture._manager.getModuleHandle( kUserModule );
    SW_EXPECT_TRUE( fixture._baseClient.getStartedLibrary() == oldBase );

    fixture.rewriteBase();
    fixture.finishBuild( true );
    const vector<string> listExpected{ "Base.before", "Base.after", "User.before", "User.after" };
    SW_EXPECT_TRUE( fixture._listEvent == listExpected );
    SW_EXPECT_FALSE( fixture._manager.getModuleHandle( kBaseModule ) == oldBase );
    SW_EXPECT_FALSE( fixture._manager.getModuleHandle( kUserModule ) == oldUser );
    SW_EXPECT_TRUE( fixture._userClient.getStartedLibrary() == fixture._manager.getModuleHandle( kUserModule ) );
    SW_EXPECT_EQUAL( 1u, fixture._manager.getCompletedReloadCount() );
    SW_EXPECT_EQUAL( 1u, fixture._manager.getFinishedReloadCount() );
    SW_EXPECT_FALSE( HotReloadTrackerSubsystemTestAccess::isStale( fixture._tracker, HotReloadType::Module, kBaseModule ) );
}

/**
 * @brief [ModuleHotReloadCascadeTest] 매니페스트 종류가 개발 기능인 모듈은 적재기가 리로드 대상으로 올리고, 그 원본만 바뀌면 키트와 게임을 내리지 않고 혼자 바뀐다
 * @details 결함: GameFrameworkDev 의 종류가 `GameFramework` 라 내리지 않는 공용 모듈로 올라가 고쳐 빌드해도 다시 읽히지 않았다. 실제 모듈 이름으로 대역을 올리면
 *          내릴 때 그 이름의 등록이 걷히므로, 이 빌드의 표에서는 종류만 보고 올리기는 탐침 이름으로 본다.
 */
SW_TEST_CASE( ModuleHotReloadCascadeTest, DevFeatureReloadsAlone )
{
    ModuleCatalog buildCatalog;
    SW_REQUIRE_TRUE( buildCatalog.parseTable( ModuleCatalog::getBuildTableText(), {} ).has_value() );
    const ModuleManifest* const pGameFrameworkDev = buildCatalog.findManifest( "GameFrameworkDev" );
    SW_REQUIRE_NOT_NULL( pGameFrameworkDev );
    SW_EXPECT_TRUE( pGameFrameworkDev->_type == ModuleType::DevFeature );

    CascadeFixture     fixture;
    const AbsolutePath featurePath = FakeImageSource::makeModulePath( fixture._folder, kFeatureModule );
    SW_REQUIRE_TRUE( FileUtil::writeFile( featurePath, "feature" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( FakeImageSource::makeModulePath( fixture._folder, kKitModule ), "kit" ).has_value() );
    // 둘이 함께 의존하는 `CascadeProbeShared` 는 매니저가 올리지 않은 공용 모듈(GameFramework) 자리다
    ModuleCatalog catalog;
    SW_REQUIRE_TRUE( catalog.parseTable( "module\tCascadeProbeFeature\tDevFeature\t1.0.0\t1\t-\tCascadeProbeShared\t\t\t\n"
                                         "module\tCascadeProbeKit\tKit\t1.0.0\t1\t-\tCascadeProbeShared\t\t\t\n",
                                         {} )
                         .has_value() );
    ModuleResolution resolution;
    resolution._listLoadOrder = { kFeatureModule, kKitModule };

    CountingHostLoop        loop;
    DynamicGameModuleLoader loader{ loop, fixture._manager };
    SW_REQUIRE_TRUE( loader.loadModuleLibraries( catalog, resolution ) );
    const DynamicLibraryView oldFeature = loader.getLoadedModuleHandle( kFeatureModule );
    const DynamicLibraryView oldKit     = loader.getLoadedModuleHandle( kKitModule );
    SW_REQUIRE_TRUE( oldFeature.isValid() ); // 공용 모듈로 올랐으면 매니저에 핸들이 없다

    SW_REQUIRE_TRUE( FileUtil::writeFile( featurePath, "feature+" ).has_value() );
    fixture.finishBuild( true );
    SW_EXPECT_EQUAL( 1u, fixture._manager.getCompletedReloadCount() );
    SW_EXPECT_FALSE( loader.getLoadedModuleHandle( kFeatureModule ) == oldFeature );
    SW_EXPECT_TRUE( loader.getLoadedModuleHandle( kKitModule ) == oldKit );
    SW_EXPECT_EQUAL( 0u, loop.getGameSuspendCount() );
}

/** @brief [ModuleHotReloadCascadeTest] 갈아 끼운 주인 창구는 앞 창구를 떼는 호출에 지워지지 않고, 자기를 떼는 호출에만 빈다 */
SW_TEST_CASE( ModuleHotReloadCascadeTest, UnregisteringAReplacedClientKeepsTheNewOne )
{
    CascadeFixture        fixture;
    RecordingReloadClient replacement{ "Replacement", fixture._listEvent };
    fixture._manager.rebindModuleClient( kBaseModule, replacement );
    fixture._manager.unregisterModuleClient( kBaseModule, fixture._baseClient );
    SW_REQUIRE_TRUE( fixture._manager.runAfterReload( kBaseModule ) );
    SW_EXPECT_TRUE( fixture._listEvent == vector<string>{ "Replacement.after" } );

    fixture._manager.unregisterModuleClient( kBaseModule, replacement );
    fixture._listEvent.clear();
    SW_REQUIRE_TRUE( fixture._manager.runAfterReload( kBaseModule ) );
    SW_EXPECT_TRUE( fixture._listEvent.empty() );
}

/**
 * @brief [ModuleHotReloadCascadeTest] 직접 의존만 적어 등록한 모듈의 복사본도 의존의 의존까지 이름을 바꿀 의존으로 받는다
 * @details 결함: 바탕 키트를 상속한 규칙 키트의 클라이언트가 바탕 키트를 import 했는데, 매니페스트에 없다고 복사본을 거절해 기동이 멈췄다.
 */
SW_TEST_CASE( ModuleHotReloadCascadeTest, DependenciesOfDependenciesAreDependencies )
{
    CascadeFixture fixture;
    SW_REQUIRE_TRUE( FileUtil::writeFile( FakeImageSource::makeModulePath( fixture._folder, kLeafModule ), "leaf" ).has_value() );
    SW_REQUIRE_TRUE( fixture._manager.registerModule( kLeafModule, { kUserModule } ) );
    const vector<string> listExpected{ kUserModule, kBaseModule };
    SW_EXPECT_TRUE( fixture._listCopiedDependencyName == listExpected );
}

/**
 * @brief [ModuleHotReloadCascadeTest] 뒤 모듈이 새 이미지에서 서지 못하면 앞서 바꾼 모듈까지 옛 이미지로 되돌려 다시 세우고, 그래프는 살아 다음 빌드가 올린다
 * @details 결함: 교체 뒤 실패는 곧 그래프 막기였다. 고쳐서 다시 빌드해도 프로세스를 다시 시작하기 전에는 아무것도 올라오지 않았다.
 */
SW_TEST_CASE( ModuleHotReloadCascadeTest, AFailedStartRollsTheWholeCascadeBack )
{
    CascadeFixture fixture;
    fixture.startModules();
    const DynamicLibraryView oldBase = fixture._manager.getModuleHandle( kBaseModule );
    const DynamicLibraryView oldUser = fixture._manager.getModuleHandle( kUserModule );

    fixture._userClient.setFailingStartCount( 1 );
    fixture.rewriteBase();
    SW_EXPECT_LOG( "ModuleHotReloadManager.CascadeCommitFailedAborting" );
    SW_EXPECT_LOG( "ModuleHotReloadManager.CascadeRolledBack" );
    fixture.finishBuild( true );
    const vector<string> listExpected{ "Base.before", "Base.after", "User.before", "User.after", "User.before", "Base.before", "Base.after", "User.after" };
    SW_EXPECT_TRUE( fixture._listEvent == listExpected );
    SW_EXPECT_TRUE( fixture._manager.getModuleHandle( kBaseModule ) == oldBase );
    SW_EXPECT_TRUE( fixture._manager.getModuleHandle( kUserModule ) == oldUser );
    SW_EXPECT_TRUE( fixture._baseClient.getStartedLibrary() == oldBase );
    SW_EXPECT_TRUE( fixture._userClient.getStartedLibrary() == oldUser );
    SW_EXPECT_FALSE( fixture._manager.isGraphBroken() );
    SW_EXPECT_EQUAL( 0u, fixture._manager.getCompletedReloadCount() );
    SW_EXPECT_EQUAL( 1u, fixture._manager.getFinishedReloadCount() ); // 예약한 쪽이 영영 기다리지 않는다
    SW_REQUIRE_TRUE( HotReloadTrackerSubsystemTestAccess::isStale( fixture._tracker, HotReloadType::Module, kUserModule ) );
    for ( const HotReloadTrackerEntry& entry : HotReloadTrackerSubsystemTestAccess::copyEntries( fixture._tracker ) )
    {
        SW_EXPECT_TRUE( entry._reason.find( "probe refused to start" ) != string::npos );
    }

    fixture._manager.update(); // 진 원본을 저절로 되풀이하지 않는다
    SW_EXPECT_EQUAL( 1u, fixture._manager.getFinishedReloadCount() );

    fixture.rewriteBase(); // 고쳐서 다시 빌드했다
    fixture.finishBuild( true );
    SW_EXPECT_EQUAL( 1u, fixture._manager.getCompletedReloadCount() );
    SW_EXPECT_FALSE( fixture._manager.getModuleHandle( kUserModule ) == oldUser );
    SW_EXPECT_FALSE( HotReloadTrackerSubsystemTestAccess::isStale( fixture._tracker, HotReloadType::Module, kUserModule ) );
}

/** @brief [ModuleHotReloadCascadeTest] 앞 모듈이 지면 아직 바꾸지 않은 뒤 모듈의 새 이미지는 버리고, 배치 직전에 내린 뒤 모듈도 옛 이미지로 다시 세운다 */
SW_TEST_CASE( ModuleHotReloadCascadeTest, AnUntouchedDependentIsRestartedOnItsOldImage )
{
    CascadeFixture fixture;
    fixture.startModules();
    const DynamicLibraryView oldBase = fixture._manager.getModuleHandle( kBaseModule );
    const DynamicLibraryView oldUser = fixture._manager.getModuleHandle( kUserModule );

    fixture._baseClient.setFailingStartCount( 1 );
    fixture.rewriteBase();
    SW_EXPECT_LOG( "ModuleHotReloadManager.CascadeCommitFailedAborting" );
    SW_EXPECT_LOG( "ModuleHotReloadManager.CascadeRolledBack" );
    fixture.finishBuild( true );
    const vector<string> listExpected{ "Base.before", "Base.after", "User.before", "Base.before", "Base.after", "User.after" };
    SW_EXPECT_TRUE( fixture._listEvent == listExpected );
    SW_EXPECT_TRUE( fixture._baseClient.getStartedLibrary() == oldBase );
    SW_EXPECT_TRUE( fixture._userClient.getStartedLibrary() == oldUser );
    SW_EXPECT_FALSE( fixture._manager.isGraphBroken() );
}

/**
 * @brief [ModuleHotReloadCascadeTest] 옛 이미지도 다시 서지 못하면 그래프를 막는다. 막힌 뒤의 변경은 대기로 남지 않고 실패로 알려진다
 * @details 결함: 막힌 그래프는 예약을 말없이 쌓아 두어, 예약한 쪽은 끝나지 않는 대기를 보고 집계는 새 코드가 도는 것처럼 보였다.
 */
SW_TEST_CASE( ModuleHotReloadCascadeTest, AFailedRestoreBreaksTheGraphAndLaterChangesAreRefused )
{
    CascadeFixture fixture;
    fixture.startModules();

    fixture._userClient.setFailingStartCount( 2 );
    fixture.rewriteBase();
    SW_EXPECT_LOG( "ModuleHotReloadManager.CascadeCommitFailedAborting" );
    SW_EXPECT_LOG( "ModuleHotReloadManager.ModuleNotRestored" );
    SW_EXPECT_LOG( "ModuleHotReloadManager.ReloadGraphBrokenRestart2" );
    fixture.finishBuild( true );
    SW_EXPECT_TRUE( fixture._manager.isGraphBroken() );
    SW_EXPECT_EQUAL( 1u, fixture._manager.getFinishedReloadCount() );

    fixture._tracker.clear();
    fixture._listEvent.clear();
    fixture.rewriteBase();
    SW_EXPECT_LOG( "ModuleHotReloadManager.ReloadGraphBrokenRestart" );
    fixture.finishBuild( true );
    SW_EXPECT_TRUE( fixture._listEvent.empty() );
    SW_EXPECT_TRUE( HotReloadTrackerSubsystemTestAccess::isStale( fixture._tracker, HotReloadType::Module, kBaseModule ) );
    SW_EXPECT_EQUAL( 2u, fixture._manager.getFinishedReloadCount() );
    SW_EXPECT_EQUAL( 0u, fixture._manager.getCompletedReloadCount() );
}

/** @brief [ModuleHotReloadCascadeTest] 첫 시작의 실패는 까닭을 남기고 false 일 뿐 그래프를 막지 않는다. 돌아갈 옛 이미지가 없어 부른 쪽이 정한다 */
SW_TEST_CASE( ModuleHotReloadCascadeTest, AFailedFirstStartKeepsTheGraph )
{
    CascadeFixture fixture;
    fixture._baseClient.setFailingStartCount( 1 );
    SW_EXPECT_LOG( "ModuleHotReloadManager.ModuleNotStarted" );
    SW_EXPECT_FALSE( fixture._manager.runAfterReload( kBaseModule ) );
    SW_EXPECT_FALSE( fixture._manager.isGraphBroken() );
    SW_EXPECT_TRUE( fixture._manager.runAfterReload( kBaseModule ) );
}

/**
 * @brief [ModuleHotReloadCascadeTest] 모듈이 아닌 대상의 진 빌드가 남긴 낡음은, 바뀐 모듈이 없어 연쇄가 오지 않아도 다음 성공한 빌드가 푼다
 * @details 결함: 낡음은 그 이름의 연쇄만 풀었다. `EditorAll` 처럼 모듈이 아닌 이름은 연쇄가 오지 않아 `reload.status` 에 끝까지 낡음으로 남았다.
 */
SW_TEST_CASE( ModuleHotReloadCascadeTest, ASucceedingBuildClearsTheFailedTarget )
{
    CascadeFixture fixture;
    fixture.startModules();
    fixture.finishBuild( false );
    SW_EXPECT_TRUE( HotReloadTrackerSubsystemTestAccess::isStale( fixture._tracker, HotReloadType::Module, kBuildTarget ) );

    fixture.finishBuild( true );
    SW_EXPECT_FALSE( HotReloadTrackerSubsystemTestAccess::isStale( fixture._tracker, HotReloadType::Module, kBuildTarget ) );
    SW_EXPECT_TRUE( fixture._listEvent.empty() ); // 바뀐 모듈이 없다
    SW_EXPECT_EQUAL( 0u, fixture._manager.getFinishedReloadCount() );
}

SW_TEST_FILE_END()
