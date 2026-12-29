/**
 * @file TestFileChangeWatcher.cpp
 * @brief 파일 감시 창구가 감시자를 루트마다 하나씩 나눠 쓰고, 잠잠해진 변경을 한 묶음으로 나눠 주고, 알림을 잃어도 스냅숏과 디스크를 견줘 받는 쪽의 집합을 디스크와 같게 맞추는지 확인한다(nogpu).
 * @details OS 감시자 대신 가짜 감시자를 쓴다. 넘침은 감시자가 내는 리스캔 신호(이름이 빈 Modified)를 직접 넣어 만든다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"
#include "Core/String/FormatString.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/FileWatch/FileChangeWatcher.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/FileWatch/FakeFileWatcher.h"
#include "Unit/Dev/Tools/FileWatch/FileChangeWatcherTestAccess.h"

SW_TEST_FILE_BEGIN( TestFileChangeWatcher )

using namespace sw;

namespace
{
    /** @brief 기준점에서 @p milliseconds 지난 시각입니다. */
    constexpr MonotonicNanoseconds atMilliseconds( int64 milliseconds )
    {
        return MonotonicNanoseconds{} + Duration::fromMilliseconds( milliseconds );
    }

    using FakeWatcher = FakeFileWatcher; // 모듈 빌드 감시 테스트(`TestModuleBuildWatch.cpp`)와 같이 쓴다

    /** @brief 케이스 폴더 아래 절대 경로입니다. */
    AbsolutePath makeFolder( string_view relative )
    {
        return test::TestRunner::makeScratchPath( relative );
    }

    /** @brief 받은 사건을 모으는 구독자입니다. */
    struct Receiver
    {
        vector<string> _listName;
        uint32         _batchCount{ 0 };

        void onChanged( const vector<FileChangeEvent>& listEvent )
        {
            ++_batchCount;
            for ( const FileChangeEvent& changeEvent : listEvent )
            {
                _listName.push_back( changeEvent._filename );
            }
        }
        FileChangeDelegate makeDelegate() { return SW_DELEGATE_METHOD( FileChangeDelegate, &Receiver::onChanged, this ); }
    };

    /** @brief 받은 사건으로 파일 집합을 고쳐 가는 구독자입니다 — 에디터의 에셋 색인이 하는 일의 모양이다. */
    struct SetReceiver
    {
        unordered_set<string> _uniqueSetFile;
        uint32                _modifiedCount{ 0 };

        void onChanged( const vector<FileChangeEvent>& listEvent )
        {
            for ( const FileChangeEvent& changeEvent : listEvent )
            {
                const string key = PathUtil::makeComparableDiskPath( changeEvent._filename ).str();
                switch ( changeEvent._action )
                {
                    case FileWatcherAction::Removed:
                    case FileWatcherAction::RenamedOldName:
                    {
                        _uniqueSetFile.erase( key );
                        break;
                    }
                    case FileWatcherAction::Modified:
                    {
                        ++_modifiedCount;
                        _uniqueSetFile.insert( key );
                        break;
                    }
                    case FileWatcherAction::Added:
                    case FileWatcherAction::RenamedNewName:
                    {
                        _uniqueSetFile.insert( key );
                        break;
                    }
                }
            }
        }
        FileChangeDelegate makeDelegate() { return SW_DELEGATE_METHOD( FileChangeDelegate, &SetReceiver::onChanged, this ); }
    };

    /** @brief @p root 아래 파일의 비교용 상대 경로 집합입니다(디스크가 정답). */
    unordered_set<string> listDiskFiles( const AbsolutePath& root )
    {
        vector<AbsolutePath>  listPath;
        unordered_set<string> uniqueSetFile;
        if ( FileUtil::collectFiles( root, {}, listPath, ScanDepth::Recursive ) == false )
            return uniqueSetFile; // 빈 집합이라 견주는 쪽이 진다
        for ( const AbsolutePath& path : listPath )
        {
            string relative;
            if ( PathUtil::tryMakePathUnderRoot( root.str(), path.str(), relative ) )
                uniqueSetFile.insert( PathUtil::makeComparableDiskPath( relative ).str() );
        }
        return uniqueSetFile;
    }

    /** @brief 두 집합의 원소가 같으면 true 입니다. */
    bool isSameSet( const unordered_set<string>& uniqueLhs, const unordered_set<string>& uniqueRhs )
    {
        if ( uniqueLhs.size() != uniqueRhs.size() )
            return false;
        for ( const string& item : uniqueLhs )
        {
            if ( ContainerUtil::contains( uniqueRhs, item ) == false )
                return false;
        }
        return true;
    }

    /** @brief `file<번호>.txt` 입니다. */
    string makeFileName( uint32 number )
    {
        fixed_string<constant::buffer::kMax32> name;
        formatstring( name, "file%#.txt", number );
        return name.toString();
    }

    FileWatchPolicy makePolicy( uint32 quietMilliseconds, uint32 maxHoldMilliseconds )
    {
        FileWatchPolicy policy{};
        policy._quietMilliseconds   = quietMilliseconds;
        policy._maxHoldMilliseconds = maxHoldMilliseconds;
        return policy;
    }

    /** @brief 가짜 감시자를 만드는 창구와 그것이 연 감시자들입니다. */
    struct ServiceFixture
    {
        vector<FakeWatcher*> _listOpen;
        FileChangeWatcher    _service;
        MonotonicNanoseconds _now{};

        explicit ServiceFixture( uint32 quietMilliseconds = 0, uint32 maxHoldMilliseconds = 1 )
            : _listOpen{}
            , _service{ SW_DELEGATE_LAMBDA( FileChangeWatcher::CreateWatcherDelegate, [this]()
        { return unique_ptr<FileWatcher>{ make_unique<FakeWatcher>( _listOpen ) }; } ),
                        makePolicy( quietMilliseconds, maxHoldMilliseconds ) }
        {
        }

        /** @brief 조용함 시간이 0 인 창구에서 쌓인 일을 끝까지 나눠 줍니다. 첫 스냅숏 짓기, 묶음 훑기, 나눠 주기가 저마다 한 `update` 씩 걸린다. */
        void runUntilIdle()
        {
            for ( uint32 round = 0; round < 3; ++round )
            {
                _service.update( _now );
                FileChangeWatcherTestAccess::waitForScan( _service );
                _now += Duration::fromMilliseconds( 1 );
            }
            _service.update( _now );
        }
    };

    struct FileChangeWatcherTestInternal
    {
        /**
         * @brief 겹치지 않는 감시 폴더 @p folderCount 개에 고침 사건 @p eventCount 개를 고루 한 번에 넣고, 잠잠해진 뒤 모두 나눠 줄 때까지의 시간을 로그로 남깁니다.
         * @details 파일은 디스크에 있다(훑기가 사건마다 상태를 읽는다). 조용함 시간은 가짜 시계로 넘기므로 값에 들지 않는다.
         * @return 감시자가 폴더마다 하나이고, 큐 상한 안이면 넣은 사건이 모두 왔으면 true 입니다. 상한을 넘으면 리스캔 길이라 온 수는 로그로만 남긴다.
         */
        static bool measureBurst( uint32 eventCount, uint32 folderCount )
        {
            const uint32                            fileCount = eventCount / folderCount;
            StringBuilder<constant::buffer::kMax64> rootName;
            rootName.appendFormat( "Bench%#x%#", eventCount, folderCount );
            const AbsolutePath root = makeFolder( rootName.view() );
            vector<string>     listFileName;
            listFileName.reserve( fileCount );
            for ( uint32 number = 0; number < fileCount; ++number )
            {
                listFileName.push_back( makeFileName( number ) );
            }

            ServiceFixture       fixture;
            Receiver             receiver;
            vector<Subscription> listWatch;
            for ( uint32 folderIndex = 0; folderIndex < folderCount; ++folderIndex )
            {
                StringBuilder<constant::buffer::kMax32> folderName;
                folderName.appendFormat( "folder%#", folderIndex );
                const AbsolutePath folder = root.join( folderName.view() );
                for ( const string& fileName : listFileName )
                {
                    if ( FileUtil::writeFile( folder.join( fileName ), "v1" ).has_value() == false )
                        return false;
                }
                listWatch.push_back( fixture._service.watch( folder, ScanDepth::Recursive, {}, receiver.makeDelegate() ) );
            }
            fixture.runUntilIdle(); // 첫 스냅숏은 재지 않는다
            if ( fixture._listOpen.size() != folderCount )
                return false;

            const Stopwatch pushWatch;
            for ( FakeWatcher* pWatcher : fixture._listOpen )
            {
                for ( const string& fileName : listFileName )
                {
                    pWatcher->push( FileWatcherAction::Modified, fileName );
                }
            }
            const int64     pushMicros = pushWatch.getElapsed().toMicroseconds();
            const Stopwatch deliverWatch;
            fixture.runUntilIdle();
            const int64 deliverMicros = deliverWatch.getElapsed().toMicroseconds();
            const bool  bOverflow     = fileCount > FakeWatcher::kQueueCapacity;
            SW_LOG_INFO_ID( "FileChangeWatcherBenchTest.BurstCost", "%# events in %# folder(s): push %# us / scan and deliver %# us (%# delivered%#)", fileCount * folderCount, folderCount, pushMicros,
                            deliverMicros, receiver._listName.size(), bOverflow ? ", queue overflowed" : "" );
            return bOverflow || receiver._listName.size() == static_cast<size_t>( fileCount ) * folderCount;
        }
    };
} // namespace

