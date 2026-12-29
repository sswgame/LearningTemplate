#include "pch.h"

#include "Core/Base/atomic.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Asset/AssetHandle.h"
#include "Engine/Data/Asset/Cache/AssetLoadTable.h"
#include "Engine/Data/Asset/Cache/SharedAssetLoadOperation.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Engine/Data/Asset/Cache/SharedAssetRefTestAccess.h"

namespace sw
{
    /** @struct AssetLoadTableTestAccess @brief `AssetLoadTable` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetLoadTableTestAccess
    {
        template <typename Object, typename... Args>
        static decltype( auto ) countVersions( Object& self, Args&&... args )
        {
            return self.countVersions( std::forward<Args>( args )... );
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestAssetLoadTable )
using namespace sw;

// AssetLoadTableTest — 경로로 나눠 주는 에셋 표(스켈레톤 · 클립 · 리그 · 캐릭터 데이터가 쓴다): 같은 경로는 같은 객체, 마지막 사용자가 놓으면 사라짐,
// 다시 읽기는 새 판 넣기 하나(스냅숏은 옛 객체 그대로라 다른 스레드가 읽는 중에도 내용이 바뀌지 않는다, A-7. 따라가는 참조는 새 판을 본다), 읽기 실패는 옛 내용을 지킨다. 로드 함수는 가짜다(nogpu).

namespace
{
    struct FakeAsset
    {
        int32 _generation{ 0 };
    };

    int32 s_loadCount  = 0;
    bool  s_bLoadFails = false;

    bool loadFake( const sw::AssetID&, FakeAsset& outAsset )
    {
        if ( s_bLoadFails )
            return false;
        outAsset._generation = ++s_loadCount;
        return true;
    }

    struct FakeListAsset
    {
        sw::vector<uint8>                   _listByte;
        sw::shared_ptr<const FakeListAsset> _child;
    };

    constexpr size_t kFakeListBytes = size_t{ 64 } * 1024u;

    bool loadFakeList( const sw::AssetID&, FakeListAsset& outAsset )
    {
        const sw::vector<uint8> temporary( kFakeListBytes * 4u ); // 읽고 놓는 임시 버퍼는 세지 않는다
        outAsset._listByte.resize( kFakeListBytes );
        return temporary.empty() == false;
    }

    /** @brief 안에서 다른 에셋(같은 표의 "child")을 읽는 로더입니다. */
    sw::AssetLoadTable<sw::SharedAssetLoadPolicy<FakeListAsset>>* s_pListTable = nullptr;

    bool loadFakeParent( const sw::AssetID& assetID, FakeListAsset& outAsset )
    {
        return s_pListTable->loadAndIntern( "game/x/child.skeleton.xml", &loadFakeList, outAsset._child ) && loadFakeList( assetID, outAsset );
    }

    void resetFakeLoader()
    {
        s_loadCount  = 0;
        s_bLoadFails = false;
    }

    /** @brief 강한 참조 표의 정책입니다(프리팹 캐시 자리). 로드 작업 형식은 표의 진행 중 칸만 쓰므로 공유 에셋 것을 빌린다. */
    struct StrongFakePolicy
    {
        using ValueType                                = const FakeAsset;
        using LoadOperation                            = sw::SharedAssetLoadOperation<FakeAsset>;
        static constexpr sw::AssetRetention kRetention = sw::AssetRetention::Strong;

        static sw::string makeKey( sw::string_view path ) { return sw::string{ path }; }
    };

    struct LingeringFakePolicy;

    /** @brief 결과를 넣지 않는 로드입니다 — 진행 중 표에 키가 남아 테스트가 `finishLoad` 시점을 정한다. */
    class PendingLoadOperation final : public sw::AssetLoadOperation
    {
    public:
        explicit PendingLoadOperation( sw::string_view path )
            : AssetLoadOperation{ "PendingLoad", path, sw::MemoryTag::Asset }
            , _pAsset{}
        {
        }

    protected:
        [[nodiscard]] sw::expected<void> runLoad() override { return {}; }

    private:
        friend class sw::AssetLoadTable<LingeringFakePolicy>;

        sw::shared_ptr<FakeAsset> _pAsset;
    };

