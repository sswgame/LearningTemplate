// MeshDynamicTangentsTest — 동적 메시(`Mesh::setDynamicVertices`)의 갱신 탄젠트가 정렬부터 다시 구한 값(`MeshTangentBuilder::computeTangents`)과 비트까지 같은가입니다. 디바이스 없음(nogpu).
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshTangentBuilder.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"

#include "Framework/ScopedAllocationCount.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMeshDynamicTangents )

using namespace sw;

namespace
{
    /**
     * @brief 천 꼴 격자입니다 — 입자마다 위치 · 노멀 · UV 하나를 두고, 칸마다 삼각형 둘을 면 수만큼 삼각형 목록으로 풉니다(둘째 면은 감김 · 노멀이 반대).
     * @details 입자의 x · y 는 열 · 행 번호다. 묶는 키는 바이트로 견주므로(리틀 엔디언 float) x 가 0 · 2 · 3 · 1, y 가 0 · 2 · 1 차례로 선다 —
     *          입자 (0, 0) 의 묶음은 정렬 순서의 맨 앞, (1, 1) 의 묶음은 맨 뒤라 둘은 이웃하지 않는다.
     */
    struct TangentTestGrid
    {
        static constexpr uint32 kColumnCount = 4;
        static constexpr uint32 kRowCount    = 3;
        /** @brief 정렬 순서에서 서로 떨어진 두 입자입니다(구조체 설명). 앞쪽 입자는 삼각형 목록의 정점 0 이다. */
        static constexpr uint32 kFirstParticle = 0;
        static constexpr uint32 kFarParticle   = kColumnCount + 1;

        vector<float3> _listPosition;
        vector<float3> _listNormal;
        vector<float2> _listUV;

        /** @brief @p phase 만큼 휜 격자입니다(0 이면 평면). 높이가 열의 제곱을 따라 면마다 기울기가 다르다. */
        static TangentTestGrid makeBent( float32 phase )
        {
            TangentTestGrid grid;
            for ( uint32 row = 0; row < kRowCount; ++row )
            {
                for ( uint32 column = 0; column < kColumnCount; ++column )
                {
                    const float32 x = static_cast<float32>( column );
                    const float32 y = static_cast<float32>( row );
                    grid._listPosition.push_back( float3{ x, y, phase * ( x * x + y ) * 0.125f } );
                    grid._listNormal.push_back( float3{ -phase * x * 0.25f, -phase * 0.125f, 1.0f }.normalized() );
                    grid._listUV.push_back( float2{ x / static_cast<float32>( kColumnCount - 1 ), y / static_cast<float32>( kRowCount - 1 ) } );
                }
            }
            return grid;
        }

        /** @brief 삼각형 목록입니다. @p faceCount 가 2 면 뒷면(감김 · 노멀 반대)을 칸마다 함께 냅니다. */
        vector<MeshVertex> makeTriangleList( uint32 faceCount ) const
        {
            vector<MeshVertex> listVertex;
            for ( uint32 row = 0; row + 1 < kRowCount; ++row )
            {
                for ( uint32 column = 0; column + 1 < kColumnCount; ++column )
                {
                    const uint32 topLeft            = row * kColumnCount + column;
                    const uint32 bottomLeft         = topLeft + kColumnCount;
                    const uint32 arrFaceIndex[2][6] = {
                        {topLeft,  bottomLeft, topLeft + 1, topLeft + 1,     bottomLeft, bottomLeft + 1},
                        {topLeft, topLeft + 1,  bottomLeft, topLeft + 1, bottomLeft + 1,     bottomLeft}
                    };
                    for ( uint32 face = 0; face < faceCount; ++face )
                    {
                        for ( const uint32 index : arrFaceIndex[face] )
                        {
                            const float3 normal = face == 0 ? _listNormal[index] : _listNormal[index] * -1.0f;
                            listVertex.push_back( MeshVertex::make( _listPosition[index], normal, _listUV[index] ) );
                        }
                    }
                }
            }
            return listVertex;
        }
    };