/**
 * @brief [FileChangeWatcherTest] 이미 보는 트리 안의 폴더는 그 감시자를 같이 쓰고, 트리 밖은 감시자를 하나 더 띄운다. 마지막 감시가 빠지면 감시자를 내린다
 * @details 변이: 감시마다 감시자를 띄우면(예전 — 설정 · 데이터 폴더 · 에디터 · 핫 리로드가 저마다) 첫 묶음의 루트 수가 진다.
 */
SW_TEST_CASE( FileChangeWatcherTest, RootsAreSharedAndReleased )
{
    ServiceFixture fixture;
    Receiver       receiver;
    Subscription   tree   = fixture._service.watch( makeFolder( "Content" ), ScanDepth::Recursive, {}, receiver.makeDelegate() );
    Subscription   nested = fixture._service.watch( makeFolder( "Content/common/resource/data" ), ScanDepth::Recursive, { ".xml" }, receiver.makeDelegate() );
    SW_EXPECT_EQUAL( size_t( 1 ), FileChangeWatcherTestAccess::getRootCount( fixture._service ) );
    Subscription other = fixture._service.watch( makeFolder( "Config" ), ScanDepth::Recursive, { ".json" }, receiver.makeDelegate() );
    SW_EXPECT_EQUAL( size_t( 2 ), FileChangeWatcherTestAccess::getRootCount( fixture._service ) );

    other.reset();
    SW_EXPECT_EQUAL( size_t( 1 ), FileChangeWatcherTestAccess::getRootCount( fixture._service ) );
    tree.reset(); // 안쪽 감시가 남아 루트는 산다
    SW_EXPECT_EQUAL( size_t( 1 ), FileChangeWatcherTestAccess::getRootCount( fixture._service ) );
    nested.reset();
    SW_EXPECT_EQUAL( size_t( 0 ), FileChangeWatcherTestAccess::getRootCount( fixture._service ) );
    SW_EXPECT_NULL( fixture._listOpen[0] );
}

