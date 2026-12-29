#include "pch.h"

#include "Core/Time/IClock.h"

#include "Engine/Data/Content/Pack/PackChunkLoader.h"
#include "Engine/Data/Content/Pack/PackChunkManifest.h"
#include "Engine/Data/Content/Pack/PackManager.h"

#include "Foundation/AsyncFile/IContentFileSource.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/Pack/PackTestUtil.h"

SW_TEST_FILE_BEGIN( TestPackChunkLoader )

// 청크 받기는 시한과 재시도 횟수로 묶인다. 콜백을 끝내 부르지 않는 받기가 씬 열기를 영원히 Pending 으로 두지 않는다.

using namespace sw;

namespace
{
    /** @brief 받기를 세기만 하고 끝내 콜백을 부르지 않는 받기입니다. */
    class SilentPackChunkSource final : public IPackChunkSource
    {
    public:
        explicit SilentPackChunkSource( uint32& inoutFetchCount )
            : _fetchCount{ inoutFetchCount }
        {
        }

        void fetch( const PackChunkPackFile& pack, const AbsolutePath& localPath, PackChunkFetchDoneDelegate onDone ) override
        {
            (void)pack;
            (void)localPath;
            (void)onDone;
            ++_fetchCount;
        }

    private:
        uint32& _fetchCount;
    };
} // namespace

SW_TEST_CASE( PackChunkLoaderTest, FetchThatNeverFinishesTimesOutAndGivesUp )
{
    PackManager::FolderScan scan;
    scan._packsFolder             = test::TestRunner::makeScratchPath( "ChunkLoaderPacks" ); // 기동 팩 하나만 있다. 청크 팩은 모두 받아야 한다
    const AbsolutePath enginePack = scan._packsFolder.join( "engine" ).join( "engine.pack" );
    PackChunkManifest  manifest;
    SW_REQUIRE_TRUE( manifest.addChunk( PackChunkManifest::Files{ "game_a.scene_one", { { "game_a.scene_one.0.pack" } } }, "test" ) );
    SW_REQUIRE_TRUE( manifest.addScene( PackSceneEntry{ "game/a/maps/one.scene.xml", { "game_a.scene_one" } }, "test" ) );
    vector<uint8> manifestBytes;
    manifest.makeBytes( manifestBytes );
    SW_REQUIRE_TRUE( PackTestUtil::writeManifestPack( enginePack, "engine", manifestBytes ) );
    scan._listDomainFile.push_back( enginePack );
    const DiskContentFileSource diskSource;
    PackManager                 packs{ diskSource };
    SW_REQUIRE_TRUE( packs.mountPackFolder( scan ).has_value() ); // 청크 목록 · 팩 폴더는 마운트가 성공해야 받는다

    ManualClock     clock{ MonotonicMilliseconds{ 1000 } };
    uint32          fetchCount = 0;
    PackChunkLoader loader{ packs, make_unique<SilentPackChunkSource>( fetchCount ), clock };
    const auto      prepare = [&loader]()
    {
        vector<string> listToMount;
        return loader.prepareScene( "game/a/maps/one.scene.xml", listToMount );
    };

    SW_EXPECT_TRUE( prepare() == AsyncLoadState::Pending );
    SW_EXPECT_EQUAL( 1u, fetchCount );
    SW_EXPECT_TRUE( prepare() == AsyncLoadState::Pending ); // 시한 안에서는 다시 걸지 않는다
    SW_EXPECT_EQUAL( 1u, fetchCount );

    SW_EXPECT_LOG( "PackChunkLoader.FetchTimedOut" );
    clock.advance( PackChunkLoader::kFetchTimeout );
    SW_EXPECT_TRUE( prepare() == AsyncLoadState::Failed );
    SW_EXPECT_TRUE( prepare() == AsyncLoadState::Pending ); // 다시 걸 간격 동안은 받지 않는다
    SW_EXPECT_EQUAL( 1u, fetchCount );

    for ( uint32 attempt = 2; attempt <= PackChunkLoader::kMaxFetchCount; ++attempt )
    {
        clock.advance( PackChunkLoader::kRetryDelay * static_cast<int64>( attempt - 1 ) );
        SW_EXPECT_TRUE( prepare() == AsyncLoadState::Pending );
        SW_EXPECT_EQUAL( attempt, fetchCount );
        clock.advance( PackChunkLoader::kFetchTimeout );
        SW_EXPECT_TRUE( prepare() == AsyncLoadState::Failed );
    }

    SW_EXPECT_LOG( "PackChunkLoader.FetchGaveUp" );
    clock.advance( PackChunkLoader::kRetryDelay * static_cast<int64>( PackChunkLoader::kMaxFetchCount ) );
    SW_EXPECT_TRUE( prepare() == AsyncLoadState::Failed );
    SW_EXPECT_EQUAL( PackChunkLoader::kMaxFetchCount, fetchCount );
}

SW_TEST_FILE_END()