    /** @brief 유예 참조 표의 정책입니다(메시 캐시 자리). */
    struct LingeringFakePolicy
    {
        using ValueType                                = FakeAsset;
        using LoadOperation                            = PendingLoadOperation;
        static constexpr sw::AssetRetention kRetention = sw::AssetRetention::Lingering;

        static sw::string                           makeKey( sw::string_view path ) { return sw::string{ path }; }
        static sw::shared_ptr<PendingLoadOperation> createOperation( sw::string_view path ) { return sw::make_shared<PendingLoadOperation>( path ); }
        static void                                 joinLoading( PendingLoadOperation& /*operation*/ ) {}
        static bool                                 acceptLive( FakeAsset& /*live*/ ) { return true; }
    };

    struct FakeLoadPolicy;
    using FakeLoadTable = sw::AssetLoadTable<FakeLoadPolicy>;

    FakeLoadTable* s_pFakeLoadTable       = nullptr;
    int32          s_fakeLoadCount        = 0;
    bool           s_bRequestWhileLoading = false;

    /** @brief 표를 거쳐 읽는 가짜 로드입니다. `_bKeep` 은 메시의 CPU 정점 요청 자리다(읽는 동안 붙은 요청이 올린다). */
    class FakeLoadOperation final : public sw::AssetLoadOperation
    {
    public:
        FakeLoadOperation( sw::string_view path, bool bKeep )
            : AssetLoadOperation{ "FakeLoad", path, sw::MemoryTag::Asset }
            , _pAsset{}
            , _bKeep{ bKeep ? SW_TRUE : SW_FALSE }
        {
        }

        const sw::shared_ptr<FakeAsset>& getAsset() const { return _pAsset; }
        bool                             isKeep() const { return _bKeep != 0; }

    protected:
        [[nodiscard]] sw::expected<void> runLoad() override;

    private:
        friend class sw::AssetLoadTable<FakeLoadPolicy>;
        friend struct FakeLoadPolicy;

        sw::shared_ptr<FakeAsset> _pAsset;
        uint8                     _bKeep : 1;
    };

    sw::shared_ptr<FakeLoadOperation> s_pJoined;

    struct FakeLoadPolicy
    {
        using ValueType                                = FakeAsset;
        using LoadOperation                            = FakeLoadOperation;
        static constexpr sw::AssetRetention kRetention = sw::AssetRetention::Weak;

        static sw::string                        makeKey( sw::string_view path ) { return sw::string{ path }; }
        static sw::shared_ptr<FakeLoadOperation> createOperation( sw::string_view path, bool bKeep ) { return sw::make_shared<FakeLoadOperation>( path, bKeep ); }
        static void                              joinLoading( FakeLoadOperation& operation, bool bKeep )
        {
            if ( bKeep )
                operation._bKeep = SW_TRUE;
        }
        static bool acceptLive( FakeAsset& /*live*/, bool bKeep ) { return bKeep == false; }
    };

    sw::expected<void> FakeLoadOperation::runLoad()
    {
        ++s_fakeLoadCount;
        if ( s_bRequestWhileLoading )
        {
            s_bRequestWhileLoading = false;
            s_pJoined              = s_pFakeLoadTable->request( getPath(), sw::TaskExecutionThread::CallingThread, sw::CacheStatsHandle{}, true );
        }
        sw::shared_ptr<FakeAsset> loaded = sw::make_shared<FakeAsset>();
        loaded->_generation              = s_fakeLoadCount;
        _pAsset                          = s_pFakeLoadTable->finishLoad( getPath(), std::move( loaded ), 0, s_pFakeLoadTable->getGeneration() );
        return {};
    }
} // namespace

/**
 * @brief [AssetLoadTableTest] 같은 경로는 같은 객체를 나눠 주고, 마지막 사용자가 놓으면 표에서 사라져 다음 요청이 다시 읽는다
 */
