// SceneStreamingSourcesTest — 원점마다 반경 · 우선순위(`StreamingSource`): 올리는 셀은 원점 반경의 합집합이고, 급한 우선순위가 덮는 셀을 먼저 짓고,
// 잘못된 반경은 거절되며, 셀 스트리밍 끝(`isCellStreamingCompleted`)은 조각 없는 셀을 기다리지 않는다.
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/SceneViewSet.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/Streaming/SceneStreamingSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/World/Scene/SceneTestNode.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestSceneStreamingSources )

using namespace sw;

namespace
{
    struct SceneStreamingSourcesTestInternal
    {
        static constexpr uint32  kWholeBudgetMicroseconds = 1'000'000'000u; ///< 한 프레임에 모두 짓는 예산
        static constexpr uint32  kTinyBudgetMicroseconds  = 1u;             ///< 프레임마다 씬 오브젝트 하나
        static constexpr int32   kCellCount               = 6;
        static constexpr float32 kCellSize                = 10.0f;

        /** @brief 셀 (0,0) ~ (5,0) 에 씬 오브젝트 하나씩(파일 id 1 부터, 셀 가운데)인 스트리밍 문서입니다. 셀 한 변 10 m, 격자 로딩 반경 6 m, 여유 0. */
        static SceneDocument makeDocument( uint32 budgetMicroseconds )
        {
            SceneDocument doc{};
            doc._name                                        = "StreamedSources";
            doc._sceneSettings._bStreaming                   = true;
            doc._sceneSettings._cellGrid._cellSize           = kCellSize;
            doc._sceneSettings._cellGrid._loadingRadius      = 6.0f;
            doc._sceneSettings._unloadMargin                 = 0.0f;
            doc._sceneSettings._maxCellLoadsPerFrame         = 8;
            doc._sceneSettings._addToWorldBudgetMicroseconds = budgetMicroseconds;
            doc._bValid                                      = true;
            for ( int32 x = 0; x < kCellCount; ++x )
            {
                SceneDocument::StreamingCell cell{};
                cell._cell = StreamingCellCoord{ x, 0 };
                StringBuilder<constant::buffer::kMax32> name;
                name.appendFormat( "Crate%#", static_cast<int64>( x ) );
                StringBuilder<constant::buffer::kMax32> position;
                position.appendFormat( "%#,0,5", static_cast<int64>( x * 10 + 5 ) );
                cell._listGameObjectNode.push_back( test::SceneTestNode::make( static_cast<uint64>( x ) + 1, name.view(), position.view() ) );
                doc._listStreamingCell.push_back( std::move( cell ) );
            }
            return doc;
        }

        /** @brief 셀 x 가 올라 있는지 비트로 모읍니다(비트 x). */
        static uint32 collectLoadedMask( const SceneStreamingSubsystem& streaming )
        {
            uint32 mask = 0;
            for ( int32 x = 0; x < kCellCount; ++x )
            {
                mask |= streaming.getHostGrid().isCellLoaded( StreamingCellCoord{ x, 0 } ) ? ( 1u << x ) : 0u;
            }
            return mask;
        }
    };
    using Internal = SceneStreamingSourcesTestInternal;

} // namespace

