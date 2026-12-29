// ModuleHotReloadLogicTest — 핫 리로드의 파일 없이 도는 규칙: 모듈 의존 그래프(의존하는 쪽 모으기 · 순서 · 순환), 섀도 복사본 자리 · 치우기(nogpu).
// App 이 GameHost 를 통째로 링크해 이 등록이 남는다(`Source/Host/App/CMakeLists.txt` 의 `sw_link_whole_archive_internal`) — Server 는 이 스위트를 돌리지 않는다.
#include "pch.h"

#include "Core/Concurrency/StopToken.h"
#include "Core/Concurrency/thread.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Module/DynamicLibrary.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/FileWatch/FileChangeWatcher.h"
#include "Dev/Tools/Module/HotReload/BuiltModuleImageSource.h"
#include "Dev/Tools/Module/HotReload/DeferredLibraryUnloadQueue.h"
#include "Dev/Tools/Module/HotReload/ModuleBuildWatch.h"
#include "Dev/Tools/Module/HotReload/ModuleCompiler.h"
#include "Dev/Tools/Module/HotReload/ModuleDependencyOrder.h"
#include "Dev/Tools/Module/HotReload/ModuleHotReloadManager.h"
#include "Dev/Tools/Module/HotReload/ModuleShadowCopy.h"

#include "Engine/Base/CommandletRegistration.h"
#include "Engine/System/Config/GameSelection.h"

#include "sw/config/ConfigConstants.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Dev/Tools/Module/HotReload/ModuleShadowCopyTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestModuleHotReloadLogic )

using namespace sw;

namespace
{
    /** @struct ModuleCompilerTestAccess @brief `ModuleCompiler` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ModuleCompilerTestAccess
    {
        static constexpr const utf8* kResolveBuildTarget = "resolveBuildTarget";
        static constexpr const utf8* kMakeBuildArguments = "makeBuildArguments";

        static string         resolveBuildTarget( string_view moduleName ) { return test::ReflectedMethod<string( string_view )>::callStatic<ModuleCompiler>( kResolveBuildTarget, moduleName ); }
        static vector<string> makeBuildArguments( const AbsolutePath& buildDir, string_view targetName ) { return test::ReflectedMethod<vector<string>( const AbsolutePath&, string_view )>::callStatic<ModuleCompiler>( kMakeBuildArguments, buildDir, targetName ); }
    };

    /** @struct DeferredLibraryUnloadQueueTestAccess @brief `DeferredLibraryUnloadQueue` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DeferredLibraryUnloadQueueTestAccess
    {
        static constexpr const utf8* kListLibraryField = "_listLibrary";
        static constexpr const utf8* kUnloadOldestBatch = "unloadOldestBatch";

        static uint32 getLibraryCount( const DeferredLibraryUnloadQueue& self ) { return static_cast<uint32>( test::ReflectedFieldRead::readReference<vector<DeferredLibraryUnloadQueue::DeferredLibrary>>( self, kListLibraryField ).size() ); }
        static void   unloadOldestBatch( DeferredLibraryUnloadQueue& self ) { test::ReflectedMethod<void()>::call( self, kUnloadOldestBatch ); }
    };

    using DependsOnMap = ModuleDependencyOrder::DependsOnMap;

    /** @brief A <- B <- C(C 가 B 에, B 가 A 에 의존), D 는 A 에 의존, E 는 따로입니다. */
    DependsOnMap makeGraph()
    {
        DependsOnMap graph;
        graph["A"] = { "Engine" }; // 표 밖 의존은 세지 않는다
        graph["B"] = { "A" };
        graph["C"] = { "B" };
        graph["D"] = { "A" };
        graph["E"] = {};
        return graph;
    }