SW_TEST_CASE( AssetLoadTableTest, SharesWhileHeld )
{
    resetFakeLoader();
    sw::AssetLoadTable<sw::SharedAssetLoadPolicy<FakeAsset>> table{ sw::MemoryTag::Asset };
    sw::shared_ptr<const FakeAsset>                          first;
    SW_REQUIRE_TRUE( table.loadAndIntern( "game/x/a.skeleton.xml", &loadFake, first ) );
    SW_EXPECT_TRUE( table.findLive( "game/x/a.skeleton.xml" ).get() == first.get() );
    SW_EXPECT_EQUAL( size_t( 1 ), table.countLive() );
    SW_EXPECT_TRUE( table.findLive( "game\\x\\a.skeleton.xml" ).get() == first.get() ); // 구분자는 맞춘 키로 찾는다

    first.reset();
    SW_EXPECT_EQUAL( size_t( 0 ), table.countLive() );
    SW_EXPECT_TRUE( table.findLive( "game/x/a.skeleton.xml" ) == nullptr );
    sw::shared_ptr<const FakeAsset> again;
    SW_REQUIRE_TRUE( table.loadAndIntern( "game/x/a.skeleton.xml", &loadFake, again ) );
    SW_EXPECT_EQUAL( 2, again->_generation );
}

/**
 * @brief [AssetLoadTableTest] 에셋마다 읽으며 남긴 바이트를 든다 — 안쪽 컨테이너는 세고, 놓은 임시 버퍼와 안에서 읽은 다른 에셋은 세지 않는다
 * @details 변이: 재는 구간이 안쪽 구간을 빼지 않으면 부모의 값이 두 벌이 되어 진다.
 */
SW_TEST_CASE( AssetLoadTableTest, LoadedBytesCountOwnContainersOnce )
{
    sw::AssetLoadTable<sw::SharedAssetLoadPolicy<FakeListAsset>> table{ sw::MemoryTag::Asset };
    s_pListTable = &table;
    sw::shared_ptr<const FakeListAsset> parent;
    SW_REQUIRE_TRUE( table.loadAndIntern( "game/x/parent.skeleton.xml", &loadFakeParent, parent ) );
    s_pListTable = nullptr;
    if ( sw::kMemoryTagScopesEnabled == false )
        return;
    for ( const utf8* pKey : { "game/x/parent.skeleton.xml", "game/x/child.skeleton.xml" } )
    {
        const uint64 bytes = table.findLoadedBytes( pKey );
        SW_EXPECT_TRUE( bytes >= kFakeListBytes );
        SW_EXPECT_TRUE( bytes < kFakeListBytes * 2u );
    }
    SW_EXPECT_EQUAL( uint64{ 0 }, table.findLoadedBytes( "game/x/unknown.skeleton.xml" ) );
}

/**
 * @brief [AssetLoadTableTest] 다시 읽기는 쥔 객체를 바꾸지 않고 새 객체를 새 판으로 넣는다 — 스냅숏(`shared_ptr`)은 옛 내용, 따라가는 참조와 다음 받기는 새 내용. 읽기 실패는 옛 내용을 지킨다
 */
SW_TEST_CASE( AssetLoadTableTest, ReloadLeavesSnapshotAndRefFollows )
{
    resetFakeLoader();
    sw::AssetLoadTable<sw::SharedAssetLoadPolicy<FakeAsset>> table{ sw::MemoryTag::Asset };
    sw::shared_ptr<const FakeAsset>                          held;
    SW_REQUIRE_TRUE( table.loadAndIntern( "game/x/b.clip", &loadFake, held ) );
    const sw::SharedAssetRef<FakeAsset> ref{ held, table.findVersion( held.get() ) };
    const uint32                        reloadsBefore = table.getReloadCount();

    s_bLoadFails = true;
    SW_EXPECT_FALSE( table.reloadShared( "game/x/b.clip", &loadFake ) );
    SW_EXPECT_TRUE( table.findLive( "game/x/b.clip" ).get() == held.get() ); // 읽지 못하면 표도 그대로
    SW_EXPECT_EQUAL( reloadsBefore, table.getReloadCount() );
    s_bLoadFails = false;

    SW_REQUIRE_TRUE( table.reloadShared( "game/x/b.clip", &loadFake ) );
    SW_EXPECT_EQUAL( 1, held->_generation ); // 스냅숏은 옛 객체 그대로
    SW_EXPECT_EQUAL( 2, ref->_generation );  // 따라가는 참조는 새 판
    SW_EXPECT_TRUE( table.findLive( "game/x/b.clip" ).get() == ref.get() );
    SW_EXPECT_TRUE( ref.snapshot().get() == ref.get() );
    SW_EXPECT_EQUAL( reloadsBefore + 1, table.getReloadCount() );

    // 스냅숏을 놓아도 참조가 옛 판을 쥐어 새 판이 산다. 한 번 더 다시 읽으면 사슬 끝을 본다.
    held.reset();
    SW_REQUIRE_TRUE( table.reloadShared( "game/x/b.clip", &loadFake ) );
    SW_EXPECT_EQUAL( 3, ref->_generation );
    SW_EXPECT_EQUAL( size_t( 1 ), table.countLive() );

    SW_EXPECT_FALSE( table.reloadShared( "game/x/none.clip", &loadFake ) ); // 아무도 쥐지 않은 경로
}