/** @brief [SceneStreamingSourcesTest] 올린 셀은 원점마다 제 반경 안 셀의 합집합이다 — 반경 0 원점은 제 셀만, 반경 12 원점은 이웃 셀까지. 원점이 빠지면 그 셀만 내린다 */
SW_TEST_CASE( SceneStreamingSourcesTest, LoadedCellsAreUnionOfSourceRadii )
{
    Scene scene{ "Union" };
    SW_REQUIRE_TRUE( scene.instantiate( Internal::makeDocument( Internal::kWholeBudgetMicroseconds ) ) );
    SceneStreamingSubsystem& streaming = scene.getObjectManager()->getSubsystem<SceneStreamingSubsystem>();

    // A: 셀 0 가운데, 반경 0 → 셀 0. B: 셀 4 가운데, 반경 12 → 셀 3 · 4 · 5(셀 2 는 15 m 떨어졌다).
    const StreamingSource arrSource[] = {
        StreamingSource{ float3{ 5.0f, 0.0f, 5.0f },  0.0f, Priority::Normal},
        StreamingSource{float3{ 45.0f, 0.0f, 5.0f }, 12.0f, Priority::Normal}
    };
    SW_REQUIRE_TRUE( streaming.setExternalSources( span<const StreamingSource>( arrSource, 2 ) ) );
    streaming.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( ( 1u << 0 ) | ( 1u << 3 ) | ( 1u << 4 ) | ( 1u << 5 ), Internal::collectLoadedMask( streaming ) );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( streaming.getHostGrid().getActiveSources().size() ) );

    // B 만 남으면 A 의 셀 0 만 내린다.
    SW_REQUIRE_TRUE( streaming.setExternalSources( span<const StreamingSource>( &arrSource[1], 1 ) ) );
    streaming.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( ( 1u << 3 ) | ( 1u << 4 ) | ( 1u << 5 ), Internal::collectLoadedMask( streaming ) );
}

/** @brief [SceneStreamingSourcesTest] 반경이 NaN · 음수 · 무한인 원점 목록은 오류로 거절되고 지난 원점이 그대로 남는다 */
SW_TEST_CASE( SceneStreamingSourcesTest, InvalidSourceRadiusIsRefused )
{
    SW_EXPECT_LOG( "SceneStreaming.SourceRadiusInvalid" );
    Scene scene{ "Refused" };
    SW_REQUIRE_TRUE( scene.instantiate( Internal::makeDocument( Internal::kWholeBudgetMicroseconds ) ) );
    SceneStreamingSubsystem& streaming = scene.getObjectManager()->getSubsystem<SceneStreamingSubsystem>();
    const StreamingSource    valid{
        float3{ 5.0f, 0.0f, 5.0f },
        0.0f, Priority::Normal
    };
    SW_REQUIRE_TRUE( streaming.setExternalSources( span<const StreamingSource>( &valid, 1 ) ) );

    const float32 arrBadRadius[] = { std::numeric_limits<float32>::quiet_NaN(), -1.0f, std::numeric_limits<float32>::infinity() };
    for ( const float32 badRadius : arrBadRadius )
    {
        const StreamingSource arrSource[] = {
            StreamingSource{float3{ 45.0f, 0.0f, 5.0f },     12.0f, Priority::Normal},
            StreamingSource{float3{ 25.0f, 0.0f, 5.0f }, badRadius, Priority::Normal}
        };
        SW_EXPECT_FALSE( streaming.setExternalSources( span<const StreamingSource>( arrSource, 2 ) ) );
    }
    streaming.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 1u << 0, Internal::collectLoadedMask( streaming ) );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( streaming.getHostGrid().getActiveSources().size() ) );
    SW_EXPECT_EQUAL( 5.0f, streaming.getHostGrid().getActiveSources()[0]._position._x );
}

/** @brief [SceneStreamingSourcesTest] 시간 예산이 씬 오브젝트 하나뿐이면 급한 우선순위 원점이 덮는 셀을 먼저 짓는다 — 거리가 더 멀어도 */
SW_TEST_CASE( SceneStreamingSourcesTest, UrgentSourceCellsBuildFirst )
{
    const test::ScopedDeterministicRunPolicy policy{ false };
    Scene                                scene{ "Priority" };
    SW_REQUIRE_TRUE( scene.instantiate( Internal::makeDocument( Internal::kTinyBudgetMicroseconds ) ) );
    SceneStreamingSubsystem& streaming = scene.getObjectManager()->getSubsystem<SceneStreamingSubsystem>();

    // 셀 0 은 Low 원점 바로 위(거리 0), 셀 5 는 Highest 원점 바로 위(거리 0) — 같은 거리면 셀 순서로 0 이 먼저였다.
    const StreamingSource arrSource[] = {
        StreamingSource{ float3{ 5.0f, 0.0f, 5.0f }, 0.0f,     Priority::Low},
        StreamingSource{float3{ 55.0f, 0.0f, 5.0f }, 0.0f, Priority::Highest}
    };
    SW_REQUIRE_TRUE( streaming.setExternalSources( span<const StreamingSource>( arrSource, 2 ) ) );
    streaming.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 1u << 5, Internal::collectLoadedMask( streaming ) );
    streaming.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( ( 1u << 0 ) | ( 1u << 5 ), Internal::collectLoadedMask( streaming ) );
}