/** @brief [FileChangeWatcherTest] 접두사 · 확장자 · 깊이가 맞는 구독자만 받고, 한 묶음에 같은 파일의 같은 동작은 한 번이다(지움 → 만듦은 차례 그대로) */
SW_TEST_CASE( FileChangeWatcherTest, OneBatchPerFrameReachesOnlyMatchingWatches )
{
    ServiceFixture     fixture;
    Receiver           data;
    Receiver           rootOnly;
    const Subscription treeWatch   = fixture._service.watch( makeFolder( "Content" ), ScanDepth::Recursive, {}, FileChangeDelegate{} );
    const Subscription dataWatch   = fixture._service.watch( makeFolder( "Content/common/resource/data" ), ScanDepth::Recursive, { ".xml" }, data.makeDelegate() );
    const Subscription folderWatch = fixture._service.watch( makeFolder( "Content" ), ScanDepth::TopOnly, {}, rootOnly.makeDelegate() );
    // 모든 사건이 맞는 감시를 맨 뒤에 둔다 — 앞 감시들이 사건을 옮겨 가면(마지막 감시가 아닌데) 이 묶음의 이름이 빈다.
    Receiver           lateTree;
    const Subscription lateTreeWatch = fixture._service.watch( makeFolder( "Content" ), ScanDepth::Recursive, {}, lateTree.makeDelegate() );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._listOpen.size() );
    FakeWatcher& watcher = *fixture._listOpen[0];
    const string fileA = "common/resource/data/a.xml";
    const string fileB = "common/resource/data/b.xml";
    const string image = "common/resource/data/a.png"; // 확장자 밖
    watcher.push( FileWatcherAction::Modified, fileA );
    watcher.push( FileWatcherAction::Modified, fileB );
    watcher.push( FileWatcherAction::Modified, fileA ); // 다른 파일이 끼어도 같은 동작은 한 번
    watcher.push( FileWatcherAction::Modified, image );
    watcher.push( FileWatcherAction::Removed, fileA );
    watcher.push( FileWatcherAction::Added, fileA );
    watcher.push( FileWatcherAction::Modified, "top.txt" );
    fixture.runUntilIdle();
    SW_EXPECT_TRUE( data._listName == ( vector<string>{ fileA, fileB, fileA, fileA } ) );
    SW_EXPECT_TRUE( rootOnly._listName == vector<string>{ "top.txt" } );
    SW_EXPECT_EQUAL( uint32( 1 ), lateTree._batchCount );
    SW_EXPECT_EQUAL( size_t( 6 ), lateTree._listName.size() );
    SW_EXPECT_TRUE( VectorUtil::contains( lateTree._listName, fileB ) );
    SW_EXPECT_TRUE( VectorUtil::contains( lateTree._listName, image ) );
    SW_EXPECT_TRUE( VectorUtil::contains( lateTree._listName, string{ "top.txt" } ) );
    fixture.runUntilIdle(); // 비운 뒤에는 다시 오지 않는다
    SW_EXPECT_EQUAL( size_t( 4 ), data._listName.size() );
}