/**
 * @brief [AssetLoadTableTest] 여러 번 다시 읽어도 사슬 정리(`followRefs`)가 참조를 최신 판으로 옮기고, 프레임 경계 두 번(`collectRetired`) 뒤 살아 있는 판은 하나로 줄어든다
 */
SW_TEST_CASE( AssetLoadTableTest, ReloadsCollapseToOneVersion )
{
    resetFakeLoader();
    sw::AssetLoadTable<sw::SharedAssetLoadPolicy<FakeAsset>> table{ sw::MemoryTag::Asset };
    sw::shared_ptr<const FakeAsset>                          first;
    SW_REQUIRE_TRUE( table.loadAndIntern( "game/x/d.clip", &loadFake, first ) );
    const sw::SharedAssetRef<FakeAsset> ref{ first, table.findVersion( first.get() ) };
    const sw::SharedAssetRef<FakeAsset> copy      = ref; // 복사도 목록에 오른다
    const sw::weak_ptr<const FakeAsset> weakFirst = first;
    first.reset();
    for ( int32 i = 0; i < 5; ++i )
    {
        SW_REQUIRE_TRUE( table.reloadShared( "game/x/d.clip", &loadFake ) );
        SW_EXPECT_EQUAL( uint32( 2 ), table.followRefs() ); // 다시 읽은 직후 — 참조 둘을 옮긴다
        SW_EXPECT_EQUAL( 2 + i, ref->_generation );
    }
    SW_EXPECT_FALSE( weakFirst.expired() ); // 옮기며 놓은 옛 판은 프레임 경계 두 번까지 남는다
    SW_EXPECT_TRUE( sw::AssetLoadTableTestAccess::countVersions( table ) > size_t( 1 ) );
    (void)table.collectRetired();
    (void)table.collectRetired();
    SW_EXPECT_TRUE( weakFirst.expired() );
    SW_EXPECT_EQUAL( size_t( 1 ), sw::AssetLoadTableTestAccess::countVersions( table ) );
    SW_EXPECT_EQUAL( 6, ref->_generation );
    SW_EXPECT_EQUAL( 6, copy->_generation );
    SW_EXPECT_EQUAL( uint32( 0 ), table.followRefs() ); // 이미 최신이다
}

/**
 * @brief [AssetLoadTableTest] 참조를 모두 놓으면 표에서 사라지고, 빌린 참조(`borrow`)는 따라가지 않는다
 */
SW_TEST_CASE( AssetLoadTableTest, RefReleaseAndBorrow )
{
    resetFakeLoader();
    sw::AssetLoadTable<sw::SharedAssetLoadPolicy<FakeAsset>> table{ sw::MemoryTag::Asset };
    sw::shared_ptr<const FakeAsset>                          first;
    SW_REQUIRE_TRUE( table.loadAndIntern( "game/x/e.clip", &loadFake, first ) );
    sw::SharedAssetRef<FakeAsset> ref{ first, table.findVersion( first.get() ) };
    first.reset();
    SW_REQUIRE_TRUE( table.reloadShared( "game/x/e.clip", &loadFake ) );
    ref.reset();
    (void)table.collectRetired();
    (void)table.collectRetired();
    SW_EXPECT_EQUAL( size_t( 0 ), table.countLive() );
    SW_EXPECT_EQUAL( size_t( 0 ), sw::AssetLoadTableTestAccess::countVersions( table ) );

    const FakeAsset                     local{ 42 };
    const sw::SharedAssetRef<FakeAsset> borrowed = sw::SharedAssetRefTestAccess::borrow( &local );
    SW_EXPECT_TRUE( borrowed.get() == &local );
    SW_EXPECT_TRUE( borrowed.snapshot().get() == &local );  // 스냅숏을 쥐는 쪽(워커 일감)도 빌린 값을 읽는다
    SW_EXPECT_EQUAL( 0L, borrowed.snapshot().use_count() ); // 소유하지 않는다 — 수명은 빌려준 쪽이 지킨다
}

