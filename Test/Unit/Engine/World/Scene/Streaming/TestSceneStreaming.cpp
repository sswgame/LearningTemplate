// SceneStreamingTest — 씬 스트리밍(감사 A-13): 시간 예산으로 나눈 짓기가 한 번에 지은 것과 같고, 내렸다 올린 셀이 바뀐 상태(런타임 칸 포함)를 지키며, 읽는 중에 내리면 취소되고 새지 않는다.
// 셀 경계(설계 "스트리밍 셀 경계 정합 · 저장"): 걸어 나간 오브젝트 · 런타임 스폰은 자리의 셀을 따르고, 세이브 몫은 비운 매니저 위에서 셀 상태를 되살린다.
#include "pch.h"

#include "Core/Base/atomic.h"
#include "Core/Concurrency/Futex.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/NetObjectTableSubsystem.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/SceneSubLevelSubsystem.h"
#include "Engine/World/Scene/Streaming/SceneStreamingSubsystem.h"

#include "Foundation/AsyncFile/AsyncFileIOSubsystem.h"
#include "Foundation/AsyncFile/IContentFileSource.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Object/Component/StateHashTestComponent.h"
#include "Unit/Engine/World/Object/GameObject/GameObjectTestCount.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"
#include "Unit/Engine/World/Scene/SceneDocumentTestAccess.h"
#include "Unit/Engine/World/Scene/SceneSettingsFixture.h"
#include "Unit/Engine/World/Scene/SceneTestNode.h"
#include "Unit/Foundation/Reflection/ValidationContextTestAccess.h"

SW_TEST_FILE_BEGIN( TestSceneStreaming )

using namespace sw;

namespace
{
    struct SceneStreamingTestUtil
    {
        static constexpr uint32 kWholeBudgetMicroseconds = 1'000'000'000u; ///< 한 프레임에 모두 짓는 예산
        static constexpr uint32 kCellCount               = 3;
        static constexpr uint32 kGameObjectsPerCell      = 2;

        /**
         * @brief 셀 (0,0) · (1,0) · … 에 씬 오브젝트 @p sceneObjectsPerCell 개씩(파일 id 1 부터)인 스트리밍 문서입니다. 셀 한 변 10 m, 로딩 반경 6 m.
         * @details 셀 x 의 씬 오브젝트는 x*10+2 · x*10+8 · 그 뒤는 x*10+3..7 자리(z 5)다.
         */
        static SceneDocument makeDocument( uint32 budgetMicroseconds, uint32 cellCount = kCellCount, uint32 sceneObjectsPerCell = kGameObjectsPerCell )
        {
            SceneDocument doc{};
            doc._name                                        = "Streamed";
            doc._sceneSettings._bStreaming                   = true;
            doc._sceneSettings._cellGrid._cellSize           = 10.0f;
            doc._sceneSettings._cellGrid._loadingRadius      = 6.0f;
            doc._sceneSettings._unloadMargin                 = 0.0f;
            doc._sceneSettings._maxCellLoadsPerFrame         = 4;
            doc._sceneSettings._addToWorldBudgetMicroseconds = budgetMicroseconds;
            doc._bValid                                      = true;
            uint64 fileID                                    = 1;
            for ( int32 x = 0; x < static_cast<int32>( cellCount ); ++x )
            {
                SceneDocument::StreamingCell cell{};
                cell._cell = StreamingCellCoord{ x, 0 };
                for ( uint32 gameObjectIndex = 0; gameObjectIndex < sceneObjectsPerCell; ++gameObjectIndex )
                {
                    const int32                            offset = gameObjectIndex == 0 ? 2 : ( gameObjectIndex == 1 ? 8 : 3 + static_cast<int32>( gameObjectIndex % 5 ) );
                    fixed_string<constant::buffer::kMax32> position;
                    formatstring( position, "%#,0,5", static_cast<int64>( x * 10 + offset ) );
                    fixed_string<constant::buffer::kMax32> name;
                    formatstring( name, "Crate%#", static_cast<int64>( fileID ) );
                    cell._listGameObjectNode.push_back( test::SceneTestNode::make( fileID, name, position ) );
                    fileID += 1;
                }
                doc._listStreamingCell.push_back( std::move( cell ) );
            }
            return doc;
        }

        /** @brief 파일 id @p fileID 의 살아 있는 오브젝트입니다. 없으면 nullptr 입니다. */
        static GameObject* findByFileID( Scene& scene, uint64 fileID )
        {
            ObjectSavedIDMap mapSavedID;
            scene.collectSavedIDMap( mapSavedID );
            for ( const auto& [objectID, savedID] : mapSavedID )
            {
                GameObject* pObject = savedID == fileID ? scene.getObjectManager()->findGameObjectByID( objectID ) : nullptr;
                if ( pObject != nullptr && pObject->isPendingDestroy() == false )
                    return pObject;
            }
            return nullptr;
        }

        static float3 findPosition( Scene& scene, uint64 fileID )
        {
            const GameObject*     pObject = findByFileID( scene, fileID );
            const SceneComponent* pScene  = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            SW_EXPECT_TRUE( pScene != nullptr );
            return pScene != nullptr ? pScene->getLocalPosition() : float3{};
        }

        static void setSource( SceneStreamingSubsystem& streaming, const float3& position )
        {
            const StreamingSource source{ position, streaming.getHostGrid().getLoadingRadius(), Priority::Normal };
            SW_EXPECT_TRUE( streaming.setExternalSources( span<const StreamingSource>( &source, 1 ) ) );
        }

        static uint32 countNamed( GameObjectManager& objects, const utf8* pName ) { return test::GameObjectTestCount::countLiveNamed( objects, pName ); }
    };
    using Util = SceneStreamingTestUtil;

    /**
     * @brief 지금 콘텐츠 소스에 넘기되 이름이 @p fileName 으로 끝나는 파일의 구간 읽기는 완료를 문(`release`)이 열릴 때까지 붙든다 — 읽기가 "진행 중" 인 동안을 테스트가 정한다.
     * @details 붙든 완료는 IO · 태스크 워커에서 기다린다. 사라질 때 문을 열고 걸린 읽기가 모두 끝나기를 기다린다(완료가 이 객체를 가리킨다).
     */
    class LatchedContentFileSource final : public IContentFileSource
    {
    public:
        LatchedContentFileSource( const IContentFileSource& inner, string_view fileName )
            : _inner{ inner }
            , _fileName{ fileName }
            , _latch{ 0 }
        {
        }
        ~LatchedContentFileSource() override
        {
            release();
            engine::EngineScopeUtil::getSubsystem<AsyncFileIOSubsystem>().waitIdle();
        }
        LatchedContentFileSource( const LatchedContentFileSource& )            = delete;
        LatchedContentFileSource& operator=( const LatchedContentFileSource& ) = delete;

        /** @brief 문을 엽니다 — 붙든 완료와 그 뒤의 완료가 지나간다. */
        void release()
        {
            _latch.store( 1 );
            Futex::wakeAll( _latch );
        }