/**
 * @brief [FileChangeWatcherTest] 알림을 잃은 뒤(넘침) 받는 쪽이 보는 파일 집합이 디스크와 같다 — 파일을 만들고 지우고 옮기고 시각을 지켜 복사하고 고친 뒤
 * @details 변이: 리스캔이 "직전 비우기 이후 mtime" 인 파일만 Modified 로 되찾으면(예전) 지운 · 옮긴 파일의 옛 자리가 집합에 남고, 시각을 지킨 복사본이 빠진다.
 *          훑기를 낸 `update` 안에서는 아무것도 나눠 주지 않는다 — 훑기는 워커에서 돌고 결과는 다음 `update` 가 가져간다(프레임을 막지 않는다).
 *          넘침은 손으로 넣으니(`pushOverflow`) 파일 수는 판정과 무관하다. 5,000 개는 부하가 있으면 케이스 시한(30 초)을 넘었다.
 */
SW_TEST_CASE( FileChangeWatcherTest, RescanAfterOverflowMatchesDisk )
{
    constexpr uint32   kFileCount = 500;
    constexpr uint32   kGroup     = 100;
    const AbsolutePath root       = makeFolder( "Burst" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root.join( "moved" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root.join( "copy" ) ).has_value() );
    for ( uint32 number = 0; number < kFileCount; ++number )
    {
        SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( makeFileName( number ) ), "v1" ).has_value() );
    }

    ServiceFixture     fixture;
    SetReceiver        receiver;
    const Subscription watch = fixture._service.watch( root, ScanDepth::Recursive, {}, receiver.makeDelegate() );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._listOpen.size() );
    receiver._uniqueSetFile = listDiskFiles( root ); // 받는 쪽은 기동 때 디스크를 읽었다
    fixture.runUntilIdle();                          // 첫 스냅숏이 지어졌다

    for ( uint32 number = 0; number < kGroup; ++number )
    { // 지우기
        SW_REQUIRE_TRUE( FileUtil::removeFile( root.join( makeFileName( number ) ) ).has_value() );
    }
    for ( uint32 number = kGroup; number < 2 * kGroup; ++number )
    { // 옮기기(move-asset)
        SW_REQUIRE_TRUE( FileUtil::renamePath( root.join( makeFileName( number ) ), root.join( "moved" ).join( makeFileName( number ) ) ).has_value() );
    }
    for ( uint32 number = 2 * kGroup; number < 3 * kGroup; ++number ) // 시각을 지키는 복사(압축 풀기 · robocopy)
    {
        const AbsolutePath source = root.join( makeFileName( number ) );
        const AbsolutePath target = root.join( "copy" ).join( makeFileName( number ) );
        FileStat           sourceStat{};
        SW_REQUIRE_TRUE( FileUtil::tryGetFileStat( source, sourceStat ) );
        const int64 writeTime = static_cast<int64>( sourceStat._writeTime );
        SW_REQUIRE_TRUE( FileUtil::copyFile( source, target ).has_value() );
        SW_REQUIRE_TRUE( FileUtil::setFileWriteTime( target, writeTime - 3600 * FileUtil::kFileTimeTicksPerSecond ).has_value() );
    }
    for ( uint32 number = 3 * kGroup; number < 4 * kGroup; ++number )
    { // 고치기(크기가 바뀐다)
        SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( makeFileName( number ) ), "version two" ).has_value() );
    }
    for ( uint32 number = kFileCount; number < kFileCount + kGroup; ++number )
    { // 만들기
        SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( makeFileName( number ) ), "new" ).has_value() );
    }

    fixture._listOpen[0]->pushOverflow();
    fixture._service.update( fixture._now );
    SW_EXPECT_TRUE_MSG( receiver._uniqueSetFile.size() == kFileCount, "the update that started the rescan already dispatched - the tree walk ran inside the frame" );
    fixture.runUntilIdle();

    SW_EXPECT_TRUE_MSG( isSameSet( receiver._uniqueSetFile, listDiskFiles( root ) ), "after the overflow the receiver's file set differs from the disk" );
    SW_EXPECT_EQUAL( kGroup, receiver._modifiedCount ); // 고친 파일만 Modified — 그대로인 파일은 다시 알리지 않는다
}