/**
 * @brief [AssetLoadTableTest] 워커가 쥔 스냅숏과 참조를 읽는 동안 게임 스레드가 다시 읽어도 스냅숏 내용은 바뀌지 않고 참조는 늘 온전한 판을 본다(TSan 이면 데이터 경쟁도 없다 — A-7)
 */
SW_TEST_CASE( AssetLoadTableTest, ReloadWhileWorkerReads )
{
    resetFakeLoader();
    sw::AssetLoadTable<sw::SharedAssetLoadPolicy<FakeAsset>> table{ sw::MemoryTag::Asset };
    sw::shared_ptr<const FakeAsset>                          held;
    SW_REQUIRE_TRUE( table.loadAndIntern( "game/x/c.clip", &loadFake, held ) );
    const sw::SharedAssetRef<FakeAsset> ref{ held, table.findVersion( held.get() ) };
    const int32                         seenGeneration = held->_generation;
    sw::atomic<bool>                    bStop{ false };
    sw::atomic<int32>                   changedCount{ 0 };
    sw::atomic<int32>                   backwardCount{ 0 };
    sw::thread                          reader{ sw::ThreadTestAccess::getKey(), "TestWorker", [&]
    {
        int32 lastRefGeneration = 0;
        while ( bStop.load( std::memory_order_acquire ) == false )
        {
            if ( held->_generation != seenGeneration )
                changedCount.fetch_add( 1, std::memory_order_relaxed );
            const int32 refGeneration = ref->_generation;
            if ( refGeneration < lastRefGeneration )
                backwardCount.fetch_add( 1, std::memory_order_relaxed );
            lastRefGeneration = refGeneration;
        }
    } };
    for ( int32 i = 0; i < 64; ++i )
    {
        // 다시 읽기와 사슬 정리는 참조를 쓴다(원자) — 워커가 그 참조를 읽는 중이어도 된다. 옛 판은 프레임 경계 전에는 놓지 않는다.
        SW_REQUIRE_TRUE( table.reloadShared( "game/x/c.clip", &loadFake ) );
        (void)table.followRefs();
    }
    bStop.store( true, std::memory_order_release );
    reader.join();
    SW_EXPECT_EQUAL( 0, changedCount.load( std::memory_order_relaxed ) );
    SW_EXPECT_EQUAL( 0, backwardCount.load( std::memory_order_relaxed ) );
    SW_EXPECT_EQUAL( seenGeneration, held->_generation );
    SW_EXPECT_EQUAL( 65, ref->_generation );
}

/**
 * @brief [AssetLoadTableTest] 유예 참조 표는 놓인 값을 `collectIdle` 의 N 번째 부름까지 남기고, 그 사이 다시 잡으면 셈을 처음부터 한다
 * @details 변이: 표가 쥐지 않으면 놓은 뒤 찾기가 비고, 다시 잡은 때 셈을 지우지 않으면 N 번보다 일찍 놓인다.
 */