/** @brief [SceneStreamingSourcesTest] 셀 스트리밍 끝은 조각 없는 셀 · 오른 셀이면 true, 원점 밖이라 내려간 셀이면 false 다 */
SW_TEST_CASE( SceneStreamingSourcesTest, CellStreamingCompletedSkipsEmptyCells )
{
    Scene scene{ "Completed" };
    SW_REQUIRE_TRUE( scene.instantiate( Internal::makeDocument( Internal::kWholeBudgetMicroseconds ) ) );
    SceneStreamingSubsystem& streaming = scene.getObjectManager()->getSubsystem<SceneStreamingSubsystem>();
    const StreamingSource    source{
        float3{ 5.0f, 0.0f, 5.0f },
        0.0f, Priority::Normal
    };
    SW_REQUIRE_TRUE( streaming.setExternalSources( span<const StreamingSource>( &source, 1 ) ) );
    streaming.update( GameSeconds{ 0.0f } );
    SW_EXPECT_TRUE( streaming.getHostGrid().isCellStreamingCompleted( StreamingCellCoord{ 0, 0 } ) );   // 올랐다
    SW_EXPECT_FALSE( streaming.getHostGrid().isCellStreamingCompleted( StreamingCellCoord{ 3, 0 } ) );  // 조각이 있고 원점 밖이다
    SW_EXPECT_TRUE( streaming.getHostGrid().isCellStreamingCompleted( StreamingCellCoord{ 40, 40 } ) ); // 조각이 없다 — 기다릴 것이 없다
}

/**
 * @brief [SceneStreamingSourcesTest] 거대 · NaN 좌표와 거대 반경이 정의된 동작으로 묶인다 — 셀 번호는 ±2^30 에서 포화하고, NaN 위치 원점은 거절되며,
 *        거대 반경은 받은 셀만 훑어 모두 올리고 거대 위치는 아무 셀도 올리지 않는다
 */
SW_TEST_CASE( SceneStreamingSourcesTest, HugeOrNaNCoordinatesStayBounded )
{
    SW_EXPECT_LOG( "SceneStreaming.SourcePositionInvalid" );
    constexpr int32      kSaturatedCell = 1 << 30; // `StreamingCellGrid::computeCell` 의 포화 한계
    constexpr float32    kHuge          = 1.0e30f;
    StreamingCellGridDef def;
    def._cellSize      = Internal::kCellSize;
    def._loadingRadius = 6.0f;
    StreamingCellGrid grid;
    SW_REQUIRE_TRUE( StreamingCellGrid::tryCreate( def, grid ) );
    const StreamingCellCoord hugeCell = grid.computeCell( float3{ kHuge, 0.0f, -kHuge } );
    SW_EXPECT_EQUAL( kSaturatedCell, hugeCell._x );
    SW_EXPECT_EQUAL( -kSaturatedCell, hugeCell._z );
    SW_EXPECT_EQUAL( -kSaturatedCell, grid.computeCell( float3{ std::numeric_limits<float32>::quiet_NaN(), 0.0f, 0.0f } )._x );

    Scene scene{ "Bounded" };
    SW_REQUIRE_TRUE( scene.instantiate( Internal::makeDocument( Internal::kWholeBudgetMicroseconds ) ) );
    SceneStreamingSubsystem& streaming = scene.getObjectManager()->getSubsystem<SceneStreamingSubsystem>();
    const StreamingSource    nanSource{
        float3{ std::numeric_limits<float32>::quiet_NaN(), 0.0f, 5.0f },
        6.0f, Priority::Normal
    };
    SW_EXPECT_FALSE( streaming.setExternalSources( span<const StreamingSource>( &nanSource, 1 ) ) );

    // 거대 반경: 범위 셀은 수천억 개지만 받은 셀 여섯만 훑는다.
    const StreamingSource wideSource{
        float3{ 5.0f, 0.0f, 5.0f },
        kHuge, Priority::Normal
    };
    SW_REQUIRE_TRUE( streaming.setExternalSources( span<const StreamingSource>( &wideSource, 1 ) ) );
    streaming.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( ( 1u << Internal::kCellCount ) - 1u, Internal::collectLoadedMask( streaming ) );

    // 거대 위치: 포화한 셀 하나만 보고 아무 셀도 덮지 않는다 — 올라 있던 셀은 모두 내린다.
    const StreamingSource farSource{
        float3{ kHuge, 0.0f, kHuge },
        6.0f, Priority::Normal
    };
    SW_REQUIRE_TRUE( streaming.setExternalSources( span<const StreamingSource>( &farSource, 1 ) ) );
    streaming.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 0u, Internal::collectLoadedMask( streaming ) );
}