        AsyncFileHandle open( const DiskPath& path ) const override { return _inner.open( path ); }
        bool            isFile( const DiskPath& path ) const override { return _inner.isFile( path ); }
        bool            isFolder( const DiskPath& path ) const override { return _inner.isFolder( path ); }
        bool            collectFiles( const DiskPath& folder, vector<DiskPath>& outListPath ) const override { return _inner.collectFiles( folder, outListPath ); }
        bool            readFile( const DiskPath& path, ByteRange range, vector<uint8>& outBytes ) const override { return _inner.readFile( path, range, outBytes ); }
        AsyncReadHandle readAsync( AsyncFileIOSubsystem& io, const DiskPath& path, ByteRange range, Priority priority, AsyncReadCompleteDelegate onComplete ) const override
        {
            const string_view text     = path.str();
            const bool        bLatched = range.isWhole() == false && text.size() >= _fileName.size() && text.substr( text.size() - _fileName.size() ) == _fileName;
            if ( bLatched == false )
                return _inner.readAsync( io, path, range, priority, std::move( onComplete ) );
            return _inner.readAsync( io, path, range, priority, SW_DELEGATE_LAMBDA( AsyncReadCompleteDelegate, [this, pOnComplete = make_shared<const AsyncReadCompleteDelegate>( std::move( onComplete ) )]( AsyncReadResult& result )
            {
                while ( _latch.load() == 0 )
                {
                    Futex::wait( _latch, 0 );
                }
                if ( pOnComplete->isBound() )
                    ( *pOnComplete )( result );
            } ) );
        }

    private:
        const IContentFileSource& _inner;
        string                    _fileName;
        mutable atomic<uint32>    _latch; ///< 0 이면 붙든다
    };
} // namespace

/**
 * @brief [SceneStreamingTest] 예산이 작으면 오브젝트 많은 셀 하나의 짓기가 씬 오브젝트 단위로 여러 프레임에 나뉘고, 다 짓기 전에는 드러나지 않으며, 결과(이름 · 자리)는 한 번에 지은 것과 같다
 */
SW_TEST_CASE( SceneStreamingTest, SmallBudgetSplitsCellAcrossFramesHiddenUntilDone )
{
    constexpr uint32                         kGameObjectCount = 24;
    const test::ScopedDeterministicRunPolicy policy{ false };
    const float3                             source{ 5.0f, 0.0f, 5.0f }; // 셀 (0,0) 하나뿐이다
    const StreamingCellCoord                 cell{ 0, 0 };

    Scene sliced{ "Sliced" };
    SW_REQUIRE_TRUE( sliced.instantiate( Util::makeDocument( 1u, 1, kGameObjectCount ) ) ); // 씬 오브젝트 하나가 1 us 보다 오래 걸린다 — 프레임마다 하나씩 짓는다
    SceneStreamingSubsystem& slicedStreaming = sliced.getObjectManager()->getSubsystem<SceneStreamingSubsystem>();
    Util::setSource( slicedStreaming, source );
    slicedStreaming.update( GameSeconds{ 0.0f } );
    SW_EXPECT_FALSE( slicedStreaming.getHostGrid().isCellLoaded( cell ) );
    SW_EXPECT_TRUE( Util::findByFileID( sliced, 1 ) == nullptr ); // 지었지만 드러나지 않았다(순회 밖)
    uint32 frameCount = 1;
    while ( slicedStreaming.getHostGrid().isCellLoaded( cell ) == false && frameCount < kGameObjectCount + 2 )
    {
        slicedStreaming.update( GameSeconds{ 0.0f } );
        frameCount += 1;
    }
    SW_REQUIRE_TRUE( slicedStreaming.getHostGrid().isCellLoaded( cell ) );
    SW_EXPECT_TRUE( frameCount > 1 );

    Scene whole{ "Whole" };
    SW_REQUIRE_TRUE( whole.instantiate( Util::makeDocument( Util::kWholeBudgetMicroseconds, 1, kGameObjectCount ) ) );
    SceneStreamingSubsystem& wholeStreaming = whole.getObjectManager()->getSubsystem<SceneStreamingSubsystem>();
    Util::setSource( wholeStreaming, source );
    wholeStreaming.update( GameSeconds{ 0.0f } );
    SW_REQUIRE_TRUE( wholeStreaming.getHostGrid().isCellLoaded( cell ) );

    for ( uint64 fileID = 1; fileID <= kGameObjectCount; ++fileID )
    {
        const GameObject* pSliced = Util::findByFileID( sliced, fileID );
        const GameObject* pWhole  = Util::findByFileID( whole, fileID );
        SW_REQUIRE_TRUE( pSliced != nullptr && pWhole != nullptr );
        SW_EXPECT_TRUE( pSliced->getName() == pWhole->getName() );
        const float3 slicedPosition = Util::findPosition( sliced, fileID );
        const float3 wholePosition  = Util::findPosition( whole, fileID );
        SW_EXPECT_EQUAL( wholePosition._x, slicedPosition._x );
        SW_EXPECT_EQUAL( wholePosition._z, slicedPosition._z );
    }
}

/**
 * @brief [SceneStreamingTest] 나눠 짓는 중에 모듈을 내리면 짓던 셀을 버린다 — 숨긴 오브젝트가 남지 않고, 셀은 내린 상태로 돌아가 다음 갱신에서 처음부터 다시 짓는다
 * @details 숨긴 오브젝트는 순회 밖이라 모듈 컴포넌트 지우기(`destroyComponentsOfModule`)가 보지 못했다. 그 모듈 형식의 컴포넌트가 셀이 드러날 때 vtable 없이 남았다.
 */
SW_TEST_CASE( SceneStreamingTest, ModuleUnloadAbandonsCellBuild )
{
    constexpr uint32                         kGameObjectCount = 6;
    const test::ScopedDeterministicRunPolicy policy{ false };
    const StreamingCellCoord                 cell{ 0, 0 };
    Scene                                    scene{ "Sliced" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeDocument( 1u, 1, kGameObjectCount ) ) ); // 프레임마다 씬 오브젝트 하나
    GameObjectManager&       objects   = *scene.getObjectManager();
    SceneStreamingSubsystem& streaming = objects.getSubsystem<SceneStreamingSubsystem>();
    Util::setSource( streaming, float3{ 5.0f, 0.0f, 5.0f } );
    streaming.update( GameSeconds{ 0.0f } );
    streaming.update( GameSeconds{ 0.0f } );
    SW_REQUIRE_FALSE( streaming.getHostGrid().isCellLoaded( cell ) ); // 짓는 중이다

    (void)objects.destroyComponentsOfModule( "SceneStreamingTestModule", ObjectDestructionTestAccess::getKey() ); // 형식이 없는 이름이어도 짓던 셀은 버린다
    SW_EXPECT_FALSE( streaming.getHostGrid().isCellLoaded( cell ) );
    SW_EXPECT_EQUAL( 0u, Util::countNamed( objects, "Crate1" ) );

    uint32 frameCount = 0;
    while ( streaming.getHostGrid().isCellLoaded( cell ) == false && frameCount < kGameObjectCount * 4 )
    {
        streaming.update( GameSeconds{ 0.0f } );
        frameCount += 1;
    }
    SW_REQUIRE_TRUE( streaming.getHostGrid().isCellLoaded( cell ) );
    for ( uint64 fileID = 1; fileID <= kGameObjectCount; ++fileID )
    {
        SW_EXPECT_TRUE( Util::findByFileID( scene, fileID ) != nullptr );
    }
    SW_EXPECT_EQUAL( 1u, Util::countNamed( objects, "Crate1" ) ); // 버린 짓기의 오브젝트가 겹쳐 남지 않았다
}