    /** @brief 언로드 큐 테스트의 재료입니다. */
    struct DeferredUnloadTestUtil
    {
        /** @brief 언제나 있는 시스템 라이브러리를 한 번 더 엽니다. 참조 수만 오르므로 큐가 내려도 프로세스에는 남습니다. */
        static DynamicLibrary openSystemLibrary()
        {
#if defined( SW_PLATFORM_WINDOWS )
            return DynamicLibrary::loadSystem( "kernel32.dll" );
#elif defined( SW_PLATFORM_LINUX )
            return DynamicLibrary::loadSystem( "libc.so.6" );
#else
    #error "Unsupported platform"
#endif
        }

        /** @brief 내려갈 때 지워지는지 볼 섀도 복사본 자리의 파일을 만듭니다. */
        static AbsolutePath makeShadowFile( string_view name )
        {
            const AbsolutePath path = test::TestRunner::makeScratchPath( name );
            SW_EXPECT_TRUE( FileUtil::writeFile( path, "shadow" ).has_value() );
            return path;
        }
    };

    /** @brief 빌드 칸 테스트의 재료입니다. */
    struct BuildProcessSlotTestUtil
    {
        /** @brief 끊지 않으면 테스트 시한(30 초)보다 오래 도는 자식을 띄웁니다. 끊겼으면 종료 코드가 0 이 아니다. */
        static unique_ptr<Process> launchLongChild()
        {
#if defined( SW_PLATFORM_WINDOWS )
            const Process::Command command = Process::Command::fromSearchPath( "ping.exe", { "127.0.0.1", "-n", "120" } );
#elif defined( SW_PLATFORM_POSIX )
            const Process::Command command = Process::Command::fromSearchPath( "sleep", { "120" } );
#else
    #error "Unsupported platform"
#endif
            unique_ptr<Process> pProcess = make_unique<Process>();
            SW_EXPECT_TRUE( pProcess->launch( command ) );
            return pProcess;
        }
    };
} // namespace

/** @brief [ModuleHotReloadLogicTest] 의존하는 쪽 모으기: 간접까지 모으고 자기를 넣는다. 이미 든 이름과 표에 없는 뿌리는 더하지 않는다 */
SW_TEST_CASE( ModuleHotReloadLogicTest, DependentClosure )
{
    const DependsOnMap graph = makeGraph();
    vector<string>     listModule;
    ModuleDependencyOrder::collectDependentClosure( graph, "A", listModule );
    SW_EXPECT_EQUAL( size_t( 4 ), listModule.size() ); // A · B · C · D
    SW_EXPECT_EQUAL( string( "A" ), listModule[0] );

    vector<string> listLeaf;
    ModuleDependencyOrder::collectDependentClosure( graph, "C", listLeaf );
    SW_REQUIRE_EQUAL( size_t( 1 ), listLeaf.size() );

    ModuleDependencyOrder::collectDependentClosure( graph, "C", listLeaf ); // 다시 넣지 않는다
    SW_EXPECT_EQUAL( size_t( 1 ), listLeaf.size() );

    vector<string> listNone;
    ModuleDependencyOrder::collectDependentClosure( graph, "Nothing", listNone );
    SW_EXPECT_TRUE( listNone.empty() );

    DependsOnMap ring; // 순환이 있어도 끝난다
    ring["X"] = { "Y" };
    ring["Y"] = { "X" };
    vector<string> listRing;
    ModuleDependencyOrder::collectDependentClosure( ring, "X", listRing );
    SW_EXPECT_EQUAL( size_t( 2 ), listRing.size() );
}