/** @brief [SceneStreamingSourcesTest] 카메라 원점도 바깥 원점과 같은 검증을 지난다 — NaN · 무한 자리는 오류로 거절되고 지난 카메라 원점이 남는다 */
SW_TEST_CASE( SceneStreamingSourcesTest, NonFiniteCameraSourceIsRefused )
{
    SW_EXPECT_LOG( "SceneStreaming.SourcePositionInvalid" );
    Scene scene{ "Camera" };
    SW_REQUIRE_TRUE( scene.instantiate( Internal::makeDocument( Internal::kWholeBudgetMicroseconds ) ) );
    SceneStreamingSubsystem& streaming = scene.getObjectManager()->getSubsystem<SceneStreamingSubsystem>();
    const float3 good{ 5.0f, 0.0f, 5.0f };
    SW_REQUIRE_TRUE( streaming.setCameraSources( span<const float3>( &good, 1 ) ) );

    const float3 arrListNaN[2] = { good, float3{ std::numeric_limits<float32>::quiet_NaN(), 0.0f, 5.0f } };
    const float3 infinitePoint{ 5.0f, 0.0f, std::numeric_limits<float32>::infinity() };
    SW_EXPECT_FALSE( streaming.setCameraSources( span<const float3>( arrListNaN, 2 ) ) );
    SW_EXPECT_FALSE( streaming.setCameraSources( span<const float3>( &infinitePoint, 1 ) ) );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( streaming.getHostGrid().getActiveSources().size() ) );
    SW_EXPECT_EQUAL( 5.0f, streaming.getHostGrid().getActiveSources()[0]._position._x );
    streaming.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( ( 1u << 0 ) | ( 1u << 1 ), Internal::collectLoadedMask( streaming ) ); // 격자 반경 6 m — 셀 1 은 5 m 떨어졌다
}

/**
 * @brief [SceneStreamingSourcesTest] 화면 뷰 목록은 주 카메라 다음에 화면 사각형 카메라를 우선순위 순으로 담고, 목록의 자리마다 스트리밍 원점이 선다
 * @details 변이: 화면 사각형이 아닌 카메라를 담으면 수 단언이, 정렬하지 않으면 순서 단언이, 첫 자리만 원점으로 넣으면 원점 수 단언이 진다.
 */