/**
 * @brief [FileChangeWatcherTest] 감시를 잃은 루트는 같은 폴더의 새 감시에 나눠 주지 않는다 — 새 감시자를 띄워 변경을 받는다
 * @details 변이: 죽은 루트를 다시 쓰면 두 번째 감시가 오류 없이 빈 구독처럼 되어(감시자가 없다) 핫 리로드가 조용히 꺼진다. 감시자 수가 1 에 머물러 진다.
 */
SW_TEST_CASE( FileChangeWatcherTest, LostRootIsNotReused )
{
    SW_EXPECT_LOG( "FileWatch.WatchLost" );
    SW_EXPECT_LOG( "FileChangeWatcher.WatchingStopped" );
    const AbsolutePath folder = makeFolder( "Lost" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder ).has_value() );
    ServiceFixture     fixture;
    Receiver           first;
    const Subscription firstWatch = fixture._service.watch( folder, ScanDepth::Recursive, {}, first.makeDelegate() );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._listOpen.size() );
    fixture.runUntilIdle();
    fixture._listOpen[0]->loseWatch();
    fixture.runUntilIdle(); // 잃은 것을 알아채고 감시자를 내린다
    SW_EXPECT_NULL( fixture._listOpen[0] );

    Receiver           later;
    const Subscription laterWatch = fixture._service.watch( folder, ScanDepth::Recursive, {}, later.makeDelegate() );
    SW_REQUIRE_EQUAL( size_t( 2 ), fixture._listOpen.size() );
    SW_REQUIRE_TRUE( fixture._listOpen[1] != nullptr );
    fixture._listOpen[1]->push( FileWatcherAction::Modified, "a.txt" );
    fixture.runUntilIdle();
    SW_EXPECT_TRUE( later._listName == vector<string>{ "a.txt" } );
}

/**
 * @brief [FileChangeWatcherTest] 폴더를 옮기면(OS 는 폴더 이름 사건 둘만 준다) 안의 파일을 옛 자리에서 지우고 새 자리에 더한다
 * @details 변이: 폴더 사건을 그대로 넘기기만 하면 받는 쪽 색인에 옛 경로가 남고 새 경로가 빠진다.
 */
SW_TEST_CASE( FileChangeWatcherTest, FolderMoveExpandsToFiles )
{
    const AbsolutePath root = makeFolder( "FolderMove" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root.join( "before" ) ).has_value() );
    for ( uint32 number = 0; number < 50; ++number )
    {
        SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "before" ).join( makeFileName( number ) ), "v1" ).has_value() );
    }

    ServiceFixture     fixture;
    SetReceiver        receiver;
    const Subscription watch = fixture._service.watch( root, ScanDepth::Recursive, {}, receiver.makeDelegate() );
    receiver._uniqueSetFile  = listDiskFiles( root );
    fixture.runUntilIdle();

    SW_REQUIRE_TRUE( FileUtil::renamePath( root.join( "before" ), root.join( "after" ) ).has_value() );
    fixture._listOpen[0]->push( FileWatcherAction::RenamedOldName, "before" );
    fixture._listOpen[0]->push( FileWatcherAction::RenamedNewName, "after" );
    fixture.runUntilIdle();

    receiver._uniqueSetFile.erase( "before" ); // 폴더 사건 자체는 받는 쪽이 폴더로 알아본다(확장자 없음)
    receiver._uniqueSetFile.erase( "after" );
    SW_EXPECT_TRUE( isSameSet( receiver._uniqueSetFile, listDiskFiles( root ) ) );
}