/** @brief [SceneStreamingTest] 내렸다 다시 올린 셀은 플레이 중 바뀐 상태(자리)를 지키고, 플레이 중 지운 오브젝트는 다시 생기지 않는다 */
SW_TEST_CASE( SceneStreamingTest, ReloadedCellKeepsChangedState )
{
    const test::ScopedDeterministicRunPolicy policy{ false };
    Scene                                    scene{ "Kept" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeDocument( Util::kWholeBudgetMicroseconds ) ) );
    GameObjectManager&       objects   = *scene.getObjectManager();
    SceneStreamingSubsystem& streaming = objects.getSubsystem<SceneStreamingSubsystem>();
    Util::setSource( streaming, float3{ 5.0f, 0.0f, 5.0f } );
    streaming.update( GameSeconds{ 0.0f } );
    SW_REQUIRE_TRUE( streaming.getHostGrid().isCellLoaded( StreamingCellCoord{ 0, 0 } ) );

    GameObject* pMoved = Util::findByFileID( scene, 1 );
    GameObject* pGone  = Util::findByFileID( scene, 2 );
    SW_REQUIRE_TRUE( pMoved != nullptr && pGone != nullptr && pMoved->getPrimarySceneComponent() != nullptr );
    pMoved->getPrimarySceneComponent()->setLocalPosition( float3{ 1.0f, 2.0f, 3.0f } );
    objects.destroyGameObject( pGone );

    Util::setSource( streaming, float3{ 500.0f, 0.0f, 500.0f } );
    streaming.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 0u, streaming.getHostGrid().getLoadedCellCount() );
    SW_EXPECT_TRUE( Util::findByFileID( scene, 1 ) == nullptr );
    objects.processDeferredDestruction( ObjectDestructionTestAccess::getKey() ); // 내린 오브젝트의 이름을 비운다 — 다시 지은 오브젝트가 같은 이름을 받는다

    Util::setSource( streaming, float3{ 5.0f, 0.0f, 5.0f } );
    streaming.update( GameSeconds{ 0.0f } );
    SW_REQUIRE_TRUE( streaming.getHostGrid().isCellLoaded( StreamingCellCoord{ 0, 0 } ) );
    const float3 position = Util::findPosition( scene, 1 );
    SW_EXPECT_EQUAL( 1.0f, position._x );
    SW_EXPECT_EQUAL( 2.0f, position._y );
    SW_EXPECT_EQUAL( 3.0f, position._z );
    SW_EXPECT_TRUE( Util::findByFileID( scene, 2 ) == nullptr ); // 지운 것은 지운 채다
    SW_EXPECT_TRUE( Util::findByFileID( scene, 3 ) != nullptr ); // 다른 셀(반경 안의 (1,0))은 문서 그대로 다시 올랐다
}

/** @brief [SceneStreamingTest] 링크 원천은 바깥 원천에 더해 먼 셀을 올리고, 비우면 그 셀만 내린다 */
SW_TEST_CASE( SceneStreamingTest, LinkSourceLoadsFarCellBesideViewer )
{
    const test::ScopedDeterministicRunPolicy policy{ false };
    Scene                                    scene{ "Linked" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeDocument( Util::kWholeBudgetMicroseconds ) ) );
    SceneStreamingSubsystem& streaming = scene.getObjectManager()->getSubsystem<SceneStreamingSubsystem>();
    const StreamingSource    viewer{
        float3{ 2.0f, 0.0f, 5.0f },
        1.0f, Priority::Normal
    };
    const StreamingSource farSide{
        float3{ 25.0f, 0.0f, 5.0f },
        1.0f, Priority::High
    };
    SW_REQUIRE_TRUE( streaming.setExternalSources( span<const StreamingSource>( &viewer, 1 ) ) );
    SW_REQUIRE_TRUE( streaming.setLinkSources( span<const StreamingSource>( &farSide, 1 ) ) );
    streaming.update( GameSeconds{ 0.0f } );
    SW_EXPECT_TRUE( streaming.getHostGrid().isCellLoaded( StreamingCellCoord{ 0, 0 } ) );
    SW_EXPECT_FALSE( streaming.getHostGrid().isCellLoaded( StreamingCellCoord{ 1, 0 } ) );
    SW_EXPECT_TRUE( streaming.getHostGrid().isCellLoaded( StreamingCellCoord{ 2, 0 } ) );

    SW_REQUIRE_TRUE( streaming.setLinkSources( span<const StreamingSource>() ) );
    streaming.update( GameSeconds{ 0.0f } );
    SW_EXPECT_TRUE( streaming.getHostGrid().isCellLoaded( StreamingCellCoord{ 0, 0 } ) );
    SW_EXPECT_FALSE( streaming.getHostGrid().isCellLoaded( StreamingCellCoord{ 2, 0 } ) );
}

/**
 * @brief [SceneStreamingTest] 손댄 쿠킹본은 읽을 때 거절한다 — 셀 내용 경계의 무한값, 머리 씬 오브젝트의 겹친 파일 id, 셀 내용의 0 파일 id, 격자 · 내리기 여유의 무한값
 * @details 무한 경계는 덮는 셀을 수십억 칸 모았고, 겹친 · 0 파일 id 는 배치가 부착 · 참조를 엉뚱한 씬 오브젝트에 이었고, 무한 셀 크기는 NaN 셀 경계로 빈 월드를 만들었다.
 */