SW_TEST_CASE( SceneStreamingSourcesTest, FrameViewsListScreenRectCameras )
{
    using Internal = SceneStreamingSourcesTestInternal;
    Scene scene{ "Views" };
    SW_REQUIRE_TRUE( scene.instantiate( Internal::makeDocument( Internal::kWholeBudgetMicroseconds ) ) );
    GameObjectManager& manager      = *scene.getObjectManager();
    const utf8*        arrName[4]   = { "Primary", "RectLow", "RectHigh", "OwnMainView" };
    CameraComponent*   arrCamera[4] = {};
    for ( uint32 index = 0; index < 4; ++index )
    {
        GameObject* pObject = manager.createGameObject( hashed_string( arrName[index] ) );
        SW_REQUIRE_NOT_NULL( pObject );
        arrCamera[index] = pObject->addComponent<CameraComponent>();
        SW_REQUIRE_NOT_NULL( arrCamera[index] );
    }
    manager.mergePendingAdds();
    CameraRenderOutput screenRect{};
    screenRect._target = CameraOutputTarget::ScreenRect;
    arrCamera[1]->setRenderOutput( screenRect );
    arrCamera[1]->setPriority( 1 );
    arrCamera[2]->setRenderOutput( screenRect );
    arrCamera[2]->setPriority( 5 );

    manager.getViews().collect( arrCamera[0] );
    SW_REQUIRE_EQUAL( 3u, manager.getViews().getCount() ); // arrCamera[3] 은 주 시점 출력이라 빠진다
    SW_EXPECT_TRUE( manager.getViews().findCamera( 0 ) == arrCamera[0] );
    SW_EXPECT_TRUE( manager.getViews().findCamera( 1 ) == arrCamera[2] );
    SW_EXPECT_TRUE( manager.getViews().findCamera( 2 ) == arrCamera[1] );
    manager.getViews().collect( nullptr );
    SW_EXPECT_EQUAL( 0u, manager.getViews().getCount() );

    SceneStreamingSubsystem& streaming  = manager.getSubsystem<SceneStreamingSubsystem>();
    const float3             arrListView[2] = { float3{ 5.0f, 0.0f, 5.0f }, float3{ 35.0f, 0.0f, 5.0f } };
    SW_REQUIRE_TRUE( streaming.setCameraSources( span<const float3>( arrListView, 2 ) ) );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( streaming.getHostGrid().getActiveSources().size() ) );
    SW_EXPECT_EQUAL( 35.0f, streaming.getHostGrid().getActiveSources()[1]._position._x );
}

/**
 * @brief [SceneStreamingSourcesTest] 조각은 셀 사각형이 아니라 내용 경계로 오르고 내린다 — 피벗 셀이 반경 밖이어도 몸이 반경 안이면 올라 있고, 그 몸이 덮는 자리는 내려가 있으면 바닥이 없다
 */
