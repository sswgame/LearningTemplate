#include "pch.h"

#include "Core/Base/atomic.h"
#include "Core/File/FileUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/AssetStreamingQueueSubsystem.h"
#include "Engine/Data/Asset/PreloadJob.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"

#include "Foundation/AsyncFile/IContentFileSource.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Core/File/PlatformFileUtilTestAccess.h"
#include "Unit/Engine/Data/Asset/AssetPinSetTestAccess.h"
#include "Unit/Engine/Data/Asset/AssetStreamingQueueSubsystemTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Rendering/Graphics/Mesh/MeshAssetFormatTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestPreloadJobReadOnce )

using namespace sw;

namespace
{
    /** @struct PreloadJobTestAccess @brief `PreloadJob` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PreloadJobTestAccess
    {
        static constexpr const utf8* kStateField = "_state";

        static const vector<string>& getFailedAssets( const PreloadJob& self )
        {
            return test::ReflectedFieldRead::readReference<shared_ptr<PreloadJob::State>>( self, kStateField )->_listFailed;
        }
        static const AssetPinSet* findPins( const PreloadJob& self ) { return test::ReflectedFieldRead::readReference<shared_ptr<PreloadJob::State>>( self, kStateField )->_pPins.get(); }
    };
} // namespace

// PreloadJobTest — (메시 층에 둔다: 메시 파일을 지어야 한다) 프리로드 세트: 고정하는 종류(메시)는 캐시의 로드가 곧 읽기라 파일을 한 번만 읽는다(감사 A-19). 읽기는 지금 콘텐츠 소스를 감싼 가짜가 센다(nogpu).

namespace
{
    /** @brief 지금 콘텐츠 소스에 넘기며 이름이 @p fileName 으로 끝나는 파일의 읽기(통째 · 글 · 비동기 · 구간)를 셉니다. 열기는 읽기가 아니다. */
    class CountingContentFileSource final : public IContentFileSource
    {
    public:
        CountingContentFileSource( const IContentFileSource& inner, string_view fileName )
            : _inner{ inner }
            , _fileName{ fileName }
            , _readCount{ 0 }
        {
        }

        uint32 getReadCount() const { return _readCount.load(); }

        AsyncFileHandle open( const DiskPath& path ) const override { return _inner.open( path ); }
        bool            isFile( const DiskPath& path ) const override { return _inner.isFile( path ); }
        bool            isFolder( const DiskPath& path ) const override { return _inner.isFolder( path ); }
        bool            collectFiles( const DiskPath& folder, vector<DiskPath>& outListPath ) const override { return _inner.collectFiles( folder, outListPath ); }
        bool            readFile( const DiskPath& path, ByteRange range, vector<uint8>& outBytes ) const override
        {
            count( path.str() );
            return _inner.readFile( path, range, outBytes );
        }
        AsyncReadHandle readAsync( AsyncFileIOSubsystem& io, const DiskPath& path, ByteRange range, Priority priority, AsyncReadCompleteDelegate onComplete ) const override
        {
            count( path.str() );
            return _inner.readAsync( io, path, range, priority, std::move( onComplete ) );
        }

    private:
        void count( string_view path ) const
        {
            if ( path.size() >= _fileName.size() && path.substr( path.size() - _fileName.size() ) == _fileName )
                ++_readCount; // 읽기는 워커 · IO 스레드에서도 온다
        }

    private:
        const IContentFileSource& _inner;
        string                    _fileName;
        mutable atomic<uint32>    _readCount;
    };

    /** @brief 삼각형 하나짜리 `.mesh` 내용입니다. */
    MeshAssetData makeTriangle()
    {
        MeshAssetData data{};
        data._listVertex.resize( 3 );
        const float32 arrPosition[3][2] = {
            {0.0f, 0.0f},
            {1.0f, 0.0f},
            {0.0f, 1.0f}
        };
        for ( uint32 index = 0; index < 3; ++index )
        {
            data._listVertex[index]._arrPosition[0] = arrPosition[index][0];
            data._listVertex[index]._arrPosition[1] = arrPosition[index][1];
            data._listVertex[index]._arrNormal[2]   = 1.0f;
            data._listVertex[index]._arrColor[3]    = 1.0f;
        }
        data._listIndex = vector<uint32>{ 0, 1, 2 };
        return data;
    }
} // namespace

/**
 * @brief [PreloadJobTest] 고정을 켠 프리로드는 메시 파일을 한 번만 읽고 그 메시를 붙든다
 * @details 예전에는 큐가 바이트를 읽어 버린 뒤 고정(`pinAsset`)의 로드가 같은 파일을 다시 읽었다(읽기 2).
 */
SW_TEST_CASE( PreloadJobTest, PinnedAssetIsReadOnce )
{
    constexpr const utf8*           kFileName = "preloadreadonce.mesh";
    const test::ScopedScratchDomain domain;
    vector<uint8>                   bytes;
    MeshAssetFormatTestAccess::makeBytes( makeTriangle(), bytes );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( kFileName ), bytes ).has_value() );
    const string path = test::ScopedScratchDomain::makeID( kFileName ).str();

    AssetPaths&                     paths = engine::EngineScopeUtil::getSubsystem<AssetPaths>();
    const CountingContentFileSource counter{ paths.getFileSource(), kFileName };
    const Subscription              bind = paths.setFileSource( &counter );

    AssetStreamingQueueSubsystem queue;
    {
        PreloadJob preload{ vector<string>{ path }, Priority::Normal, 4 };
        preload.enablePinning( engine::EngineScopeUtil::getSubsystem<AssetManager>(), uint64{ 1 } << 20 );
        SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&]()
        {
            preload.update( queue );
            queue.update();
            return preload.isComplete();
        } ) );

        SW_EXPECT_TRUE( PreloadJobTestAccess::getFailedAssets( preload ).empty() );
        SW_REQUIRE_TRUE( PreloadJobTestAccess::findPins( preload ) != nullptr );
        SW_EXPECT_TRUE( AssetPinSetTestAccess::contains( *PreloadJobTestAccess::findPins( preload ), path ) );
        SW_EXPECT_EQUAL( static_cast<uint64>( bytes.size() ), AssetPinSetTestAccess::getPinnedBytes( *PreloadJobTestAccess::findPins( preload ) ) );
        SW_EXPECT_EQUAL( 1u, counter.getReadCount() );
    }
    AssetStreamingQueueSubsystemTestAccess::shutdown( queue );
}

/**
 * @brief [PreloadJobTest] 결함: 미리 읽기가 붙든 에셋의 크기를 게임 스레드에서 파일을 열어 찾아, 플레이 중에 하위 레벨을 얹으면 붙든 파일마다 동기 열기가 한 번 있었다
 * @details 변이: 디스크 소스의 `findFileSize` 를 지우면(기본 구현이 연다) 연 수가 1 이다.
 */
SW_TEST_CASE( PreloadJobTest, AssetSizeIsFoundWithoutOpeningTheFile )
{
    constexpr const utf8*           kFileName = "preloadsize.bin";
    const test::ScopedScratchDomain domain;
    const vector<uint8>             bytes( 7, uint8{ 1 } );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( kFileName ), bytes ).has_value() );

    const test::ScopedFileOpenCounter counter;
    const optional<uint64>            size = AssetIO::findAssetSize( test::ScopedScratchDomain::makeID( kFileName ) );
    SW_EXPECT_EQUAL( static_cast<uint64>( bytes.size() ), size.value_or( 0 ) );
    SW_EXPECT_EQUAL( 0u, counter.getOpenCount() );
}

SW_TEST_FILE_END()