SW_TEST_CASE( SceneStreamingTest, CookedReadRejectsBadBoundsAndFileIDs )
{
    SW_EXPECT_LOG( "SceneDocument.BinarySceneStreamCorrupted" ); // 무한 경계는 `Archive` 의 실수 읽기가 거절한다
    SW_EXPECT_LOG( "SceneDocument.InstanceIDCollision" );
    SW_EXPECT_LOG( "SceneDocument.CellContentCorrupted" );
    SW_EXPECT_LOG( "StreamingCellGrid.WorldCellGridCell" );
    SW_EXPECT_LOG( "StreamingCellGrid.WorldCellGridLoading" );
    const float32                   infinity = std::numeric_limits<float32>::infinity();
    const test::ScopedScratchDomain domain;
    const auto                      saveAndLoad = [&domain]( const SceneDocument& doc, const utf8* pFileName )
    {
        const optional<AbsolutePath> binPath = AbsolutePath::tryMake( domain.makeDiskPath( pFileName ).str() );
        const bool                   bSaved  = binPath.has_value() && doc.save( *binPath, SerializeFormat::Binary );
        SW_EXPECT_TRUE( bSaved );
        if ( bSaved == false )
            return false;
        SceneDocument loaded{};
        return loaded.load( test::ScopedScratchDomain::makeID( pFileName ), SerializeFormat::Binary );
    };

    SceneDocument infiniteBounds                        = Util::makeDocument( Util::kWholeBudgetMicroseconds );
    infiniteBounds._listStreamingCell[0]._contentBounds = StreamingCellBounds{ 0.0f, 0.0f, infinity, 10.0f };
    SW_EXPECT_FALSE( saveAndLoad( infiniteBounds, "infinitebounds.scene.bin" ) );

    SceneDocument repeatedID = Util::makeDocument( Util::kWholeBudgetMicroseconds );
    repeatedID._listGameObjectNode.push_back( test::SceneTestNode::make( 100, "AlwaysA", "0,0,0" ) );
    repeatedID._listGameObjectNode.push_back( test::SceneTestNode::make( 100, "AlwaysB", "1,0,0" ) );
    SW_EXPECT_FALSE( saveAndLoad( repeatedID, "repeatedid.scene.bin" ) );
    SW_EXPECT_TRUE( saveAndLoad( Util::makeDocument( Util::kWholeBudgetMicroseconds ), "valid.scene.bin" ) ); // 손대지 않은 쿠킹본은 읽힌다

    vector<uint8> cellBytes;
    SW_REQUIRE_TRUE( SceneDocumentTestAccess::writeStreamingCellContent( vector<SceneDocument::GameObjectNode>{ test::SceneTestNode::make( 0, "NoID", "0,0,0" ) }, cellBytes ) );
    vector<SceneDocument::GameObjectNode> listCellNode;
    SW_EXPECT_FALSE( SceneDocument::readStreamingCellContent( cellBytes.data(), cellBytes.size(), listCellNode, "test" ) );

    StreamingCellGrid    grid;
    StreamingCellGridDef def{};
    def._cellSize      = infinity;
    def._loadingRadius = 6.0f;
    SW_EXPECT_FALSE( StreamingCellGrid::tryCreate( def, grid ) );
    def._cellSize      = 10.0f;
    def._loadingRadius = infinity;
    SW_EXPECT_FALSE( StreamingCellGrid::tryCreate( def, grid ) );
    SceneSettings settings = Util::makeDocument( Util::kWholeBudgetMicroseconds )._sceneSettings;
    // 검사 결과는 로그가 아니라 문맥에 적히므로 id 를 문맥에서 센다.
    settings._cellGrid._cellSize = infinity;
    ValidationContext gridContext( "Infinite" );
    settings.validate( gridContext );
    SW_EXPECT_EQUAL( 1u, ValidationContextTestAccess::countWithLogID( gridContext, "SceneSettings.SceneStreamsButCell" ) );
    settings._cellGrid._cellSize = 10.0f;
    settings._unloadMargin       = infinity;
    ValidationContext marginContext( "Infinite" );
    settings.validate( marginContext );
    SW_EXPECT_EQUAL( 1u, ValidationContextTestAccess::countWithLogID( marginContext, "SceneSettings.SceneNegativeUnloadMargin" ) );
}

/** @brief [SceneStreamingTest] 쿠킹본의 셀은 색인만 읽고 내용은 비동기로 읽는다 — 읽는 중에 내리면 읽기가 취소되고 짓지 않으며, 다시 다가가면 끝까지 읽어 짓는다 */
SW_TEST_CASE( SceneStreamingTest, UnloadWhileReadingCancelsWithoutLeak )
{
    constexpr const utf8*                    kFileName = "streamcancel.scene.bin";
    const test::ScopedDeterministicRunPolicy policy{ false };
    const test::ScopedScratchDomain          domain;
    const optional<AbsolutePath>             binPath = AbsolutePath::tryMake( domain.makeDiskPath( kFileName ).str() );
    SW_REQUIRE_TRUE( binPath.has_value() );
    SW_REQUIRE_TRUE( Util::makeDocument( Util::kWholeBudgetMicroseconds ).save( *binPath, SerializeFormat::Binary ) );

    SceneDocument cooked{};
    SW_REQUIRE_TRUE( cooked.load( test::ScopedScratchDomain::makeID( kFileName ), SerializeFormat::Binary ) );
    SW_REQUIRE_EQUAL( size_t{ Util::kCellCount }, cooked._listStreamingCell.size() );
    SW_EXPECT_TRUE( cooked._listStreamingCell[0].hasFileContent() );
    SW_EXPECT_TRUE( cooked._listStreamingCell[0]._listGameObjectNode.empty() ); // 색인만 상주한다

    AssetPaths&              paths = engine::EngineScopeUtil::getSubsystem<AssetPaths>();
    LatchedContentFileSource latched{ paths.getFileSource(), kFileName };
    const Subscription       contentSource = paths.setFileSource( &latched );
    Scene                    scene{ "Cooked" };
    SW_REQUIRE_TRUE( scene.instantiate( cooked ) );
    SceneStreamingSubsystem& streaming = scene.getObjectManager()->getSubsystem<SceneStreamingSubsystem>();

    Util::setSource( streaming, float3{ 5.0f, 0.0f, 5.0f } ); // (0,0) · (1,0) 이 반경 안이다
    streaming.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 2u, streaming.getHostGrid().getLoadingCellCount() ); // 완료를 문이 붙들고 있다
    SW_EXPECT_EQUAL( 0u, streaming.getHostGrid().getLoadedCellCount() );

    Util::setSource( streaming, float3{ 500.0f, 0.0f, 500.0f } );
    streaming.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 0u, streaming.getHostGrid().getLoadingCellCount() );
    latched.release();
    engine::EngineScopeUtil::getSubsystem<AsyncFileIOSubsystem>().waitIdle(); // 취소한 읽기의 완료까지 끝났다 — 결과는 완료가 쥔 사본과 함께 사라졌다
    for ( uint32 frame = 0; frame < 3; ++frame )
    {
        streaming.update( GameSeconds{ 0.0f } );
    }
    SW_EXPECT_EQUAL( 0u, streaming.getHostGrid().getLoadedCellCount() );
    SW_EXPECT_TRUE( Util::findByFileID( scene, 1 ) == nullptr ); // 늦게 온 결과로 짓지 않았다

    Util::setSource( streaming, float3{ 5.0f, 0.0f, 5.0f } );
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&streaming]()
    {
        streaming.update( GameSeconds{ 0.0f } );
        return streaming.getHostGrid().getLoadedCellCount() == 2u;
    } ) );
    const float3 position = Util::findPosition( scene, 1 );
    SW_EXPECT_EQUAL( 2.0f, position._x );
    SW_EXPECT_EQUAL( 5.0f, position._z );
}

/**
 * @brief [SceneStreamingTest] 셀 A 의 오브젝트가 셀 B 자리로 가면 — B 가 올라 있으면 A 를 내려도 그대로 살아 B 에 들고, B 가 내려가 있으면 B 의 떠 둔 상태에 합쳐 B 가 오를 때 선다(어느 쪽이든 하나뿐)
 * @details 문서: 셀 (0,0) · (1,0) · (2,0), 한 변 10 m, 반경 6 m, 여유 0. 셀 x 의 씬 오브젝트는 x*10+2 · x*10+8 자리(파일 id 1 부터).
 */