    /** @brief @p vertices 로 한 번 갱신하고, 메시가 든 정점이 같은 입력을 정렬부터 다시 구한 값(`MeshTangentBuilder::computeTangents`)과 비트까지 같은가입니다. */
    bool updateMatchesFullTangents( Mesh& mesh, const vector<MeshVertex>& listVertex )
    {
        vector<MeshVertex> listExpected = listVertex;
        MeshTangentBuilder::computeTangents( listExpected );
        if ( mesh.setDynamicVertices( listVertex ) == false )
            return false;
        const vector<MeshVertex>& listActual = mesh.getDynamicVertices()->_listVertex;
        return listActual.size() == listExpected.size() && Memory::compare( listActual.data(), listExpected.data(), listExpected.size() * sizeof( MeshVertex ) ) == 0;
    }
} // namespace

/**
 * @brief [MeshDynamicTangentsTest] 양면 천 격자를 갱신마다 움직여도 탄젠트는 정렬부터 다시 구한 값과 비트까지 같다. 접혀 노멀이 0 이 된 입자(앞 · 뒷면이 한 묶음이 된다)와 다시 펴진 갱신도 같다
 * @details 둘째 갱신이 정점 순서를 세우고 그 뒤 갱신은 그 순서를 다시 쓴다(정렬 없음). 접힌 갱신 · 펴진 갱신은 묶음이 바뀌어 다시 정렬하는 길이다.
 */
SW_TEST_CASE( MeshDynamicTangentsTest, MovingClothKeepsFullTangents )
{
    using Grid = TangentTestGrid;
    const shared_ptr<Mesh> mesh       = Mesh::create( MeshCPUAccess::Keep );
    const float32          arrPhase[] = { 0.0f, 0.5f, 1.0f, 1.5f };
    for ( const float32 phase : arrPhase )
    {
        SW_EXPECT_TRUE( updateMatchesFullTangents( *mesh, Grid::makeBent( phase ).makeTriangleList( 2 ) ) );
    }
    // 평면 격자의 탄젠트는 +X 다(UV 의 u 가 x 를 따른다) — 견주는 두 값이 함께 비어 있지 않다.
    SW_EXPECT_NEAR( 1.0f, mesh->getCPUView().getVertices()[0]._arrTangent[0], 1e-5f );

    Grid folded                            = Grid::makeBent( 2.0f );
    folded._listNormal[Grid::kFarParticle] = float3{ 0.0f, 0.0f, 0.0f };
    SW_EXPECT_TRUE( updateMatchesFullTangents( *mesh, folded.makeTriangleList( 2 ) ) );
    SW_EXPECT_TRUE( updateMatchesFullTangents( *mesh, Grid::makeBent( 2.5f ).makeTriangleList( 2 ) ) );
    SW_EXPECT_TRUE( updateMatchesFullTangents( *mesh, Grid::makeBent( 3.0f ).makeTriangleList( 2 ) ) );
}

/**
 * @brief [MeshDynamicTangentsTest] 갱신 사이에 묶음이 생기고 풀려도 탄젠트 · 이음매 표시는 정렬부터 다시 구한 값과 비트까지 같다(단면 격자)
 * @details 변이: 앞 갱신의 정점 순서를 검사 없이 다시 쓰면, 정렬 순서에서 떨어진 두 입자가 한 자리에 온 갱신에서 이음매 표시가 빠지고 키까지 같아진 갱신에서 두 묶음이 따로 더해져 진다.
 */