SW_TEST_CASE( AssetLoadTableTest, LingeringTableReleasesIdleValuesAfterGrace )
{
    sw::AssetLoadTable<LingeringFakePolicy> table{ sw::MemoryTag::Asset };
    sw::shared_ptr<FakeAsset>               held = table.finishLoad( "game/x/m.mesh", sw::make_shared<FakeAsset>(), 0, table.getGeneration() );
    const FakeAsset* const                  pFirst = held.get();
    held.reset();
    SW_EXPECT_EQUAL( size_t( 0 ), table.collectIdle( 3 ) );
    SW_EXPECT_EQUAL( size_t( 0 ), table.collectIdle( 3 ) );

    held = table.findLive( "game/x/m.mesh" ); // 유예 안에 다시 잡으면 같은 객체다
    SW_EXPECT_TRUE( held.get() == pFirst );
    SW_EXPECT_EQUAL( size_t( 0 ), table.collectIdle( 3 ) );
    held.reset();
    SW_EXPECT_EQUAL( size_t( 0 ), table.collectIdle( 3 ) );
    SW_EXPECT_EQUAL( size_t( 0 ), table.collectIdle( 3 ) );
    SW_EXPECT_EQUAL( size_t( 1 ), table.collectIdle( 3 ) );
    SW_EXPECT_TRUE( table.findLive( "game/x/m.mesh" ) == nullptr );

    (void)table.finishLoad( "game/x/n.mesh", sw::make_shared<FakeAsset>(), 0, table.getGeneration() );
    SW_EXPECT_EQUAL( size_t( 1 ), table.collectIdle( 0 ) ); // 0 은 바로 놓는다
    SW_EXPECT_EQUAL( size_t( 0 ), table.countLive() );
}

/**
 * @brief [AssetLoadTableTest] 무효화(`dropRetention`) 때 읽는 중이던 로드의 결과와 쥔 쪽이 있던 값은 놓으면 바로 사라진다
 * @details 변이: 읽는 중인 키를 적지 않으면 옛 파일의 결과가 유예에 남고, 살아 있는 값을 `finishLoad` 가 다시 쥐면 둘째 단언이 진다.
 */
SW_TEST_CASE( AssetLoadTableTest, LingeringTableDoesNotHoldDroppedValues )
{
    sw::AssetLoadTable<LingeringFakePolicy> table{ sw::MemoryTag::Asset };
    const sw::CacheStatsHandle              stats{};

    // 읽는 중인 로드: 요청 → 무효화 → 결과 넣기
    const auto pOperation = table.request( "game/x/o.mesh", sw::TaskExecutionThread::CallingThread, stats );
    table.dropRetention();
    sw::shared_ptr<FakeAsset> loaded = table.finishLoad( "game/x/o.mesh", sw::make_shared<FakeAsset>(), 0, table.getGeneration() );
    loaded.reset();
    SW_EXPECT_TRUE( table.findLive( "game/x/o.mesh" ) == nullptr );

    // 쥔 쪽이 있는 값: 무효화 뒤에도 찾히고, 다시 넣어도 쥐지 않는다
    sw::shared_ptr<FakeAsset> held = table.finishLoad( "game/x/p.mesh", sw::make_shared<FakeAsset>(), 0, table.getGeneration() );
    table.dropRetention();
    SW_EXPECT_TRUE( table.findLive( "game/x/p.mesh" ).get() == held.get() );
    (void)table.finishLoad( "game/x/p.mesh", held, 0, table.getGeneration() );
    held.reset();
    SW_EXPECT_TRUE( table.findLive( "game/x/p.mesh" ) == nullptr );
}

/**
 * @brief [AssetLoadTableTest] 강한 참조 표는 쥔 쪽이 없어도 값을 남기고 `erase` · `clear` 로만 놓는다. 읽는 사이 표를 비우면 그 결과는 표에 들지 않고 요청한 쪽만 받는다
 * @details 변이: 강한 참조를 두지 않으면 놓은 뒤 찾기가 비고, 세대를 보지 않으면 비운 뒤 옛 결과가 다시 든다.
 */