SW_TEST_CASE( SceneStreamingTest, MovedObjectFollowsTheCellOfItsPosition )
{
    const test::ScopedDeterministicRunPolicy policy{ false };
    Scene                                    scene{ "Moved" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeDocument( Util::kWholeBudgetMicroseconds ) ) );
    GameObjectManager&       objects   = *scene.getObjectManager();
    SceneStreamingSubsystem& streaming = objects.getSubsystem<SceneStreamingSubsystem>();
    Util::setSource( streaming, float3{ 5.0f, 0.0f, 5.0f } ); // (0,0) · (1,0)
    streaming.update( GameSeconds{ 0.0f } );
    SW_REQUIRE_EQUAL( 2u, streaming.getHostGrid().getLoadedCellCount() );

    // (0,0) 의 Crate1 이 올라 있는 (1,0) 자리로 걷는다 — (0,0) 을 내려도 같은 오브젝트가 (1,0) 에 들어 산다.
    GameObject* pMover = Util::findByFileID( scene, 1 );
    SW_REQUIRE_TRUE( pMover != nullptr && pMover->getPrimarySceneComponent() != nullptr );
    const uint64 moverID = pMover->getObjectID();
    pMover->getPrimarySceneComponent()->setLocalPosition( float3{ 15.0f, 0.0f, 5.0f } );
    Util::setSource( streaming, float3{ 25.0f, 0.0f, 5.0f } ); // (0,0) 은 15 m 밖 — 내린다. (1,0) · (2,0) 은 반경 안
    streaming.update( GameSeconds{ 0.0f } );
    SW_EXPECT_FALSE( streaming.getHostGrid().isCellLoaded( StreamingCellCoord{ 0, 0 } ) );
    const GameObject* pAfter = Util::findByFileID( scene, 1 );
    SW_REQUIRE_TRUE( pAfter != nullptr );
    SW_EXPECT_EQUAL( moverID, pAfter->getObjectID() ); // 다시 지은 것이 아니라 그 오브젝트다
    SW_EXPECT_TRUE( scene.getPartMembership().findInChain( pAfter, Scene::PartType::Cell ) != nullptr );
    SW_EXPECT_TRUE( Util::findByFileID( scene, 2 ) == nullptr ); // 남은 (0,0) 씬 오브젝트는 셀과 함께 내렸다

    // (1,0) 의 Crate3 이 내려간 (0,0) 자리로 간다 — (1,0) 을 내릴 때 (0,0) 의 떠 둔 상태에 합친다.
    GameObject* pCrate3 = Util::findByFileID( scene, 3 );
    SW_REQUIRE_TRUE( pCrate3 != nullptr && pCrate3->getPrimarySceneComponent() != nullptr );
    pCrate3->getPrimarySceneComponent()->setLocalPosition( float3{ 4.0f, 0.0f, 6.0f } );
    Util::setSource( streaming, float3{ 500.0f, 0.0f, 500.0f } );
    streaming.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 0u, streaming.getHostGrid().getLoadedCellCount() );
    SW_EXPECT_EQUAL( 0u, Util::countNamed( objects, "Crate1" ) );
    SW_EXPECT_EQUAL( 0u, Util::countNamed( objects, "Crate3" ) );

    // 두 셀을 함께 올린다 — 옮긴 둘은 새 자리에 하나씩만 선다.
    const StreamingSource arrSource[] = {
        StreamingSource{ float3{ 5.0f, 0.0f, 5.0f }, streaming.getHostGrid().getLoadingRadius(), Priority::Normal},
        StreamingSource{float3{ 15.0f, 0.0f, 5.0f }, streaming.getHostGrid().getLoadingRadius(), Priority::Normal}
    };
    SW_REQUIRE_TRUE( streaming.setExternalSources( span<const StreamingSource>( arrSource, 2 ) ) );
    streaming.update( GameSeconds{ 0.0f } );
    SW_REQUIRE_TRUE( streaming.getHostGrid().isCellLoaded( StreamingCellCoord{ 0, 0 } ) && streaming.getHostGrid().isCellLoaded( StreamingCellCoord{ 1, 0 } ) );
    SW_EXPECT_EQUAL( 1u, Util::countNamed( objects, "Crate1" ) );
    SW_EXPECT_EQUAL( 1u, Util::countNamed( objects, "Crate3" ) );
    SW_EXPECT_EQUAL( 15.0f, Util::findPosition( scene, 1 )._x );
    SW_EXPECT_EQUAL( 4.0f, Util::findPosition( scene, 3 )._x );
    SW_EXPECT_EQUAL( 6.0f, Util::findPosition( scene, 3 )._z );
}

/**
 * @brief [SceneStreamingTest] 셀에 들지 않은 런타임 스폰은 반경 밖이 되면 자리의 셀에 들어 함께 내리고 그 셀이 오를 때 다시 선다 — 늘 올라 있음 표시가 있으면 셀에 들지 않는다
 */
SW_TEST_CASE( SceneStreamingTest, RuntimeSpawnJoinsTheCellOfItsPosition )
{
    const test::ScopedDeterministicRunPolicy policy{ false };
    Scene                                    scene{ "Spawned" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeDocument( Util::kWholeBudgetMicroseconds ) ) );
    GameObjectManager&       objects   = *scene.getObjectManager();
    SceneStreamingSubsystem& streaming = objects.getSubsystem<SceneStreamingSubsystem>();
    Util::setSource( streaming, float3{ 5.0f, 0.0f, 5.0f } );
    streaming.update( GameSeconds{ 0.0f } );
    SW_REQUIRE_EQUAL( 2u, streaming.getHostGrid().getLoadedCellCount() );

    GameObject* pSpawned  = objects.createGameObject( hashed_string( "Spawned" ) );
    GameObject* pResident = objects.createGameObject( hashed_string( "Resident" ) );
    SW_REQUIRE_TRUE( pSpawned != nullptr && pResident != nullptr );
    SceneComponent* pSpawnedRoot  = pSpawned->addComponent<SceneComponent>();
    SceneComponent* pResidentRoot = pResident->addComponent<SceneComponent>();
    SW_REQUIRE_TRUE( pSpawnedRoot != nullptr && pResidentRoot != nullptr );
    pSpawnedRoot->setLocalPosition( float3{ 15.0f, 0.0f, 5.0f } );
    pResidentRoot->setLocalPosition( float3{ 15.0f, 0.0f, 5.0f } );
    pResident->setAlwaysLoaded( true );
    GameObject* pReplicated = objects.createGameObject( hashed_string( "Replicated" ) );
    SW_REQUIRE_NOT_NULL( pReplicated );
    SceneComponent* pReplicatedRoot = pReplicated->addComponent<SceneComponent>();
    SW_REQUIRE_NOT_NULL( pReplicatedRoot );
    pReplicatedRoot->setLocalPosition( float3{ 15.0f, 0.0f, 5.0f } );
    objects.mergePendingAdds();
    SW_REQUIRE_TRUE( objects.getSubsystem<NetObjectTableSubsystem>().registerSpawned( *pReplicated ) != 0 ); // 서버가 복제하는 스폰
    SW_EXPECT_TRUE( scene.getPartMembership().findInChain( pSpawned ) == nullptr );                          // 반경 안에서는 셀 밖이다

    Util::setSource( streaming, float3{ 500.0f, 0.0f, 500.0f } );
    streaming.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 0u, Util::countNamed( objects, "Spawned" ) );    // (1,0) 에 들어 함께 내렸다
    SW_EXPECT_EQUAL( 1u, Util::countNamed( objects, "Resident" ) );   // 늘 올라 있음 표시는 셀에 들지 않는다
    SW_EXPECT_EQUAL( 1u, Util::countNamed( objects, "Replicated" ) ); // 복제 스폰은 셀에 들지 않는다 — 번호가 클라이언트와 이어져 있다

    Util::setSource( streaming, float3{ 15.0f, 0.0f, 5.0f } );
    streaming.update( GameSeconds{ 0.0f } );
    SW_REQUIRE_EQUAL( 1u, Util::countNamed( objects, "Spawned" ) );
    const GameObject* pBack = objects.findGameObjectByName( hashed_string( "Spawned" ) );
    SW_REQUIRE_TRUE( pBack != nullptr && pBack->getPrimarySceneComponent() != nullptr );
    SW_EXPECT_EQUAL( 15.0f, pBack->getPrimarySceneComponent()->getLocalPosition()._x );
    SW_EXPECT_TRUE( scene.getPartMembership().findInChain( pBack, Scene::PartType::Cell ) != nullptr );
    // 셀에 들 때 파일 id 를 받았다 — 셀 씬 오브젝트(1..6) 위의 새 id 다.
    SW_EXPECT_TRUE( scene.findFileID( pBack->getObjectID() ) > 6 );
}