SW_TEST_CASE( MeshDynamicTangentsTest, WeldsThatAppearAndLeaveAreFollowed )
{
    using Grid = TangentTestGrid;
    const shared_ptr<Mesh> mesh       = Mesh::create( MeshCPUAccess::Keep );
    const float32          arrPhase[] = { 0.0f, 1.0f, 1.5f }; // 둘째 갱신이 순서를 세우고 셋째가 다시 쓴다
    for ( const float32 phase : arrPhase )
    {
        SW_EXPECT_TRUE( updateMatchesFullTangents( *mesh, Grid::makeBent( phase ).makeTriangleList( 1 ) ) );
    }
    vector<MeshVertex> listScratch;
    SW_EXPECT_FALSE( mesh->getCPUView().getCurrentVertices( listScratch )[0].isOnSeam() );

    // 떨어진 두 입자가 한 자리에 온다 — 노멀 · UV 가 다른 정점이 한 위치에 모여 그 정점들이 이음매가 된다.
    Grid touching                              = Grid::makeBent( 2.0f );
    touching._listPosition[Grid::kFarParticle] = touching._listPosition[Grid::kFirstParticle];
    SW_EXPECT_TRUE( updateMatchesFullTangents( *mesh, touching.makeTriangleList( 1 ) ) );
    SW_EXPECT_TRUE( mesh->getCPUView().getCurrentVertices( listScratch )[0].isOnSeam() );
    SW_EXPECT_TRUE( updateMatchesFullTangents( *mesh, Grid::makeBent( 2.5f ).makeTriangleList( 1 ) ) );
    SW_EXPECT_FALSE( mesh->getCPUView().getCurrentVertices( listScratch )[0].isOnSeam() );

    // 위치 · 노멀 · UV 가 모두 같아진다 — 두 입자의 정점이 한 묶음으로 더해진다.
    Grid merged                              = Grid::makeBent( 3.0f );
    merged._listPosition[Grid::kFarParticle] = merged._listPosition[Grid::kFirstParticle];
    merged._listNormal[Grid::kFarParticle]   = merged._listNormal[Grid::kFirstParticle];
    merged._listUV[Grid::kFarParticle]       = merged._listUV[Grid::kFirstParticle];
    SW_EXPECT_TRUE( updateMatchesFullTangents( *mesh, merged.makeTriangleList( 1 ) ) );
    SW_EXPECT_TRUE( updateMatchesFullTangents( *mesh, Grid::makeBent( 3.5f ).makeTriangleList( 1 ) ) );
}

/**
 * @brief [MeshDynamicTangentsTest] 인덱스를 받은 동적 메시(고유 정점, 수가 3 의 배수가 아니다)도 갱신 탄젠트가 정렬부터 다시 구한 값과 비트까지 같고 인덱스는 처음 것 그대로다
 * @details 변이: 갱신이 정점 수를 삼각형 목록으로 검사하면 둘째 갱신이 거절돼 진다.
 */
SW_TEST_CASE( MeshDynamicTangentsTest, IndexedTopologyIsKeptAcrossUpdates )
{
    const vector<uint32> listIndex = { 0, 2, 1, 1, 2, 3 };
    const auto           makeQuad  = []( float32 height )
    {
        vector<MeshVertex> listVertex;
        for ( uint32 index = 0; index < 4; ++index )
        {
            const float32 x = static_cast<float32>( index % 2 );
            const float32 y = static_cast<float32>( index / 2 );
            listVertex.push_back( MeshVertex::make( float3{ x, y, height * x * y }, float3{ 0.0f, 0.0f, 1.0f }, float2{ x, y } ) );
        }
        return listVertex;
    };
    const shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
    SW_EXPECT_FALSE( mesh->setDynamicVertices( makeQuad( 0.0f ), vector<uint32>{ 0, 1, 4 } ) ); // 정점 밖 번호
    SW_REQUIRE_TRUE( mesh->setDynamicVertices( makeQuad( 0.0f ), vector<uint32>( listIndex ) ) );
    const float32 arrHeight[] = { 0.5f, 1.0f };
    for ( const float32 height : arrHeight )
    {
        vector<MeshVertex> listExpected = makeQuad( height );
        MeshTangentBuilder::computeTangents( listExpected, listIndex );
        SW_REQUIRE_TRUE( mesh->setDynamicVertices( makeQuad( height ) ) );
        SW_EXPECT_EQUAL( 0, Memory::compare( mesh->getDynamicVertices()->_listVertex.data(), listExpected.data(), listExpected.size() * sizeof( MeshVertex ) ) );
    }
    SW_EXPECT_EQUAL( 6u, mesh->getIndexCount() );
}

/**
 * @brief [MeshDynamicTangentsTest] 여러 메시의 갱신을 읽지 않고 잇달아 넘겨도 정점 · 경계가 그 자리에서 구한 값과 비트까지 같다
 * @details 변이: 읽는 함수가 기다리지 않으면 앞 갱신의 벌을 읽고, 다음 갱신 · 소멸이 기다리지 않으면 도는 계산의 정점 순서를 함께 고친다.
 */