/** @brief [ModuleHotReloadLogicTest] 정렬: 의존되는 쪽이 먼저이고, 준비된 것은 이름순이라(모듈 적재 순서와 같은 규칙) 입력 순서와 상관없다. 표에 없는 이름은 빠진다 */
SW_TEST_CASE( ModuleHotReloadLogicTest, SortsByDependency )
{
    const DependsOnMap graph = makeGraph();
    vector<string>     listFirst;
    SW_REQUIRE_TRUE( ModuleDependencyOrder::sortByDependency( graph, { "D", "C", "B", "A", "Nothing" }, listFirst ) );
    const vector<string> listExpected{ "A", "B", "C", "D" }; // B 를 꺼내면 C 와 D 가 함께 준비되고 이름이 앞인 C 가 먼저다
    SW_EXPECT_TRUE( listFirst == listExpected );

    vector<string> listSecond;
    SW_REQUIRE_TRUE( ModuleDependencyOrder::sortByDependency( graph, { "A", "B", "C", "D" }, listSecond ) );
    SW_EXPECT_TRUE( listSecond == listExpected );

    vector<string> listPartial;
    SW_REQUIRE_TRUE( ModuleDependencyOrder::sortByDependency( graph, { "C", "A" }, listPartial ) ); // 고른 것 사이의 의존만 본다
    SW_EXPECT_EQUAL( size_t( 2 ), listPartial.size() );

    vector<string> listEmpty{ "stale" };
    SW_EXPECT_TRUE( ModuleDependencyOrder::sortByDependency( graph, { "Nothing" }, listEmpty ) );
    SW_EXPECT_TRUE( listEmpty.empty() );
}

/** @brief [ModuleHotReloadLogicTest] 순환이면 로그를 남기고 false 이며 결과는 비어 있다 */
SW_TEST_CASE( ModuleHotReloadLogicTest, CycleFailsSort )
{
    SW_EXPECT_LOG( "ModuleHotReloadManager.DependencyCycleModuleGraph" );
    DependsOnMap graph;
    graph["X"] = { "Y" };
    graph["Y"] = { "X" };
    graph["Z"] = {};
    vector<string> listOrdered{ "stale" };
    SW_EXPECT_FALSE( ModuleDependencyOrder::sortByDependency( graph, { "X", "Y", "Z" }, listOrdered ) );
    SW_EXPECT_TRUE( listOrdered.empty() );
}

/** @brief [ModuleHotReloadLogicTest] 섀도 복사본 자리: 이름에 프로세스 꼬리가 없고, 폴더는 실행 뿌리 아래다. 남은 복사본(파일 · Windows 의 복사본 폴더)을 치운다 */
SW_TEST_CASE( ModuleHotReloadLogicTest, ShadowCopyNames )
{
    SW_EXPECT_EQUAL( string( "SWGame_3" ), ModuleShadowCopyTestAccess::makeCopyName( "SWGame", 3 ) );
    SW_EXPECT_TRUE( PathUtil::isPathUnderRoot( ProcessRoots::get()._run.str(), ModuleShadowCopy::getCopyFolder().str(), RootInclusion::ExcludeRoot ) );

    const AbsolutePath folder = test::TestRunner::makeScratchPath( "ShadowCopies" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder.join( "SWGame_1" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( "SWGame_1/SWGame.g1.dll" ), "copy" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( "SWGame_2.so" ), "copy" ).has_value() );
    SW_EXPECT_EQUAL( 2u, ModuleShadowCopy::removeCopies( folder ) );
    vector<AbsolutePath> listLeft;
    SW_EXPECT_TRUE( FileUtil::collectFiles( folder, "", listLeft, ScanDepth::Recursive ) );
    SW_EXPECT_TRUE( listLeft.empty() );
    SW_EXPECT_EQUAL( 0u, ModuleShadowCopy::removeCopies( folder.join( "Missing" ) ) );
}

/**
 * @brief [ModuleHotReloadLogicTest] 종료의 마지막 한 번 훑기가 남은 사본(Windows 의 복사본 폴더와 심볼 · 리눅스의 파일)과 사본 폴더를 모두 지우고, 종료를 두 번 불러도 안전하다
 * @details 모듈마다 지우던 것을 끝 한 번으로 모은 고침은 끝 상태가 같아 이 테스트로 가를 수 없다. 그 회귀 신호는 종료 단계 줄(`Shutdown.PhaseEnded`, `removeCopies` 와 앞 줄의 시각 차이)이다.
 */