/**
 * @brief [FileChangeWatcherTest] 루트의 마지막 사건 뒤 조용함 시간 동안 조용해야 한 묶음으로 넘기고, 쓰기가 이어져도 최대 보류가 지나면 넘긴다
 * @details 변이: 조용함 시간 없이 프레임마다 넘기면 첫 `update` 에서 받는다. 최대 보류가 없으면 끊이지 않는 쓰기 동안 끝내 받지 못한다.
 */
SW_TEST_CASE( FileChangeWatcherTest, BatchesUntilQuiet )
{
    ServiceFixture     fixture{ 100, 1000 };
    Receiver           receiver;
    const Subscription watch   = fixture._service.watch( makeFolder( "Settle" ), ScanDepth::Recursive, {}, receiver.makeDelegate() );
    FakeWatcher&       watcher = *fixture._listOpen[0];
    fixture._service.update( atMilliseconds( 0 ) ); // 첫 스냅숏 짓기를 낸다
    FileChangeWatcherTestAccess::waitForScan( fixture._service );

    watcher.push( FileWatcherAction::Modified, "a.txt" );
    fixture._service.update( atMilliseconds( 10 ) );
    watcher.push( FileWatcherAction::Modified, "b.txt" );
    fixture._service.update( atMilliseconds( 60 ) );
    fixture._service.update( atMilliseconds( 159 ) ); // 마지막 사건 뒤 99 ms — 아직 쓰는 중으로 본다
    FileChangeWatcherTestAccess::waitForScan( fixture._service );
    fixture._service.update( atMilliseconds( 159 ) );
    SW_EXPECT_TRUE_MSG( receiver._listName.empty(), "changes were dispatched before the root was quiet for the quiet time" );
    fixture._service.update( atMilliseconds( 160 ) );
    FileChangeWatcherTestAccess::waitForScan( fixture._service );
    fixture._service.update( atMilliseconds( 161 ) );
    SW_EXPECT_TRUE( receiver._listName == ( vector<string>{ "a.txt", "b.txt" } ) );
    SW_EXPECT_EQUAL( 1u, receiver._batchCount ); // 둘이 한 묶음으로 한 번 불렸다

    // 50 ms 마다 쓰기가 이어져도 첫 사건 뒤 1000 ms 에 넘긴다.
    receiver._listName.clear();
    int64 nowMilliseconds = 200;
    for ( uint32 number = 0; nowMilliseconds < 1200; ++number, nowMilliseconds += 50 )
    {
        watcher.push( FileWatcherAction::Modified, makeFileName( number ) );
        fixture._service.update( atMilliseconds( nowMilliseconds ) );
        FileChangeWatcherTestAccess::waitForScan( fixture._service );
    }
    SW_EXPECT_TRUE_MSG( receiver._listName.empty(), "changes were dispatched before the max hold while writes kept coming" );
    watcher.push( FileWatcherAction::Modified, "last.txt" );
    fixture._service.update( atMilliseconds( 1200 ) );
    FileChangeWatcherTestAccess::waitForScan( fixture._service );
    fixture._service.update( atMilliseconds( 1201 ) );
    SW_EXPECT_EQUAL( size_t( 21 ), receiver._listName.size() );
}

/** @brief [FileChangeWatcherBenchTest] 사건 1 천 · 1 만 개를 감시 폴더 1 · 32 개에 한 번에 넣고 나눠 줄 때까지의 비용입니다. 폴더 하나에 1 만 개는 큐 상한을 넘어 리스캔이 돈다. */
SW_TEST_CASE( FileChangeWatcherBenchTest, BurstCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = FileChangeWatcherTestInternal;
    SW_EXPECT_TRUE( Internal::measureBurst( 1000, 1 ) );
    SW_EXPECT_TRUE( Internal::measureBurst( 1000, 32 ) );
    SW_EXPECT_TRUE( Internal::measureBurst( 10000, 1 ) );
    SW_EXPECT_TRUE( Internal::measureBurst( 10000, 32 ) );
}

SW_TEST_FILE_END()