SW_TEST_CASE( MeshDynamicTangentsTest, LaunchedUpdatesMatchInlineResults )
{
    using Grid = TangentTestGrid;
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::isEveryEngineSubsystemBound() ); // 아니면 그 자리에서 돌아, 기다림이 없어도 통과한다
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().getWorkerCount() > 0 );
    constexpr uint32         kMeshCount  = 32;
    constexpr uint32         kFrameCount = 4;
    const auto               computePhase = []( uint32 meshIndex, uint32 frame ) { return static_cast<float32>( frame ) + static_cast<float32>( meshIndex ) * 0.03125f; };
    vector<shared_ptr<Mesh>> listMesh;
    for ( uint32 meshIndex = 0; meshIndex < kMeshCount; ++meshIndex )
    {
        listMesh.push_back( Mesh::create( MeshCPUAccess::Keep ) );
        SW_REQUIRE_TRUE( listMesh.back()->setDynamicVertices( Grid::makeBent( computePhase( meshIndex, 0 ) ).makeTriangleList( 2 ) ) );
    }
    for ( uint32 frame = 1; frame < kFrameCount; ++frame )
    {
        for ( uint32 meshIndex = 0; meshIndex < kMeshCount; ++meshIndex )
        {
            SW_REQUIRE_TRUE( listMesh[meshIndex]->setDynamicVertices( Grid::makeBent( computePhase( meshIndex, frame ) ).makeTriangleList( 2 ) ) );
        }
    }
    uint32 mismatchCount = 0;
    for ( uint32 meshIndex = 0; meshIndex < kMeshCount; ++meshIndex )
    {
        const Mesh&        mesh         = *listMesh[meshIndex];
        vector<MeshVertex> listExpected = Grid::makeBent( computePhase( meshIndex, kFrameCount - 1 ) ).makeTriangleList( 2 );
        MeshTangentBuilder::computeTangents( listExpected );
        const MeshBounds expectedBounds = MeshBounds::compute( listExpected );
        // 메시마다 처음 부르는 접근자를 바꾼다 — 경계도 벌도 스스로 기다린다.
        const bool                bBoundsFirst = meshIndex % 3 == 0 && Memory::compare( &mesh.getLocalBoundsMax(), &expectedBounds._max, sizeof( float3 ) ) != 0;
        const vector<MeshVertex>& listActual   = mesh.getDynamicVertices()->_listVertex;
        const float3              center       = mesh.getLocalBoundsCenter();
        const float32             radius       = mesh.getBoundingRadius();
        const bool                bSameBounds  = Memory::compare( &center, &expectedBounds._center, sizeof( float3 ) ) == 0 && Memory::compare( &radius, &expectedBounds._radius, sizeof( float32 ) ) == 0;
        const bool                bSameVertex  = listActual.size() == listExpected.size() && Memory::compare( listActual.data(), listExpected.data(), listExpected.size() * sizeof( MeshVertex ) ) == 0;
        mismatchCount += bBoundsFirst || bSameBounds == false || bSameVertex == false ? 1u : 0u;
    }
    SW_EXPECT_EQUAL( 0u, mismatchCount );

    for ( const shared_ptr<Mesh>& mesh : listMesh )
    {
        SW_EXPECT_TRUE( mesh->setDynamicVertices( Grid::makeBent( 9.0f ).makeTriangleList( 2 ) ) );
    }
    listMesh.clear(); // 띄운 채 소멸한다 — 소멸이 기다린다
}

/**
 * @brief [MeshDynamicTangentsTest] 위치만으로 하는 갱신은 노멀을 GPU 가 구하는 동적 메시만, 정점 수가 위치 수의 배수일 때만 받는다. 거절하면 벌은 그대로다
 * @details 변이: 노멀 재계산을 묻지 않으면 정점 풀의 옛 정점을 그대로 그리는 메시가 위치만 받아 멈춘 모양으로 그려진다.
 */