SW_TEST_CASE( SceneStreamingSourcesTest, ContentBoundsDecideLoading )
{
    SceneDocument doc{};
    doc._name                                        = "LargeBody";
    doc._sceneSettings._bStreaming                   = true;
    doc._sceneSettings._cellGrid._cellSize           = 10.0f;
    doc._sceneSettings._cellGrid._loadingRadius      = 20.0f;
    doc._sceneSettings._unloadMargin                 = 0.0f;
    doc._sceneSettings._maxCellLoadsPerFrame         = 4;
    doc._sceneSettings._addToWorldBudgetMicroseconds = 1'000'000'000u;
    doc._bValid                                      = true;
    SceneDocument::StreamingCell cell{};
    cell._cell = StreamingCellCoord{ 0, 0 };
    cell._listGameObjectNode.push_back( test::SceneTestNode::make( 1, "Bridge", "5,0,5" ) );
    cell._contentBounds = StreamingCellBounds{ 2.0f, 4.0f, 45.0f, 6.0f }; // 피벗 셀 (0,0) 에서 X 45 까지 뻗은 다리
    doc._listStreamingCell.push_back( std::move( cell ) );

    Scene scene{ "LargeBody" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    SceneStreamingSubsystem& streaming = scene.getObjectManager()->getSubsystem<SceneStreamingSubsystem>();
    const auto               moveTo    = [&streaming]( float32 x )
    {
        const StreamingSource source{
            float3{ x, 0.0f, 5.0f },
            20.0f, Priority::Normal
        };
        SW_EXPECT_TRUE( streaming.setExternalSources( span<const StreamingSource>( &source, 1 ) ) );
        streaming.update( GameSeconds{ 0.0f } );
    };
    moveTo( 70.0f ); // 다리 끝에서 25 m — 반경 밖
    SW_EXPECT_FALSE( streaming.getHostGrid().isCellLoaded( StreamingCellCoord{ 0, 0 } ) );
    SW_EXPECT_TRUE( streaming.isFloorMissing( float3{ 30.0f, 1.0f, 5.0f } ) );          // 다리가 덮는 자리
    SW_EXPECT_FALSE( streaming.isFloorMissing( float3{ 30.0f, 1.0f, 15.0f } ) );        // 다리 옆 — 조각 경계는 셀 사각형(Z 0 ~ 10)에 다리를 더한 것이다
    SW_EXPECT_TRUE( streaming.getHostGrid().isCellStreamingCompleted( StreamingCellCoord{ 3, 0 } ) ); // 그 좌표의 조각은 없다 — 복제 보류는 기다리지 않는다
    moveTo( 60.0f );                                                                    // 셀 (0,0) 은 50 m 지만 다리 끝은 15 m 다
    SW_EXPECT_TRUE( streaming.getHostGrid().isCellLoaded( StreamingCellCoord{ 0, 0 } ) );
    SW_EXPECT_FALSE( streaming.isFloorMissing( float3{ 30.0f, 1.0f, 5.0f } ) );
    moveTo( 70.0f );
    SW_EXPECT_FALSE( streaming.getHostGrid().isCellLoaded( StreamingCellCoord{ 0, 0 } ) );
}

/** @brief [SceneStreamingSourcesTest] 셀 하나의 사각형은 셀 하나만 덮는다 — 위 끝이 이웃 셀 경계에 닿아도 이웃을 세지 않고, 나눗셈 반올림이 다른 셀 크기 · 음수 셀에서도 같다 */
SW_TEST_CASE( SceneStreamingSourcesTest, CellBoundsCoverOnlyThatCell )
{
    const float32 arrCellSize[] = { 10.0f, 0.1f, 3.3f };
    for ( const float32 cellSize : arrCellSize )
    {
        StreamingCellGridDef def{};
        def._cellSize = cellSize;
        StreamingCellGrid grid;
        SW_REQUIRE_TRUE( StreamingCellGrid::tryCreate( def, grid ) );
        vector<StreamingCellCoord> listCovered;
        for ( int32 index = -9; index <= 9; ++index )
        {
            const StreamingCellCoord cell{ index, -index };
            SW_EXPECT_EQUAL( int64{ 1 }, grid.countCoveredCells( grid.computeCellBounds( cell ) ) );
            grid.collectCoveredCells( grid.computeCellBounds( cell ), listCovered );
            SW_REQUIRE_EQUAL( size_t{ 1 }, listCovered.size() );
            SW_EXPECT_TRUE( listCovered[0] == cell );
        }
    }
    // 이웃 셀 안까지 넘어가면 그 이웃도 덮는다.
    StreamingCellGridDef def{};
    def._cellSize = 10.0f;
    StreamingCellGrid grid;
    SW_REQUIRE_TRUE( StreamingCellGrid::tryCreate( def, grid ) );
    SW_EXPECT_EQUAL( int64{ 2 }, grid.countCoveredCells( StreamingCellBounds{ 0.0f, 0.0f, 10.5f, 10.0f } ) );
}

/** @brief [SceneStreamingSourcesTest] 선언하지 않은 데이터 레이어에 붙은 셀이 있으면 월드를 받지 않는다 — 켤 수 없는 조각이 말없이 영영 안 오르지 않는다 */
SW_TEST_CASE( SceneStreamingSourcesTest, CellOnUndeclaredLayerIsRefused )
{
    SW_EXPECT_LOG( "SceneStreaming.CellLayerNotDeclared" );
    SceneDocument doc = Internal::makeDocument( Internal::kWholeBudgetMicroseconds );
    doc._listStreamingCell[1]._listDataLayer.push_back( "Wintr" );
    Scene scene{ "UndeclaredCellLayer" };
    SW_EXPECT_FALSE( scene.instantiate( doc ) );
    SW_EXPECT_EQUAL( 0u, scene.getObjectManager()->getSubsystem<SceneStreamingSubsystem>().getHostGrid().getCellCount() );
}

SW_TEST_FILE_END()