/**
 * @brief [SceneStreamingTest] 쿠킹본 머리는 셀 씬 오브젝트의 가장 큰 파일 id 를 싣고, 셀을 하나도 읽지 않은 씬이 새 오브젝트에 주는 파일 id 는 그 위다 — 내려간 셀의 씬 오브젝트와 겹치지 않는다.
 *        셀 색인의 파일 id 만 내려가 있음으로 답한다(그 아래의 빈 id 는 모르는 것이다).
 */
SW_TEST_CASE( SceneStreamingTest, NewFileIDSkipsUnreadCellGameObjects )
{
    constexpr const utf8*                    kFileName = "streammaxid.scene.bin";
    const test::ScopedDeterministicRunPolicy policy{ false };
    const test::ScopedScratchDomain          domain;
    const optional<AbsolutePath>             binPath = AbsolutePath::tryMake( domain.makeDiskPath( kFileName ).str() );
    SW_REQUIRE_TRUE( binPath.has_value() );
    SceneDocument source = Util::makeDocument( Util::kWholeBudgetMicroseconds );
    source._listStreamingCell[1]._listGameObjectNode.pop_back(); // 파일 id 4 를 지운 씬 — 상한(6) 아래의 빈 id 다
    SW_REQUIRE_TRUE( source.save( *binPath, SerializeFormat::Binary ) );

    SceneDocument cooked{};
    SW_REQUIRE_TRUE( cooked.load( test::ScopedScratchDomain::makeID( kFileName ), SerializeFormat::Binary ) );
    SW_EXPECT_EQUAL( uint64{ Util::kCellCount } * Util::kGameObjectsPerCell, cooked._maxCellFileID ); // 셀 셋 × 씬 오브젝트 둘 — 파일 id 1..6
    SW_REQUIRE_EQUAL( size_t{ Util::kCellCount }, cooked._listStreamingCell.size() );
    SW_EXPECT_TRUE( cooked._listStreamingCell[0]._listFileID == vector<uint64>( { 1, 2 } ) ); // 색인이 셀마다 파일 id 를 싣는다

    Scene scene{ "MaxID" };
    SW_REQUIRE_TRUE( scene.instantiate( cooked ) ); // 원점이 없다 — 셀을 읽지 않는다
    // 색인의 파일 id 만 내려가 있다 — 상한 아래라도 셀에 없는 id 는 씬이 모르는 것이다(지운 오브젝트를 내려간 것으로 답하지 않는다).
    SW_EXPECT_TRUE( scene.isFileIDHeld( 1 ) );
    SW_EXPECT_TRUE( scene.isFileIDHeld( 6 ) );
    SW_EXPECT_FALSE( scene.isFileIDHeld( 4 ) );
    GameObject* pFresh = scene.getObjectManager()->createGameObject( hashed_string( "Fresh" ) );
    SW_REQUIRE_NOT_NULL( pFresh );
    scene.getObjectManager()->mergePendingAdds();
    SW_EXPECT_EQUAL( uint64{ Util::kCellCount * Util::kGameObjectsPerCell + 1 }, scene.getOrAssignFileID( pFresh->getObjectID() ) );
}

/** @brief [SceneStreamingTest] 내렸다 다시 올린 셀은 런타임 칸(`RuntimeState`)까지 지킨다 — 떠 둔 상태의 목적이 스냅숏이다(저작 목적이면 처음 값으로 돌아온다) */
SW_TEST_CASE( SceneStreamingTest, ReloadedCellKeepsRuntimeState )
{
    const test::ScopedDeterministicRunPolicy policy{ false };
    Scene                                    scene{ "Runtime" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeDocument( Util::kWholeBudgetMicroseconds ) ) );
    GameObjectManager&       objects   = *scene.getObjectManager();
    SceneStreamingSubsystem& streaming = objects.getSubsystem<SceneStreamingSubsystem>();
    Util::setSource( streaming, float3{ 5.0f, 0.0f, 5.0f } );
    streaming.update( GameSeconds{ 0.0f } );

    GameObject* pCrate = Util::findByFileID( scene, 1 );
    SW_REQUIRE_TRUE( pCrate != nullptr );
    StateHashTestComponent* pState = pCrate->addComponent<StateHashTestComponent>();
    SW_REQUIRE_NOT_NULL( pState );
    pState->_steps = 7;
    pState->_phase = "opened";

    Util::setSource( streaming, float3{ 500.0f, 0.0f, 500.0f } );
    streaming.update( GameSeconds{ 0.0f } );
    objects.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    Util::setSource( streaming, float3{ 5.0f, 0.0f, 5.0f } );
    streaming.update( GameSeconds{ 0.0f } );

    const GameObject* pBack = Util::findByFileID( scene, 1 );
    SW_REQUIRE_TRUE( pBack != nullptr );
    const StateHashTestComponent* pBackState = pBack->getComponent<StateHashTestComponent>();
    SW_REQUIRE_NOT_NULL( pBackState );
    SW_EXPECT_EQUAL( 7, pBackState->_steps );
    SW_EXPECT_TRUE( pBackState->_phase == "opened" );
}

/**
 * @brief [SceneStreamingTest] 세이브 몫은 내려간 셀의 떠 둔 상태와 올라 있는 셀의 지금 상태를 싣고, 비운 매니저(복원) 위에서 셀이 그 상태로 다시 선다 — 저장 뒤에 바꾼 것은 덮인다
 * @details 복원 흐름(`GameStateSnapshot::readEnvelope`)과 같다: 매니저를 비우면 조각이 문서 내용으로 돌아가되 월드는 남고, 세이브의 상태를 얹은 뒤 다음 갱신이 짓는다.
 */