SW_TEST_CASE( MeshDynamicTangentsTest, PositionUpdateNeedsGPUNormalRebuild )
{
    const shared_ptr<Mesh> plain = Mesh::create( MeshCPUAccess::Keep );
    SW_REQUIRE_TRUE( plain->setDynamicVertices( vector<MeshVertex>( 6 ) ) );
    SW_EXPECT_FALSE( plain->setDynamicPositions( vector<float3>( 3 ), float4x4::Identity ) );

    const shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
    mesh->enableGPUNormalRebuild();
    SW_EXPECT_FALSE( mesh->setDynamicPositions( vector<float3>( 3 ), float4x4::Identity ) ); // 아직 동적이 아니다
    SW_REQUIRE_TRUE( mesh->setDynamicVertices( vector<MeshVertex>( 6 ) ) );
    const shared_ptr<const MeshDynamicVertices> pFirst = mesh->getDynamicVertices();
    SW_EXPECT_FALSE( mesh->setDynamicPositions( vector<float3>{}, float4x4::Identity ) );
    SW_EXPECT_FALSE( mesh->setDynamicPositions( vector<float3>( 4 ), float4x4::Identity ) );
    SW_EXPECT_TRUE( mesh->getDynamicVertices() == pFirst );
    SW_EXPECT_TRUE( mesh->setDynamicPositions( vector<float3>( 3 ), float4x4::Identity ) );
    SW_EXPECT_TRUE( mesh->getDynamicVertices() != pFirst );
}

/**
 * @brief [MeshDynamicTangentsTest] 위치 갱신은 놓인 벌을 되써 할당하지 않고, 렌더가 쥔 벌은 덮지 않는다
 * @details 변이: 갱신마다 벌을 새로 만들면 할당 수가 0 이 아니고, 소유 수를 보지 않고 되쓰면 쥔 벌의 위치가 바뀐다.
 */
SW_TEST_CASE( MeshDynamicTangentsTest, PositionUpdatesReuseReleasedVertices )
{
    const shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
    mesh->enableGPUNormalRebuild();
    SW_REQUIRE_TRUE( mesh->setDynamicVertices( vector<MeshVertex>( 6 ) ) );
    vector<float3> listPosition( 3, float3{ 1.0f, 2.0f, 3.0f } );
    SW_REQUIRE_TRUE( mesh->setDynamicPositions( listPosition, float4x4::Identity ) );
    const shared_ptr<const MeshDynamicVertices> pHeld = mesh->getDynamicVertices(); // 렌더 스냅샷이 쥔 벌
    // 쥔 벌 밖에 번갈아 쓸 벌 둘이 생긴다.
    SW_REQUIRE_TRUE( mesh->setDynamicPositions( listPosition, float4x4::Identity ) );
    SW_REQUIRE_TRUE( mesh->setDynamicPositions( listPosition, float4x4::Identity ) );
    bool   bAccepted       = true;
    uint64 allocationCount = 0;
    {
        const test::ScopedAllocationCount allocations;
        for ( uint32 frame = 0; frame < 8u; ++frame )
        {
            listPosition[0]._x = static_cast<float32>( frame ) + 10.0f;
            bAccepted          = mesh->setDynamicPositions( listPosition, float4x4::Identity ) && bAccepted;
        }
        allocationCount = allocations.getCount();
    }
    SW_EXPECT_TRUE( bAccepted );
    SW_EXPECT_EQUAL( uint64{ 0 }, allocationCount );
    SW_EXPECT_NEAR( 1.0f, pHeld->getVertexPosition( 0 )._x, 0.0f );
    SW_EXPECT_NEAR( 17.0f, mesh->getDynamicVertices()->getVertexPosition( 0 )._x, 0.0f );
    SW_EXPECT_NEAR( 17.0f, mesh->getLocalBoundsMax()._x, 0.0f );
}

/**
 * @brief [MeshDynamicTangentsTest] 정점 갱신도 놓인 벌을 되쓰고, 렌더가 쥔 벌은 덮지 않는다. 부르는 쪽의 정점 목록은 그대로 남아 다시 채워 쓸 수 있다
 * @details 갱신이 워커에서 돌아 이 스레드의 할당 수로는 보이지 않으므로, 놓은 벌이 사라지지 않았는지를 약한 참조로 본다. 변이: 갱신마다 벌을 새로 만들면 놓은 벌이 만료된다.
 */