SW_TEST_CASE( AssetLoadTableTest, StrongTableHoldsUntilErasedAndDropsStaleLoads )
{
    resetFakeLoader();
    sw::AssetLoadTable<StrongFakePolicy> table{ sw::MemoryTag::Asset };
    sw::shared_ptr<const FakeAsset>      held;
    SW_REQUIRE_TRUE( table.loadAndIntern( "game/x/p.prefab", &loadFake, held ) );
    const FakeAsset* const pFirst = held.get();
    held.reset();
    SW_EXPECT_TRUE( table.findLive( "game/x/p.prefab" ).get() == pFirst ); // 쥔 쪽이 없어도 표가 쥔다
    SW_EXPECT_EQUAL( size_t( 1 ), table.countLive() );
    uint32 heldCount = 99;
    table.forEachLive( [&heldCount]( const sw::string&, const FakeAsset&, uint32 referenceCount )
    { heldCount = referenceCount; } );
    SW_EXPECT_EQUAL( uint32( 0 ), heldCount ); // 표 자신의 몫은 쥔 쪽 수에서 뺀다

    table.erase( "game/x/p.prefab" );
    SW_EXPECT_TRUE( table.findLive( "game/x/p.prefab" ) == nullptr );

    const uint32                    staleGeneration = table.getGeneration();
    sw::shared_ptr<const FakeAsset> stale           = sw::make_shared<FakeAsset>();
    table.clear();
    const sw::shared_ptr<const FakeAsset> returned = table.finishLoad( "game/x/q.prefab", stale, 0, staleGeneration );
    SW_EXPECT_TRUE( returned.get() == stale.get() );                  // 요청한 쪽은 받는다
    SW_EXPECT_TRUE( table.findLive( "game/x/q.prefab" ) == nullptr ); // 비운 뒤의 옛 결과는 표에 들지 않는다
    SW_EXPECT_TRUE( table.finishLoad( "game/x/q.prefab", stale, 0, table.getGeneration() ).get() == stale.get() );
    SW_EXPECT_TRUE( table.findLive( "game/x/q.prefab" ).get() == stale.get() );
}

/**
 * @brief [AssetLoadTableTest] 읽는 중에 온 같은 경로 요청은 그 로드에 붙고(정책의 `joinLoading`), 표의 값은 정책이 받아 줄 때만 읽지 않고 준다(`acceptLive`). 빈 경로는 실패한 로드다
 * @details 변이: 진행 중 표를 보지 않으면 붙은 요청이 새 로드가 되어 읽기 횟수가 늘고, `acceptLive` 를 묻지 않으면 거절할 요청이 읽지 않은 값을 받는다.
 */
SW_TEST_CASE( AssetLoadTableTest, RequestJoinsLoadingAndAsksPolicyForLive )
{
    FakeLoadTable table{ sw::MemoryTag::Asset };
    s_pFakeLoadTable       = &table;
    s_fakeLoadCount        = 0;
    s_bRequestWhileLoading = true;
    const sw::CacheStatsHandle stats{};
    const sw::string_view      path = "game/x/f.fake";

    const sw::shared_ptr<FakeLoadOperation> first = table.request( path, sw::TaskExecutionThread::CallingThread, stats, false );
    SW_REQUIRE_TRUE( first->getState() == sw::AsyncLoadState::Ready );
    SW_EXPECT_TRUE( s_pJoined.get() == first.get() ); // 읽는 중 요청은 같은 로드 작업
    SW_EXPECT_TRUE( first->isKeep() );                // 붙은 요청이 로드에 남긴 것
    SW_EXPECT_EQUAL( 1, s_fakeLoadCount );

    const sw::shared_ptr<FakeLoadOperation> again = table.request( path, sw::TaskExecutionThread::CallingThread, stats, false );
    SW_EXPECT_TRUE( again->getState() == sw::AsyncLoadState::Ready );
    SW_EXPECT_TRUE( again->getAsset().get() == first->getAsset().get() );
    SW_EXPECT_EQUAL( 1, s_fakeLoadCount ); // 표의 값을 받아 읽지 않는다

    const sw::shared_ptr<FakeLoadOperation> kept = table.request( path, sw::TaskExecutionThread::CallingThread, stats, true );
    SW_EXPECT_EQUAL( 2, s_fakeLoadCount );                               // 정책이 거절하면 파일을 다시 읽는다
    SW_EXPECT_TRUE( kept->getAsset().get() == first->getAsset().get() ); // 넣을 때는 먼저 든 값을 받는다

    const sw::shared_ptr<FakeLoadOperation> empty = table.request( "", sw::TaskExecutionThread::CallingThread, stats, false );
    SW_EXPECT_TRUE( empty->getState() == sw::AsyncLoadState::Failed );

    s_pJoined.reset();
    s_pFakeLoadTable = nullptr;
}

SW_TEST_FILE_END()