SW_TEST_CASE( SceneStreamingTest, SaveStateRestoresCellsOverAClearedManager )
{
    const test::ScopedDeterministicRunPolicy policy{ false };
    Scene                                    scene{ "Saved" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeDocument( Util::kWholeBudgetMicroseconds ) ) );
    GameObjectManager&       objects   = *scene.getObjectManager();
    SceneStreamingSubsystem& streaming = objects.getSubsystem<SceneStreamingSubsystem>();
    Util::setSource( streaming, float3{ 5.0f, 0.0f, 5.0f } );
    streaming.update( GameSeconds{ 0.0f } );

    GameObject* pCrate1 = Util::findByFileID( scene, 1 );
    GameObject* pCrate3 = Util::findByFileID( scene, 3 );
    SW_REQUIRE_TRUE( pCrate1 != nullptr && pCrate3 != nullptr );
    pCrate1->getPrimarySceneComponent()->setLocalPosition( float3{ 3.0f, 0.0f, 7.0f } );
    pCrate3->getPrimarySceneComponent()->setLocalPosition( float3{ 13.0f, 0.0f, 7.0f } );
    Util::setSource( streaming, float3{ 25.0f, 0.0f, 5.0f } ); // (0,0) 은 떠 두고 내린다 · (1,0) 은 올라 있다
    streaming.update( GameSeconds{ 0.0f } );
    SW_REQUIRE_FALSE( streaming.getHostGrid().isCellLoaded( StreamingCellCoord{ 0, 0 } ) );
    SW_REQUIRE_TRUE( streaming.getHostGrid().isCellLoaded( StreamingCellCoord{ 1, 0 } ) );

    vector<uint8>                      bytes;
    SceneStreamingSubsystem::SaveState written;
    SW_REQUIRE_TRUE( streaming.getHostGrid().captureSaveState( written ) );
    SW_REQUIRE_TRUE( StateIO::writeBytes( written, bytes ) );
    SceneStreamingSubsystem::SaveState state;
    SW_REQUIRE_TRUE( SceneStreamingSubsystem::readSaveState( bytes.data(), bytes.size(), state ) );
    SW_EXPECT_TRUE( state._listCell.empty() == false );

    // 저장 뒤에 바꾼다 — 복원이 덮는다.
    pCrate3 = Util::findByFileID( scene, 3 );
    SW_REQUIRE_TRUE( pCrate3 != nullptr );
    pCrate3->getPrimarySceneComponent()->setLocalPosition( float3{ 18.0f, 0.0f, 7.0f } );

    objects.clear( ObjectDestructionTestAccess::getKey() );
    scene.rebindRestoredFileIDs( {} );
    SW_EXPECT_TRUE( streaming.getHostGrid().isStreaming() ); // 월드는 남는다
    SW_EXPECT_EQUAL( 0u, streaming.getHostGrid().getLoadedCellCount() );
    streaming.getHostGrid().applySaveState( std::move( state ) );

    const StreamingSource arrSource[] = {
        StreamingSource{ float3{ 5.0f, 0.0f, 5.0f }, streaming.getHostGrid().getLoadingRadius(), Priority::Normal},
        StreamingSource{float3{ 15.0f, 0.0f, 5.0f }, streaming.getHostGrid().getLoadingRadius(), Priority::Normal}
    };
    SW_REQUIRE_TRUE( streaming.setExternalSources( span<const StreamingSource>( arrSource, 2 ) ) );
    streaming.update( GameSeconds{ 0.0f } );
    SW_REQUIRE_TRUE( streaming.getHostGrid().isCellLoaded( StreamingCellCoord{ 0, 0 } ) && streaming.getHostGrid().isCellLoaded( StreamingCellCoord{ 1, 0 } ) );
    SW_EXPECT_EQUAL( 3.0f, Util::findPosition( scene, 1 )._x ); // 내려가 있던 셀의 떠 둔 상태
    SW_EXPECT_EQUAL( 7.0f, Util::findPosition( scene, 1 )._z );
    SW_EXPECT_EQUAL( 13.0f, Util::findPosition( scene, 3 )._x ); // 올라 있던 셀은 저장 때 뜬 상태(뒤에 바꾼 18 이 아니다)
    SW_EXPECT_EQUAL( 1u, Util::countNamed( objects, "Crate1" ) );
    SW_EXPECT_EQUAL( 1u, Util::countNamed( objects, "Crate3" ) );
}

/**
 * @brief [SceneStreamingTest] 복원은 찍을 때 올라 있던 셀만 갱신을 기다리지 않고 그 자리에서 짓는다 — 떠 두고 내린 셀은 내려간 채 남는다
 * @details 리플레이 키 복원이 첫 물리 스텝 앞에 셀 바디를 세우는 길이다(`instantiateRestoredCells`). 셀은 다시 지어 새 오브젝트 id 를 받고, 파일 id 로 찾는다.
 */
SW_TEST_CASE( SceneStreamingTest, RestoredSaveBuildsLoadedCellsAtOnce )
{
    const test::ScopedDeterministicRunPolicy policy{ false };
    Scene                                    scene{ "Saved" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeDocument( Util::kWholeBudgetMicroseconds ) ) );
    GameObjectManager&       objects   = *scene.getObjectManager();
    SceneStreamingSubsystem& streaming = objects.getSubsystem<SceneStreamingSubsystem>();
    Util::setSource( streaming, float3{ 5.0f, 0.0f, 5.0f } );
    streaming.update( GameSeconds{ 0.0f } );
    Util::setSource( streaming, float3{ 25.0f, 0.0f, 5.0f } ); // (0,0) 은 떠 두고 내린다 · (1,0) 은 올라 있다
    streaming.update( GameSeconds{ 0.0f } );
    SW_REQUIRE_FALSE( streaming.getHostGrid().isCellLoaded( StreamingCellCoord{ 0, 0 } ) );
    SW_REQUIRE_TRUE( streaming.getHostGrid().isCellLoaded( StreamingCellCoord{ 1, 0 } ) );

    vector<uint8>                      bytes;
    SceneStreamingSubsystem::SaveState written;
    SW_REQUIRE_TRUE( streaming.getHostGrid().captureSaveState( written ) );
    SW_REQUIRE_TRUE( StateIO::writeBytes( written, bytes ) );
    SceneStreamingSubsystem::SaveState state;
    SW_REQUIRE_TRUE( SceneStreamingSubsystem::readSaveState( bytes.data(), bytes.size(), state ) );

    objects.clear( ObjectDestructionTestAccess::getKey() );
    scene.rebindRestoredFileIDs( {} );
    streaming.getHostGrid().applySaveState( std::move( state ) );
    SW_EXPECT_EQUAL( 0u, streaming.getHostGrid().getLoadedCellCount() ); // 얹기만 해서는 짓지 않는다
    streaming.getHostGrid().instantiateRestoredCells();
    SW_EXPECT_FALSE( streaming.getHostGrid().isCellLoaded( StreamingCellCoord{ 0, 0 } ) );
    SW_REQUIRE_TRUE( streaming.getHostGrid().isCellLoaded( StreamingCellCoord{ 1, 0 } ) );
    SW_EXPECT_TRUE( scene.findObjectIDByFileID( 3 ) != 0 );
    SW_EXPECT_EQUAL( 1u, Util::countNamed( objects, "Crate3" ) );
}