SW_TEST_CASE( MeshDynamicTangentsTest, VertexUpdatesReuseReleasedVertices )
{
    using Grid                  = TangentTestGrid;
    const shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
    SW_REQUIRE_TRUE( mesh->setDynamicVertices( Grid::makeBent( 0.0f ).makeTriangleList( 2 ) ) );
    const vector<MeshVertex> listHeldSource = Grid::makeBent( 0.5f ).makeTriangleList( 2 );
    SW_REQUIRE_TRUE( mesh->setDynamicVertices( listHeldSource ) );
    SW_EXPECT_EQUAL( mesh->getVertexCount(), static_cast<uint32>( listHeldSource.size() ) );
    const shared_ptr<const MeshDynamicVertices> pHeld = mesh->getDynamicVertices(); // 렌더 스냅샷이 쥔 벌
    SW_REQUIRE_TRUE( mesh->setDynamicVertices( Grid::makeBent( 1.0f ).makeTriangleList( 2 ) ) );
    const weak_ptr<const MeshDynamicVertices> pReleased = mesh->getDynamicVertices();
    SW_REQUIRE_TRUE( mesh->setDynamicVertices( Grid::makeBent( 1.5f ).makeTriangleList( 2 ) ) );
    SW_EXPECT_TRUE( mesh->getDynamicVertices() != pReleased.lock() );
    SW_EXPECT_FALSE( pReleased.expired() );

    // 놓은 벌이 다음 갱신의 벌이다. 값은 새로 구한 것과 같고 쥔 벌은 그대로다.
    SW_EXPECT_TRUE( updateMatchesFullTangents( *mesh, Grid::makeBent( 2.0f ).makeTriangleList( 2 ) ) );
    SW_EXPECT_TRUE( mesh->getDynamicVertices() == pReleased.lock() );
    vector<MeshVertex> listHeldExpected = listHeldSource;
    MeshTangentBuilder::computeTangents( listHeldExpected );
    SW_REQUIRE_EQUAL( listHeldExpected.size(), pHeld->_listVertex.size() );
    SW_EXPECT_EQUAL( 0, Memory::compare( pHeld->_listVertex.data(), listHeldExpected.data(), listHeldExpected.size() * sizeof( MeshVertex ) ) );
}

/**
 * @brief [MeshDynamicTangentsTest] 위치 갱신과 정점 갱신이 벌을 나눠 써도 벌은 마지막에 넣은 한 가지만 든다
 * @details 변이: 되쓴 벌의 원천 위치를 비우지 않으면 정점 갱신 뒤에도 옛 위치가 읽힌다.
 */
SW_TEST_CASE( MeshDynamicTangentsTest, ReusedVerticesHoldOnlyTheLastKindOfUpdate )
{
    const shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
    mesh->enableGPUNormalRebuild();
    vector<MeshVertex> listVertex( 6 );
    SW_REQUIRE_TRUE( mesh->setDynamicVertices( listVertex ) );
    const vector<float3> listPosition( 3, float3{ 1.0f, 2.0f, 3.0f } );
    SW_REQUIRE_TRUE( mesh->setDynamicPositions( listPosition, float4x4::Identity ) );
    SW_REQUIRE_TRUE( mesh->setDynamicPositions( listPosition, float4x4::Identity ) ); // 벌 둘이 모두 위치를 들었다
    listVertex[0].setPosition( float3{ 9.0f, 0.0f, 0.0f } );
    SW_REQUIRE_TRUE( mesh->setDynamicVertices( listVertex ) );
    SW_EXPECT_FALSE( mesh->getDynamicVertices()->hasSourcePositions() );
    SW_EXPECT_NEAR( 9.0f, mesh->getDynamicVertices()->getVertexPosition( 0 )._x, 0.0f );
    SW_EXPECT_NEAR( 9.0f, mesh->getLocalBoundsMax()._x, 0.0f );
    SW_REQUIRE_TRUE( mesh->setDynamicPositions( listPosition, float4x4::Identity ) );
    SW_REQUIRE_TRUE( mesh->setDynamicPositions( listPosition, float4x4::Identity ) ); // 정점을 들었던 벌이다
    SW_EXPECT_TRUE( mesh->getDynamicVertices()->_listVertex.empty() );
    SW_EXPECT_NEAR( 1.0f, mesh->getDynamicVertices()->getVertexPosition( 0 )._x, 0.0f );
}

/**
 * @brief [MeshDynamicTangentsTest] 정점 순서를 다시 쓰는 탄젠트 계산은 작업 목록이 자란 뒤 할당하지 않는다. 정렬을 다시 하는 갱신도 같다
 * @details 변이: 작업 목록 하나라도 계산 안의 지역 목록으로 두면 할당 수가 0 이 아니다.
 */