SW_TEST_CASE( ModuleHotReloadLogicTest, ShutdownSweepRemovesEveryCopyAndRepeatsSafely )
{
    FileChangeWatcher      fileWatch;
    ModuleHotReloadManager manager( fileWatch, ModuleOpenMode::Direct, make_unique<BuiltModuleImageSource>() );

    // 이 프로세스의 사본 폴더다. 번호가 커서 이 프로세스의 매니저가 쓰는 사본과 겹치지 않는다 — 폴더 전체가 아니라 심은 것만 본다.
    const AbsolutePath copyFolder        = ModuleShadowCopy::getCopyFolder();
    const AbsolutePath windowsCopyFolder = copyFolder.join( ModuleShadowCopyTestAccess::makeCopyName( "ShutdownProbe", 9001 ) );
    const AbsolutePath windowsCopy       = windowsCopyFolder.join( "ShutdownProbe.g9001.dll" );
    const AbsolutePath linuxCopy         = copyFolder.join( ModuleShadowCopyTestAccess::makeCopyName( "ShutdownProbe", 9002 ) ).appendSuffix( ".so" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( windowsCopyFolder ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( windowsCopy, "copy" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( ModuleShadowCopy::getDebugSymbolPath( windowsCopy ), "symbols" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( linuxCopy, "copy" ).has_value() );

    manager.shutdown();
    SW_EXPECT_FALSE( FileUtil::exists( windowsCopy ) );
    SW_EXPECT_FALSE( FileUtil::exists( ModuleShadowCopy::getDebugSymbolPath( windowsCopy ) ) );
    SW_EXPECT_FALSE( FileUtil::isFolder( windowsCopyFolder ) );
    SW_EXPECT_FALSE( FileUtil::exists( linuxCopy ) );

    manager.shutdown(); // 소멸자가 한 번 더 부른다 — 빈 매니저의 두 번째 종료도 안전하다
}

/** @brief [ModuleHotReloadLogicTest] 언로드 큐: 상한을 넘으면 가장 오래된 배치가 통째로 내려가고 복사본이 지워진다. 비어 있어도 안전하고 unloadAll 은 전부 내린다 */
SW_TEST_CASE( ModuleHotReloadLogicTest, DeferredUnloadKeepsRecentBatches )
{
    DeferredLibraryUnloadQueue queue( 2 );
    DeferredLibraryUnloadQueueTestAccess::unloadOldestBatch( queue ); // 비어 있으면 아무 일도 없다
    queue.deferUnload( "Null", DynamicLibrary{}, test::TestRunner::makeScratchPath( "ignored" ) );
    SW_EXPECT_EQUAL( 0u, DeferredLibraryUnloadQueueTestAccess::getLibraryCount( queue ) );

    const AbsolutePath a1 = DeferredUnloadTestUtil::makeShadowFile( "a1" );
    const AbsolutePath a2 = DeferredUnloadTestUtil::makeShadowFile( "a2" );
    const AbsolutePath b  = DeferredUnloadTestUtil::makeShadowFile( "b" );
    const AbsolutePath c  = DeferredUnloadTestUtil::makeShadowFile( "c" );

    queue.beginBatch();
    queue.deferUnload( "A1", DeferredUnloadTestUtil::openSystemLibrary(), a1 );
    queue.deferUnload( "A2", DeferredUnloadTestUtil::openSystemLibrary(), a2 );
    queue.beginBatch();
    queue.deferUnload( "B", DeferredUnloadTestUtil::openSystemLibrary(), b );
    SW_EXPECT_EQUAL( 3u, DeferredLibraryUnloadQueueTestAccess::getLibraryCount( queue ) );
    SW_EXPECT_TRUE( FileUtil::exists( a1 ) );

    queue.beginBatch();
    queue.deferUnload( "C", DeferredUnloadTestUtil::openSystemLibrary(), c ); // 배치 A 가 최근 둘 밖으로 나간다
    SW_EXPECT_EQUAL( 2u, DeferredLibraryUnloadQueueTestAccess::getLibraryCount( queue ) );
    SW_EXPECT_FALSE( FileUtil::exists( a1 ) );
    SW_EXPECT_FALSE( FileUtil::exists( a2 ) );
    SW_EXPECT_TRUE( FileUtil::exists( b ) );

    DeferredLibraryUnloadQueueTestAccess::unloadOldestBatch( queue );
    SW_EXPECT_EQUAL( 1u, DeferredLibraryUnloadQueueTestAccess::getLibraryCount( queue ) );
    SW_EXPECT_FALSE( FileUtil::exists( b ) );
    SW_EXPECT_TRUE( FileUtil::exists( c ) );

    queue.unloadAll();
    SW_EXPECT_EQUAL( 0u, DeferredLibraryUnloadQueueTestAccess::getLibraryCount( queue ) );
    SW_EXPECT_FALSE( FileUtil::exists( c ) );
}

/** @brief [ModuleHotReloadLogicTest] 언로드 큐: 상한이 0 이면 넣자마자 내려간다(비운 목록의 끝을 읽지 않는다) */
SW_TEST_CASE( ModuleHotReloadLogicTest, DeferredUnloadWithoutKeepingAnyBatch )
{
    DeferredLibraryUnloadQueue queue( 0 );
    const AbsolutePath         path = DeferredUnloadTestUtil::makeShadowFile( "now" );
    queue.deferUnload( "Now", DeferredUnloadTestUtil::openSystemLibrary(), path );
    SW_EXPECT_EQUAL( 0u, DeferredLibraryUnloadQueueTestAccess::getLibraryCount( queue ) );
    SW_EXPECT_FALSE( FileUtil::exists( path ) );
}

/** @brief [ModuleHotReloadLogicTest] 섀도 복사본: 엔진 ABI 다이제스트가 없는 파일은 복사본을 만들지 않고 이름 상태도 그대로다. 복사본 지우기는 빈 경로에 아무 일도 하지 않는다 */
SW_TEST_CASE( ModuleHotReloadLogicTest, ShadowCopyRefusesFileWithoutDigest )
{
    SW_EXPECT_LOG( "ModuleHotReloadManager.ModuleBuiltAgainstDifferent" );
    const AbsolutePath original = test::TestRunner::makeScratchPath( "NotAModule.bin" );
    const string_view  content  = "no digest in here";
    SW_REQUIRE_TRUE( FileUtil::writeFile( original, content ).has_value() );

    ShadowCopyParams params{};
    params._moduleName         = "NotAModule";
    params._originalModulePath = original;
    ShadowLibraryNameState name{};
    name._current = "current";
    name._loaded  = "loaded";
    ShadowCopySerials  serials{};
    const AbsolutePath untouched = original.appendSuffix( ".untouched" );
    AbsolutePath       shadowPath{ untouched };
    SW_EXPECT_FALSE( ModuleShadowCopy::writeShadowCopy( params, serials, name, shadowPath ) );
    SW_EXPECT_TRUE( shadowPath == untouched );
    SW_EXPECT_EQUAL( string( "current" ), name._current );

    vector<uint8> bytes;
    SW_REQUIRE_TRUE( ModuleShadowCopy::readModuleFile( original, bytes ) );
    SW_EXPECT_EQUAL( content.size(), bytes.size() );
    SW_EXPECT_FALSE( ModuleShadowCopyTestAccess::shouldRejectDelayImports( "NotAModule", original.str(), bytes ) ); // PE 가 아니면 지연 import 표도 없다

    const AbsolutePath emptyPath{};
    ModuleShadowCopy::removeArtifacts( span<const AbsolutePath>( &emptyPath, 1 ) );
    SW_EXPECT_TRUE( FileUtil::exists( original ) );
    ModuleShadowCopy::removeArtifacts( span<const AbsolutePath>( &original, 1 ) );
    SW_EXPECT_FALSE( FileUtil::exists( original ) );
}

/** @brief [ModuleHotReloadLogicTest] 섀도 복사본: 디버그 심볼은 청할 때만 복사한다. 무인 자동화가 쓰지 않는 PDB 를 프로세스마다 모두 복사했다 */
SW_TEST_CASE( ModuleHotReloadLogicTest, ShadowCopyCopiesDebugSymbolsOnlyWhenAsked )
{
    ShadowCopyParams params{};
    params._moduleName         = ModuleCompiler::kGameModuleName;
    params._originalModulePath = DynamicLibrary::findModuleLibraryPath( params._moduleName );
    SW_REQUIRE_TRUE( FileUtil::exists( params._originalModulePath ) );
    const bool        bHasSymbols = ModuleShadowCopy::findBuiltDebugSymbolPath( params._originalModulePath ).empty() == false; // 리눅스는 심볼이 라이브러리 안에 있을 수 있다
    ShadowCopySerials serials{};
    serials._reloadCount = 9100; // 이 프로세스의 매니저가 쓰는 사본과 겹치지 않는 번호
    for ( const bool bCopyDebugSymbols : { true, false } )
    {
        params._bCopyDebugSymbols = bCopyDebugSymbols;
        ShadowLibraryNameState name{};
        AbsolutePath           shadowPath{};
        SW_REQUIRE_TRUE( ModuleShadowCopy::writeShadowCopy( params, serials, name, shadowPath ) );
        SW_EXPECT_TRUE( FileUtil::exists( shadowPath ) );
        SW_EXPECT_EQUAL( bCopyDebugSymbols && bHasSymbols, FileUtil::exists( ModuleShadowCopy::getDebugSymbolPath( shadowPath ) ) );
        ModuleShadowCopy::removeArtifacts( span<const AbsolutePath>( &shadowPath, 1 ) );
    }
}

/**
 * @brief [ModuleHotReloadLogicTest] 빌드를 띄운 뒤 칸에 넣기 전에 온 취소는 넣을 때 그 빌드를 끊는다
 * @details 변이: 넣을 때 정지 요청을 보지 않으면 취소가 빈 칸을 보고 지나가 빌드가 끝까지 돌고(종료가 그만큼 막힌다) 종료 코드가 0 이다 — 이 케이스는 시한을 넘겨 진다.
 */
SW_TEST_CASE( ModuleHotReloadLogicTest, CancelBeforePublishEndsTheBuild )
{
    StopSource stop;
    stop.requestStop();
    ModuleBuildProcessSlot slot;
    slot.publish( BuildProcessSlotTestUtil::launchLongChild(), stop.getToken() );
    const expected<int32> waited = slot.waitAndRelease();
    SW_REQUIRE_TRUE( waited.has_value() );
    SW_EXPECT_TRUE( *waited != 0 );
    SW_EXPECT_NULL( slot.findProcess() );
}

/**
 * @brief [ModuleHotReloadLogicTest] 빌드 스레드가 기다리는 동안에도 취소가 빌드를 끊는다
 * @details 변이: 잠금을 쥔 채 기다리면 취소가 그 잠금에 막혀 빌드가 끝날 때까지 돌아오지 않는다.
 */
SW_TEST_CASE( ModuleHotReloadLogicTest, TerminateReachesAWaitingBuild )
{
    ModuleBuildProcessSlot slot;
    slot.publish( BuildProcessSlotTestUtil::launchLongChild(), StopToken{} );
    expected<int32> waited = sw::unexpected( Error{ Error::Type::NotFound, "not waited" } );
    sw::thread      waiter( ThreadTestAccess::getKey(), "TestWorker", [&slot, &waited]()
         { waited = slot.waitAndRelease(); } );
    slot.terminate();
    waiter.join();
    SW_REQUIRE_TRUE( waited.has_value() );
    SW_EXPECT_TRUE( *waited != 0 );
}

/** @brief [ModuleHotReloadLogicTest] 게임 모듈 이름은 지금 고른 게임의 빌드 대상(SWGame_<게임>)으로 바뀌고, 그 밖의 대상은 그대로다 — 모듈 이름 그대로는 ninja 에 없는 대상이었다 */
SW_TEST_CASE( ModuleHotReloadLogicTest, GameModuleBuildTargetNamesTheSelectedGame )
{
    const sw::string                                 gameTarget = ModuleCompilerTestAccess::resolveBuildTarget( sw::ModuleCompiler::kGameModuleName );
    sw::StringBuilder<sw::constant::buffer::kMax128> expectedTarget;
    expectedTarget.appendFormat( "SWGame_%#", sw::GameSelection::getName() );
    SW_EXPECT_EQUAL( expectedTarget.toString(), gameTarget );
    SW_EXPECT_EQUAL( sw::string( sw::ModuleCompiler::kEditorTargetName ), ModuleCompilerTestAccess::resolveBuildTarget( sw::ModuleCompiler::kEditorTargetName ) );
    SW_EXPECT_TRUE( ModuleCompilerTestAccess::resolveBuildTarget( "" ).empty() );
}

/**
 * @brief [ModuleHotReloadLogicTest] 대상 하나를 청한 빌드도 모듈 스탬프 대상을 함께 짓는다 — 그 대상에 의존하는 모듈까지 같은 헤더로 맞는다. 전체 빌드는 대상을 적지 않는다
 * @details 결함: 대상만 지으면 그것에 의존하는 모듈이 옛 헤더로 지은 채 남는데, 리로드는 의존하는 쪽까지 새 이미지에 묶어 올렸다.
 */
SW_TEST_CASE( ModuleHotReloadLogicTest, SingleTargetBuildAlsoBuildsTheModuleMarker )
{
    const AbsolutePath   buildDir     = test::TestRunner::makeScratchPath( "build" );
    const vector<string> listArgument = ModuleCompilerTestAccess::makeBuildArguments( buildDir, "EditorAll" );
    SW_REQUIRE_EQUAL( size_t( 5 ), listArgument.size() );
    SW_EXPECT_EQUAL( string( "--build" ), listArgument[0] );
    SW_EXPECT_EQUAL( string( buildDir.str() ), listArgument[1] );
    SW_EXPECT_EQUAL( string( "--target" ), listArgument[2] );
    SW_EXPECT_EQUAL( string( "EditorAll" ), listArgument[3] );
    SW_EXPECT_EQUAL( string( config::kTargetModuleBuildMarker ), listArgument[4] );
    SW_EXPECT_EQUAL( size_t( 2 ), ModuleCompilerTestAccess::makeBuildArguments( buildDir, "" ).size() );
}

/**
 * @brief [ModuleHotReloadLogicTest] 이 프로세스의 빌드가 성공으로 끝나면 바깥 빌드의 스탬프와 같은 신호(다시 쓴 모듈을 모두 견줘라)가 한 번 나온다 — 빌드 대상이 모듈 이름이 아니어도 같다
 * @details 결함: 성공한 빌드가 청한 이름 하나만 예약했다. 모듈이 아닌 대상(`EditorAll` — 에디터의 Compile Editor)은 표에 없어 아무것도 올리지 않았고,
 *          대상과 함께 다시 링크된 의존 모듈(게임이 쓰는 키트)은 옛 이미지로 남았다.
 */
SW_TEST_CASE( ModuleHotReloadLogicTest, FinishedBuildReportsRebuiltModulesOnce )
{
    FileChangeWatcher fileWatch;
    ModuleBuildWatch  buildWatch( fileWatch );
    SW_EXPECT_FALSE( buildWatch.poll()._bRebuiltModulesReady ); // 끝난 빌드가 없다

    buildWatch.notifyBuildStarted();
    ModuleBuildPoll buildPoll = buildWatch.poll();
    SW_EXPECT_TRUE( buildPoll._bInProgress );
    SW_EXPECT_FALSE( buildPoll._bRebuiltModulesReady );

    buildWatch.notifyBuildFinished( true, "EditorAll" );
    buildPoll = buildWatch.poll();
    SW_EXPECT_TRUE( buildPoll._bFinished );
    SW_EXPECT_TRUE( buildPoll._bSucceeded );
    SW_EXPECT_EQUAL( string( "EditorAll" ), buildPoll._finishedModuleName );
    SW_EXPECT_TRUE( buildPoll._bRebuiltModulesReady );
    SW_EXPECT_TRUE( buildWatch.takeBuildFinishedTime() != MonotonicNanoseconds::min() ); // 대기 구간의 시작도 함께 남는다
    SW_EXPECT_FALSE( buildWatch.poll()._bRebuiltModulesReady );                           // 빌드 하나에 한 번이다

    // 진 빌드가 다시 쓴 모듈은 반쯤 완성된 집합일 수 있다 — 신호를 내지 않는다.
    buildWatch.notifyBuildStarted();
    buildWatch.notifyBuildFinished( false, "SWGame" );
    buildPoll = buildWatch.poll();
    SW_EXPECT_TRUE( buildPoll._bFinished );
    SW_EXPECT_FALSE( buildPoll._bSucceeded );
    SW_EXPECT_FALSE( buildPoll._bRebuiltModulesReady );
}

/** @brief [ModuleHotReloadLogicTest] 끝난 빌드를 꺼내기 전에 다음 빌드가 시작됐으면 다시 쓴 모듈의 신호는 그 빌드가 끝난 뒤에 나온다(쓰는 도중의 모듈을 올리지 않는다) */
SW_TEST_CASE( ModuleHotReloadLogicTest, RebuiltModulesWaitForTheRunningBuild )
{
    FileChangeWatcher fileWatch;
    ModuleBuildWatch  buildWatch( fileWatch );
    buildWatch.notifyBuildStarted();
    buildWatch.notifyBuildFinished( true, "SWGame" );
    buildWatch.notifyBuildStarted();
    ModuleBuildPoll buildPoll = buildWatch.poll();
    SW_EXPECT_TRUE( buildPoll._bFinished );
    SW_EXPECT_TRUE( buildPoll._bInProgress );
    SW_EXPECT_FALSE( buildPoll._bRebuiltModulesReady );

    buildWatch.notifyBuildFinished( true, "SWGame" );
    buildPoll = buildWatch.poll();
    SW_EXPECT_TRUE( buildPoll._bRebuiltModulesReady );
    SW_EXPECT_FALSE( buildWatch.poll()._bRebuiltModulesReady ); // 두 빌드의 몫이 한 번으로 접힌다
}

/**
 * @brief [ModuleHotReloadLogicTest] 미뤄 둔 신호는 다음 빌드가 지면 버린다 — 진 빌드가 모듈을 반쯤 다시 썼을 수 있다. 그 뒤에 성공한 빌드가 다시 낸다
 * @details 결함: 앞선 성공이 미뤄 둔 신호가 진 빌드가 끝난 틱에 나와 반쯤 완성된 집합을 올렸다.
 */
SW_TEST_CASE( ModuleHotReloadLogicTest, FailedBuildDropsThePendingRebuiltSignal )
{
    FileChangeWatcher fileWatch;
    ModuleBuildWatch  buildWatch( fileWatch );
    buildWatch.notifyBuildStarted();
    buildWatch.notifyBuildFinished( true, "SWGame" );
    buildWatch.notifyBuildStarted();
    SW_EXPECT_FALSE( buildWatch.poll()._bRebuiltModulesReady );

    buildWatch.notifyBuildFinished( false, "SWGame" );
    const ModuleBuildPoll failedPoll = buildWatch.poll();
    SW_EXPECT_TRUE( failedPoll._bFinished );
    SW_EXPECT_FALSE( failedPoll._bSucceeded );
    SW_EXPECT_FALSE( failedPoll._bRebuiltModulesReady );
    SW_EXPECT_FALSE( buildWatch.poll()._bRebuiltModulesReady );                           // 다음 틱으로 미뤄지지도 않는다
    SW_EXPECT_TRUE( buildWatch.takeBuildFinishedTime() == MonotonicNanoseconds::min() ); // 버린 신호의 시각은 다음 연쇄의 대기에 들지 않는다

    buildWatch.notifyBuildStarted();
    buildWatch.notifyBuildFinished( true, "SWGame" );
    SW_EXPECT_TRUE( buildWatch.poll()._bRebuiltModulesReady );
}

SW_TEST_FILE_END()