/**
 * @brief [SceneStreamingTest] 짓는 중인 조각으로 걸어 들어온 오브젝트는 그 조각이 다 지어질 때 함께 선다 — 들어온 씬 오브젝트만 남아 다음 재입장까지 사라지지 않는다
 * @details 문서: 셀 (0,0) · (1,0) · (2,0) 에 씬 오브젝트 넷씩(파일 id 1 ~ 12), 프레임마다 씬 오브젝트 하나. 짓는 차례는 원점 거리 0 인 (0,0) → (2,0) 이다.
 */
SW_TEST_CASE( SceneStreamingTest, ObjectArrivingAtABuildingCellIsBuiltWithIt )
{
    constexpr uint32                         kGameObjectsPerCell = 4;
    const test::ScopedDeterministicRunPolicy policy{ false };
    Scene                                    scene{ "Arriving" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeDocument( 1u, Util::kCellCount, kGameObjectsPerCell ) ) ); // 씬 오브젝트 하나가 1 us 보다 오래 걸린다
    SceneStreamingSubsystem& streaming   = scene.getObjectManager()->getSubsystem<SceneStreamingSubsystem>();
    const StreamingSource    arrSource[] = {
        StreamingSource{ float3{ 5.0f, 0.0f, 5.0f }, streaming.getHostGrid().getLoadingRadius(), Priority::Normal},
        StreamingSource{float3{ 25.0f, 0.0f, 5.0f }, streaming.getHostGrid().getLoadingRadius(), Priority::Normal}
    };
    const StreamingCellCoord startCell{ 0, 0 };
    const StreamingCellCoord buildingCell{ 2, 0 };
    SW_REQUIRE_TRUE( streaming.setExternalSources( span<const StreamingSource>( arrSource, 2 ) ) );
    uint32 frameCount = 0;
    while ( streaming.getHostGrid().isCellLoaded( startCell ) == false && frameCount < kGameObjectsPerCell * 4 )
    {
        streaming.update( GameSeconds{ 0.0f } );
        frameCount += 1;
    }
    SW_REQUIRE_TRUE( streaming.getHostGrid().isCellLoaded( startCell ) );
    streaming.update( GameSeconds{ 0.0f } ); // (2,0) 이 짓기를 시작한다 — 씬 오브젝트 하나만 지었다
    SW_REQUIRE_FALSE( streaming.getHostGrid().isCellLoaded( buildingCell ) );

    // (0,0) 의 Crate1 이 짓는 중인 (2,0) 자리로 가고 (0,0) 이 내려간다. Crate1 을 떠서 (2,0) 에 넘긴다.
    GameObject* pMover = Util::findByFileID( scene, 1 );
    SW_REQUIRE_TRUE( pMover != nullptr && pMover->getPrimarySceneComponent() != nullptr );
    pMover->getPrimarySceneComponent()->setLocalPosition( float3{ 24.0f, 0.0f, 5.0f } );
    SW_REQUIRE_TRUE( streaming.setExternalSources( span<const StreamingSource>( &arrSource[1], 1 ) ) );
    frameCount = 0;
    while ( streaming.getHostGrid().isCellLoaded( buildingCell ) == false && frameCount < kGameObjectsPerCell * 4 )
    {
        streaming.update( GameSeconds{ 0.0f } );
        frameCount += 1;
    }
    SW_REQUIRE_TRUE( streaming.getHostGrid().isCellLoaded( buildingCell ) );
    SW_EXPECT_FALSE( streaming.getHostGrid().isCellLoaded( startCell ) );
    SW_REQUIRE_TRUE( Util::findByFileID( scene, 1 ) != nullptr );
    SW_EXPECT_EQUAL( 24.0f, Util::findPosition( scene, 1 )._x );
    for ( uint64 fileID = 9; fileID <= 12; ++fileID )
    {
        SW_EXPECT_TRUE( Util::findByFileID( scene, fileID ) != nullptr ); // 되돌린 짓기의 씬 오브젝트가 빠지지 않았다
    }
    SW_EXPECT_EQUAL( 1u, Util::countNamed( *scene.getObjectManager(), "Crate9" ) ); // 되돌린 짓기의 오브젝트가 겹쳐 남지 않았다
}

/** @brief [SceneStreamingTest] 앵커에서 뗀 하위 레벨 멤버는 자리가 있는 루트여도 셀에 들지 않는다 — 셀과 함께 지워지지 않고 하위 레벨 몫으로 남는다 */
SW_TEST_CASE( SceneStreamingTest, DetachedSubLevelMemberStaysOutOfCells )
{
    const string shopScene = test::SceneXMLTestUtil::makeMinimal(
        "Shop", "<gameObjects><node id=\"1\" name=\"Box\"><GameObject _schemaVersion=\"0\" _name=\"Box\" _bActive=\"true\"><_listComponent><SceneComponent _localID=\"1\" "
                "_localPosition=\"0,1,0\" /></_listComponent></GameObject></node></gameObjects>" );
    const test::ScopedDeterministicRunPolicy policy{ false };
    const test::ScopedScratchDomain          domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "streamshop.scene.xml" ), shopScene ).has_value() );
    Scene scene{ "Hosted" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeDocument( Util::kWholeBudgetMicroseconds ) ) );
    GameObjectManager&       objects   = *scene.getObjectManager();
    SceneStreamingSubsystem& streaming = objects.getSubsystem<SceneStreamingSubsystem>();
    SceneSubLevelSubsystem&  subLevels = objects.getSubsystem<SceneSubLevelSubsystem>();
    Util::setSource( streaming, float3{ 5.0f, 0.0f, 5.0f } );
    streaming.update( GameSeconds{ 0.0f } );

    SceneSubLevelSubsystem::Placement placement;
    placement._position = float3{ 15.0f, 0.0f, 5.0f }; // 셀 (1,0) 자리
    SW_REQUIRE_TRUE( subLevels.addSubLevel( scene, "Shop", test::ScopedScratchDomain::makeID( "streamshop.scene.xml" ).str(), placement ) );
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&subLevels]()
    {
        subLevels.update( GameSeconds{ 0.0f } );
        return subLevels.getLoadedSubLevelCount() == 1u;
    } ) );
    objects.mergePendingAdds();
    GameObject* pBox = objects.findGameObjectByName( hashed_string( "Shop/Box" ) );
    SW_REQUIRE_TRUE( pBox != nullptr );
    pBox->detachFromParent( AttachRule::KeepWorld ); // 게임이 멤버를 앵커에서 뗐다. 늘 올라 있음 표시가 없는 루트다
    const uint64 boxID = pBox->getObjectID();

    Util::setSource( streaming, float3{ 500.0f, 0.0f, 500.0f } ); // (1,0) 을 내린다
    streaming.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 1u, Util::countNamed( objects, "Shop/Box" ) );
    const Scene::Part* const pPart = scene.getPartMembership().find( boxID );
    SW_REQUIRE_NOT_NULL( pPart );
    SW_EXPECT_TRUE( pPart->_type == Scene::PartType::SubLevel );
}

SW_TEST_FILE_END()