SW_TEST_CASE( MeshDynamicTangentsTest, TangentScratchStopsAllocating )
{
    using Grid = TangentTestGrid;
    MeshTangentBuilder::Scratch scratch;
    vector<MeshVertex>          listVertex = Grid::makeBent( 0.0f ).makeTriangleList( 2 );
    const vector<uint32>        listIndex  = MeshTangentBuilder::makeTriangleListIndices( static_cast<uint32>( listVertex.size() ) );
    MeshTangentBuilder::computeTangentsAndReuseOrder( listVertex, listIndex, scratch ); // 순서를 세운다
    MeshTangentBuilder::computeTangentsAndReuseOrder( listVertex, listIndex, scratch ); // 순서를 다시 쓴다

    vector<MeshVertex> listMoved           = Grid::makeBent( 1.0f ).makeTriangleList( 2 );
    Grid               folded              = Grid::makeBent( 2.0f );
    folded._listNormal[Grid::kFarParticle] = float3{ 0.0f, 0.0f, 0.0f }; // 앞 · 뒷면이 한 묶음이 되어 다시 정렬한다
    vector<MeshVertex> listFolded          = folded.makeTriangleList( 2 );
    uint64             allocationCount     = 0;
    {
        const test::ScopedAllocationCount allocations;
        MeshTangentBuilder::computeTangentsAndReuseOrder( listMoved, listIndex, scratch );
        MeshTangentBuilder::computeTangentsAndReuseOrder( listFolded, listIndex, scratch );
        allocationCount = allocations.getCount();
    }
    SW_EXPECT_EQUAL( uint64{ 0 }, allocationCount );
}

/**
 * @brief [MeshDynamicTangentsTest] 노멀을 GPU 가 구하는 동적 메시는 부르는 쪽이 채운 첫 탄젠트를 그대로 쓴다. 한 정점이라도 비었거나 GPU 가 구하지 않는 메시면 `computeTangents` 의 값이다
 * @details 변이: 채운 탄젠트를 다시 구하면 일부러 다르게 준 값이 사라지고(천마다 첫 프레임에 정렬이 돈다), 채웠는지 묻지 않으면 빈 w 가 GPU 에 올라가 노멀 맵 부호가 없어진다.
 */
SW_TEST_CASE( MeshDynamicTangentsTest, GivenFirstTangentsAreKeptForGPUNormalRebuild )
{
    const vector<uint32> listIndex = { 0, 2, 1, 1, 2, 3 };
    vector<MeshVertex>   listGiven;
    for ( uint32 index = 0; index < 4; ++index )
    {
        const float32 x = static_cast<float32>( index % 2 );
        const float32 y = static_cast<float32>( index / 2 );
        listGiven.push_back( MeshVertex::make( float3{ x, y, 0.0f }, float3{ 0.0f, 0.0f, 1.0f }, float2{ x, y } ) );
        listGiven.back().setTangent( float3{ 0.0f, 1.0f, 0.0f } ); // 구한 값(+X)과 다르다
        listGiven.back()._arrTangent[3] = MeshVertex::makeSeamTangentW( 1.0f, MeshVertex::kSeamEdgeMaskAll );
    }
    vector<MeshVertex> listComputed = listGiven;
    MeshTangentBuilder::computeTangents( listComputed, listIndex );
    vector<MeshVertex> listPartial = listGiven;
    listPartial[2]._arrTangent[3]  = 0.0f;

    const auto isStoredAs = [&listIndex]( bool bGPUNormalRebuild, const vector<MeshVertex>& listInput, const vector<MeshVertex>& listExpected )
    {
        const shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
        if ( bGPUNormalRebuild )
            mesh->enableGPUNormalRebuild();
        if ( mesh->setDynamicVertices( vector<MeshVertex>( listInput ), vector<uint32>( listIndex ) ) == false )
            return false;
        const vector<MeshVertex>& listStored = mesh->getCPUView().getVertices();
        return listStored.size() == listExpected.size() && Memory::compare( listStored.data(), listExpected.data(), listExpected.size() * sizeof( MeshVertex ) ) == 0;
    };
    SW_EXPECT_TRUE( isStoredAs( true, listGiven, listGiven ) );
    SW_EXPECT_TRUE( isStoredAs( true, listPartial, listComputed ) );
    SW_EXPECT_TRUE( isStoredAs( false, listGiven, listComputed ) );
}

SW_TEST_FILE_END()
