#include "pch.h"

#include "Core/Base/atomic.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/Task/TaskProfileListener.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Scene/AnimationLODState.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshTangentBuilder.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Physics/Cloth/ClothComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestClothLOD )

using namespace sw;

namespace
{
    /** @struct ClothComponentTestAccess @brief `ClothComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ClothComponentTestAccess
    {
        static constexpr const utf8* kIsSimulatedAtLOD = "isSimulatedAtLOD";
        static constexpr const utf8* kComputeLODIterationCount = "computeLODIterationCount";
        static constexpr const utf8* kMakeRestVertices = "makeRestVertices";

        static bool   isSimulatedAtLOD( const ClothComponent& self, uint8 lodGrade ) { return test::ReflectedMethod<bool( uint8 )>::call( self, kIsSimulatedAtLOD, lodGrade ); }
        static uint32 computeLODIterationCount( const ClothComponent& self, uint8 lodGrade ) { return test::ReflectedMethod<uint32( uint8 )>::call( self, kComputeLODIterationCount, lodGrade ); }
        static void   makeRestVertices( const ClothComponent& self, const float3& position, const quaternion& rotation, vector<float3>& outListVertex ) { test::ReflectedMethod<void( const float3&, const quaternion&, vector<float3>& )>::call( self, kMakeRestVertices, position, rotation, outListVertex ); }
    };
} // namespace

// 천 LOD — 애니메이션 LOD 등급(그래프 · 리그 노드의 max_lod 와 같은 축)으로 반복 수를 낮추고 _maxLOD 를 넘으면 내린다. 내린 동안은 쉬는 격자다.

namespace
{
    struct ClothLODTestUtil
    {
        static constexpr float32 kTolerance = MathUtil::kLooseEpsilon;

        static bool isNear( const float3& expected, const float3& actual ) { return float3::getDistance( expected, actual ) <= kTolerance; }
    };

    /** @brief 메시 갱신 태스크(`Mesh.updateDynamicVertices`)가 돈 수입니다 — 프로파일 훅은 함수 포인터라 캡처가 없어 파일 정적 칸으로 받는다. */
    atomic<uint32> s_meshUpdateTaskCount{ 0 };

    TaskProfileListener::Zone countMeshUpdateTask( const utf8* pName, TaskProfileListener::ZoneType type )
    {
        if ( type == TaskProfileListener::ZoneType::Execute && string_view( pName ) == "Mesh.updateDynamicVertices" )
            s_meshUpdateTaskCount.fetch_add( 1, std::memory_order_acq_rel );
        return {}; // 구간을 열지 않는다 — 닫는 쪽이 불리지 않는다
    }

    void ignoreZoneEnd( const TaskProfileListener::Zone& )
    {
    }

    const TaskProfileListener kMeshUpdateTaskProbe{ &countMeshUpdateTask, &ignoreZoneEnd };
} // namespace

/**
 * @brief [ClothLODTest] LOD 를 적지 않은 천은 모든 등급에서 돌고 반복 수는 Iteration Count 그대로다
 */
SW_TEST_CASE( ClothLODTest, NoLODSimulatesEveryGrade )
{
    GameObject clothOwner;
    ClothComponent cloth{ clothOwner };
    for ( uint8 grade = 0; grade < 8; ++grade )
    {
        SW_EXPECT_TRUE( ClothComponentTestAccess::isSimulatedAtLOD( cloth, grade ) );
        SW_EXPECT_EQUAL( 5u, ClothComponentTestAccess::computeLODIterationCount( cloth, grade ) ); // 기본 Iteration Count
    }
}

/**
 * @brief [ClothLODTest] 등급 g 의 반복 수는 목록의 g - 1 번째(끝을 넘으면 마지막)이고, _maxLOD 를 넘는 등급에서는 내린다. 범위 밖 반복 수는 1..32 로 자른다
 */
SW_TEST_CASE( ClothLODTest, GradeLowersIterationsThenSuspends )
{
    GameObject clothOwner;
    ClothComponent cloth{ clothOwner };
    cloth.setLOD( 2, { 3u, 1u } );
    SW_EXPECT_EQUAL( 5u, ClothComponentTestAccess::computeLODIterationCount( cloth, 0 ) );
    SW_EXPECT_EQUAL( 3u, ClothComponentTestAccess::computeLODIterationCount( cloth, 1 ) );
    SW_EXPECT_EQUAL( 1u, ClothComponentTestAccess::computeLODIterationCount( cloth, 2 ) );
    SW_EXPECT_EQUAL( 1u, ClothComponentTestAccess::computeLODIterationCount( cloth, 7 ) );
    SW_EXPECT_TRUE( ClothComponentTestAccess::isSimulatedAtLOD( cloth, 2 ) );
    SW_EXPECT_FALSE( ClothComponentTestAccess::isSimulatedAtLOD( cloth, 3 ) );

    cloth.setLOD( -1, { 0u, 99u } );
    SW_EXPECT_EQUAL( 1u, ClothComponentTestAccess::computeLODIterationCount( cloth, 1 ) );
    SW_EXPECT_EQUAL( 32u, ClothComponentTestAccess::computeLODIterationCount( cloth, 2 ) );
    SW_EXPECT_TRUE( ClothComponentTestAccess::isSimulatedAtLOD( cloth, 200 ) );
}

/**
 * @brief [ClothLODTest] 내린 동안의 쉬는 격자는 고정 자세에 건 격자다(윗변 가운데가 자세 자리, 아래로 −Y, 행 우선)
 */
SW_TEST_CASE( ClothLODTest, RestGridHangsFromThePinPose )
{
    using Util = ClothLODTestUtil;
    GameObject clothOwner;
    ClothComponent cloth{ clothOwner }; // 폭 1 · 높이 1 · 11 × 11
    vector<float3> listVertex;
    ClothComponentTestAccess::makeRestVertices( cloth, float3{ 1.0f, 2.0f, 3.0f }, quaternion{}, listVertex );
    SW_REQUIRE_EQUAL( size_t( 121 ), listVertex.size() );
    SW_EXPECT_TRUE( Util::isNear( float3{ 0.5f, 2.0f, 3.0f }, listVertex[0] ) );   // 윗줄 왼쪽
    SW_EXPECT_TRUE( Util::isNear( float3{ 1.5f, 2.0f, 3.0f }, listVertex[10] ) );  // 윗줄 오른쪽
    SW_EXPECT_TRUE( Util::isNear( float3{ 1.5f, 1.0f, 3.0f }, listVertex[120] ) ); // 아랫줄 오른쪽
}

/**
 * @brief [ClothLODTest] 한 바퀴 두른 천은 치마다. 가운데 열이 앞(+Z), 양 끝 열이 뒤에서 만나고, 밑단은 폭 배율만큼 넓고, 물결은 밑단에만 진다
 */
SW_TEST_CASE( ClothLODTest, WrappedGridIsAFlaredSkirt )
{
    using Util = ClothLODTestUtil;
    GameObject clothOwner;
    ClothComponent cloth{ clothOwner }; // 높이 1 · 11 × 11
    test::ReflectedFieldRead::edit<float32>( cloth, "_width" )            = MathUtil::kTwoPi; // 허리 반지름 1
    test::ReflectedFieldRead::edit<float32>( cloth, "_wrapDegree" )       = 360.0f;
    test::ReflectedFieldRead::edit<float32>( cloth, "_wrapDepthScale" )   = 0.5f;
    test::ReflectedFieldRead::edit<float32>( cloth, "_bottomWidthScale" ) = 2.0f;
    vector<float3> listVertex;
    ClothComponentTestAccess::makeRestVertices( cloth, float3{}, quaternion{}, listVertex );
    SW_REQUIRE_EQUAL( size_t( 121 ), listVertex.size() );
    SW_EXPECT_TRUE( Util::isNear( float3{ 0.0f, 0.0f, 0.5f }, listVertex[5] ) );  // 윗줄 가운데가 앞
    SW_EXPECT_TRUE( Util::isNear( float3{ 0.0f, 0.0f, -0.5f }, listVertex[0] ) ); // 양 끝이 뒤에서 만난다
    SW_EXPECT_TRUE( Util::isNear( listVertex[0], listVertex[10] ) );
    SW_EXPECT_TRUE( Util::isNear( float3{ 0.0f, -1.0f, 1.0f }, listVertex[115] ) ); // 밑단은 두 배

    test::ReflectedFieldRead::edit<uint32>( cloth, "_waveCount" )  = 2;
    test::ReflectedFieldRead::edit<float32>( cloth, "_waveDepth" ) = 0.1f;
    vector<float3> listWave;
    ClothComponentTestAccess::makeRestVertices( cloth, float3{}, quaternion{}, listWave );
    SW_REQUIRE_EQUAL( listVertex.size(), listWave.size() );
    SW_EXPECT_TRUE( Util::isNear( listVertex[1], listWave[1] ) ); // 허리는 그대로
    // 밑단 둘째 열은 물결 0.2 바퀴(물결 둘 × 폭의 0.1) — 납작 배율 0.5 를 되돌려 반지름을 견준다
    const float3 axis{ 0.0f, -1.0f, 0.0f };
    const float32 flatRadius = float3::getDistance( axis, float3{ listVertex[111]._x, -1.0f, listVertex[111]._z * 2.0f } );
    const float32 waveRadius = float3::getDistance( axis, float3{ listWave[111]._x, -1.0f, listWave[111]._z * 2.0f } );
    SW_EXPECT_NEAR( 0.1f * MathUtil::sin( MathUtil::kTwoPi * 0.2f ), waveRadius - flatRadius, 1e-4f );
}

/**
 * @brief [ClothLODTest] 등급은 이 오브젝트부터 조상으로 처음 만난 스켈레탈 메시의 LOD 판정이다. 스켈레탈 메시가 없으면 0 이다
 */
SW_TEST_CASE( ClothLODTest, GradeComesFromTheSkeletalMesh )
{
    GameObjectManager      manager;
    GameObject*            pLoose     = manager.createGameObject( hashed_string( "Curtain" ) );
    ClothComponent*        pCurtain   = pLoose->addComponent<ClothComponent>();
    GameObject*            pCharacter = manager.createGameObject( hashed_string( "Knight" ) );
    SkeletalMeshComponent* pSkeletal  = pCharacter->addComponent<SkeletalMeshComponent>();
    ClothComponent*        pCape      = pCharacter->addComponent<ClothComponent>();
    SW_REQUIRE_NOT_NULL( pCurtain );
    SW_REQUIRE_NOT_NULL( pSkeletal );
    SW_REQUIRE_NOT_NULL( pCape );
    SW_EXPECT_EQUAL( uint8( 0 ), pCurtain->readLODGrade() );
    SW_EXPECT_EQUAL( uint8( 0 ), pCape->readLODGrade() );

    AnimationLODState state;
    state._lodGrade = 3;
    pSkeletal->applyAnimationLOD( state );
    pCape->setLOD( 2, {} );
    SW_EXPECT_EQUAL( uint8( 3 ), pCape->readLODGrade() );
    SW_EXPECT_FALSE( ClothComponentTestAccess::isSimulatedAtLOD( *pCape, pCape->readLODGrade() ) );
    SW_EXPECT_EQUAL( uint8( 0 ), pCurtain->readLODGrade() ); // 다른 오브젝트의 등급은 읽지 않는다
}

/**
 * @brief [ClothLODTest] 그리는 메시는 한 번 만들고 프레임마다 정점만 갈아 끼운다. 앞 프레임의 정점 벌은 그대로이고, 격자 크기가 바뀌면 새 메시다
 * @details 변이: 프레임마다 메시를 만들면 둘째 갱신 뒤 주소 · 내용 토큰 단언이 지고, 벌을 제자리에서 고치면 앞 벌의 중심이 따라 움직여 진다.
 */
SW_TEST_CASE( ClothLODTest, RenderMeshIsCreatedOnce )
{
    using Util = ClothLODTestUtil;
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Curtain" ) );
    MeshComponent*    pMesh   = pObject->addComponent<MeshComponent>();
    ClothComponent*   pCloth  = pObject->addComponent<ClothComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    SW_REQUIRE_NOT_NULL( pCloth );
    vector<float3>& listVertex = test::ReflectedFieldRead::edit<vector<float3>>( *pCloth, "_listVertex" );
    ClothComponentTestAccess::makeRestVertices( *pCloth, float3{}, quaternion{}, listVertex );
    test::ReflectedMethod<void()>::call( *pCloth, "updateRenderMesh" );
    const Mesh* const pFirst = pMesh->getRawMesh();
    SW_REQUIRE_NOT_NULL( pFirst );
    const IdentityToken                         contentID = pFirst->getContentID();
    const shared_ptr<const MeshDynamicVertices> pBefore   = pFirst->getDynamicVertices();
    SW_REQUIRE_TRUE( pBefore != nullptr );
    const float3 centerBefore = pBefore->_bounds._center;

    test::ReflectedMethod<void()>::call( *pCloth, "updateRenderMesh" );
    SW_EXPECT_TRUE( pFirst->getDynamicVertices() == pBefore ); // 정점이 그대로면(잠든 천 · LOD 로 내린 천) 다시 올리지 않는다

    for ( float3& vertex : listVertex )
    {
        vertex._x += 1.0f;
    }
    test::ReflectedMethod<void()>::call( *pCloth, "updateRenderMesh" );
    SW_EXPECT_TRUE( pMesh->getRawMesh() == pFirst );
    SW_EXPECT_TRUE( pFirst->getContentID() == contentID );
    SW_EXPECT_TRUE( pFirst->getDynamicVertices() != pBefore );
    SW_EXPECT_TRUE( Util::isNear( centerBefore, pBefore->_bounds._center ) );
    SW_EXPECT_TRUE( Util::isNear( centerBefore + float3{ 1.0f, 0.0f, 0.0f }, pFirst->getLocalBoundsCenter() ) );

    test::ReflectedFieldRead::edit<uint32>( *pCloth, "_columnCount" ) = 5;
    ClothComponentTestAccess::makeRestVertices( *pCloth, float3{}, quaternion{}, listVertex );
    test::ReflectedMethod<void()>::call( *pCloth, "updateRenderMesh" );
    SW_EXPECT_TRUE( pMesh->getRawMesh() != pFirst );
}

/**
 * @brief [ClothLODTest] 천 메시는 노멀 · 탄젠트를 GPU 모프 컴퓨트에 맡기고, 앞면 삼각형은 +Z · 뒷면은 -Z 로 감기며, UV 는 격자 자리(열 · 행을 0..1 로 편 값)다
 * @details 변이: GPU 변형을 켜지 않으면 첫 단언이 지고, 감김이 뒤집히면 컴퓨트 노멀이 뒤집혀 그 면이 컬링되며 감김 단언이 진다. 칸의 귀와 UV 를 어긋나게 풀면 UV 단언이 진다.
 */
SW_TEST_CASE( ClothLODTest, RenderMeshWindingAndUVFollowTheGrid )
{
    using Util = ClothLODTestUtil;
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Curtain" ) );
    MeshComponent*    pMesh   = pObject->addComponent<MeshComponent>();
    ClothComponent*   pCloth  = pObject->addComponent<ClothComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    SW_REQUIRE_NOT_NULL( pCloth );
    vector<float3>& listVertex = test::ReflectedFieldRead::edit<vector<float3>>( *pCloth, "_listVertex" );
    ClothComponentTestAccess::makeRestVertices( *pCloth, float3{}, quaternion{}, listVertex );
    test::ReflectedMethod<void()>::call( *pCloth, "updateRenderMesh" );
    // 휜 천(z 가 x 의 제곱을 따른다) — 두 번째 갱신의 벌을 본다.
    for ( float3& vertex : listVertex )
    {
        vertex._z = vertex._x * vertex._x;
    }
    test::ReflectedMethod<void()>::call( *pCloth, "updateRenderMesh" );
    SW_REQUIRE_NOT_NULL( pMesh->getRawMesh() );
    SW_EXPECT_TRUE( pMesh->getRawMesh()->isGPUMorphEnabled() );
    SW_EXPECT_TRUE( pMesh->getRawMesh()->isGPUNormalRebuild() );

    vector<MeshVertex>        listScratch;
    const vector<uint32>&     listIndex   = pMesh->getRawMesh()->getIndices();
    const vector<MeshVertex>& listCurrent = pMesh->getRawMesh()->getCPUView().getCurrentVertices( listScratch );
    SW_EXPECT_EQUAL( size_t( 121 ), pMesh->getRawMesh()->getDynamicVertices()->_listSourcePosition.size() ); // 갱신은 격자 위치만 넘긴다
    SW_REQUIRE_EQUAL( size_t( 1200 ), listIndex.size() ); // 앞 · 뒷면, 칸 100 × 삼각형 넷
    SW_REQUIRE_EQUAL( size_t( 242 ), listCurrent.size() ); // 격자 11 × 11 의 앞 · 뒷면
    uint32 flippedCount = 0;
    for ( size_t corner = 0; corner + 2 < listIndex.size(); corner += 3 )
    {
        const float3  first = listCurrent[listIndex[corner]].getPosition();
        const float3  face  = ( listCurrent[listIndex[corner + 1]].getPosition() - first ).cross( listCurrent[listIndex[corner + 2]].getPosition() - first );
        const float32 sign  = listIndex[corner] < 121 ? 1.0f : -1.0f;
        if ( face._z * sign <= 0.0f )
            ++flippedCount;
    }
    SW_EXPECT_EQUAL( 0u, flippedCount );

    // UV — 정점의 위치가 가리키는 격자 정점(행 우선 11 × 11)의 열 · 행이다.
    constexpr uint32 kGridSize     = 11;
    uint32           mismatchCount = 0;
    for ( const MeshVertex& vertex : listCurrent )
    {
        size_t gridIndex = 0;
        while ( gridIndex < listVertex.size() && Util::isNear( listVertex[gridIndex], vertex.getPosition() ) == false )
        {
            ++gridIndex;
        }
        const float32 expectedU = static_cast<float32>( gridIndex % kGridSize ) / static_cast<float32>( kGridSize - 1 );
        const float32 expectedV = static_cast<float32>( gridIndex / kGridSize ) / static_cast<float32>( kGridSize - 1 );
        const bool    bSameUV   = MathUtil::abs( expectedU - vertex._arrUV[0] ) <= Util::kTolerance && MathUtil::abs( expectedV - vertex._arrUV[1] ) <= Util::kTolerance;
        if ( gridIndex >= listVertex.size() || bSameUV == false )
            ++mismatchCount;
    }
    SW_EXPECT_EQUAL( 0u, mismatchCount );
}

/**
 * @brief [ClothLODTest] 천이 첫 기하에 적는 탄젠트는 쉬는 격자에서 `MeshTangentBuilder::computeTangents` 가 구하는 값과 같다(손잡이 · 이음매 표시는 비트까지)
 * @details 변이: 앞 · 뒷면의 부호를 바꾸거나 이음매 표시를 빼면 노멀 맵의 초록이 뒤집히거나 변위가 두 면을 벌리고, 여기서 w 가 어긋난다.
 */
SW_TEST_CASE( ClothLODTest, FirstGeometryTangentsMatchTheBuilder )
{
    using Util = ClothLODTestUtil;
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Curtain" ) );
    MeshComponent*    pMesh   = pObject->addComponent<MeshComponent>();
    ClothComponent*   pCloth  = pObject->addComponent<ClothComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    SW_REQUIRE_NOT_NULL( pCloth );
    ClothComponentTestAccess::makeRestVertices( *pCloth, float3{}, quaternion{}, test::ReflectedFieldRead::edit<vector<float3>>( *pCloth, "_listVertex" ) );
    test::ReflectedMethod<void()>::call( *pCloth, "updateRenderMesh" );
    SW_REQUIRE_NOT_NULL( pMesh->getRawMesh() );
    const vector<MeshVertex>& listActual   = pMesh->getRawMesh()->getCPUView().getVertices();
    vector<MeshVertex>        listExpected = listActual;
    SW_REQUIRE_EQUAL( size_t( 242 ), listExpected.size() );
    MeshTangentBuilder::computeTangents( listExpected, pMesh->getRawMesh()->getIndices() );
    uint32 mismatchCount = 0;
    for ( size_t index = 0; index < listExpected.size(); ++index )
    {
        const bool bSame = listExpected[index]._arrTangent[3] == listActual[index]._arrTangent[3] && Util::isNear( listExpected[index].getTangent(), listActual[index].getTangent() );
        mismatchCount += bSame ? 0u : 1u;
    }
    SW_EXPECT_EQUAL( 0u, mismatchCount );
}

/**
 * @brief [ClothLODTest] 격자 위치만 넣어 갱신하는 천 메시의 정점 위치 · 경계는 같은 격자로 새로 지은 천 메시와 비트까지 같다. 갱신한 뒤 컴포넌트 값을 바꿔도 메시는 갱신한 때의 값이다
 * @details 변이: 메시가 입력 사본 대신 컴포넌트의 정점을 빌려 읽으면 뒤에 바꾼 값이 섞인다.
 */
SW_TEST_CASE( ClothLODTest, PositionUpdateMatchesFirstBuild )
{
    GameObjectManager       manager;
    vector<MeshComponent*>  listUpdatedMesh;
    vector<MeshComponent*>  listFreshMesh;
    vector<vector<float3>*> listUpdatedVertex;
    constexpr uint32        kClothCount = 16;
    for ( uint32 index = 0; index < kClothCount * 2; ++index )
    {
        const bool      bUpdated = index < kClothCount;
        GameObject*     pObject  = manager.createGameObject( hashed_string( "Curtain" ) );
        MeshComponent*  pMesh    = pObject->addComponent<MeshComponent>();
        ClothComponent* pCloth   = pObject->addComponent<ClothComponent>();
        SW_REQUIRE_NOT_NULL( pMesh );
        SW_REQUIRE_NOT_NULL( pCloth );
        vector<float3>& listVertex = test::ReflectedFieldRead::edit<vector<float3>>( *pCloth, "_listVertex" );
        ClothComponentTestAccess::makeRestVertices( *pCloth, float3{}, quaternion{}, listVertex );
        if ( bUpdated )
            test::ReflectedMethod<void()>::call( *pCloth, "updateRenderMesh" ); // 첫 기하
        for ( float3& vertex : listVertex )
        {
            vertex._z = vertex._x * vertex._x + static_cast<float32>( index % kClothCount );
        }
        test::ReflectedMethod<void()>::call( *pCloth, "updateRenderMesh" ); // 앞 절반은 위치 갱신, 나머지는 첫 기하
        ( bUpdated ? listUpdatedMesh : listFreshMesh ).push_back( pMesh );
        if ( bUpdated )
            listUpdatedVertex.push_back( &listVertex );
    }
    for ( vector<float3>* pListVertex : listUpdatedVertex )
    {
        pListVertex->assign( pListVertex->size(), float3{ 99.0f, 99.0f, 99.0f } );
    }
    uint32             mismatchCount = 0;
    vector<MeshVertex> listUpdatedScratch;
    vector<MeshVertex> listFreshScratch;
    for ( uint32 index = 0; index < kClothCount; ++index )
    {
        const Mesh&               updated     = *listUpdatedMesh[index]->getRawMesh();
        const Mesh&               fresh       = *listFreshMesh[index]->getRawMesh();
        const float3              center      = updated.getLocalBoundsCenter();
        const float3              freshCenter = fresh.getLocalBoundsCenter();
        const vector<MeshVertex>& listUpdated = updated.getCPUView().getCurrentVertices( listUpdatedScratch );
        const vector<MeshVertex>& listFresh   = fresh.getCPUView().getCurrentVertices( listFreshScratch );
        SW_REQUIRE_EQUAL( listFresh.size(), listUpdated.size() );
        // 탄젠트는 견주지 않는다 — 방향은 모프 컴퓨트가 구하고, 손잡이 · 이음매 표시는 `FirstGeometryTangentsMatchTheBuilder` 가 본다.
        bool bSame = Memory::compare( &center, &freshCenter, sizeof( float3 ) ) == 0 && updated.getBoundingRadius() == fresh.getBoundingRadius();
        for ( size_t vertexIndex = 0; vertexIndex < listFresh.size(); ++vertexIndex )
        {
            const float3 position      = listUpdated[vertexIndex].getPosition();
            const float3 freshPosition = listFresh[vertexIndex].getPosition();
            bSame                      = bSame && Memory::compare( &position, &freshPosition, sizeof( float3 ) ) == 0 &&
                    Memory::compare( listUpdated[vertexIndex]._arrUV, listFresh[vertexIndex]._arrUV, sizeof( listFresh[vertexIndex]._arrUV ) ) == 0;
        }
        mismatchCount += bSame ? 0u : 1u;
    }
    SW_EXPECT_EQUAL( 0u, mismatchCount );
}

/**
 * @brief [ClothLODTest] 물리 프레임 끝은 천마다 태스크를 내지 않고, 천마다의 메시는 그 프레임의 제 정점을 그린다
 * @details 천 수만큼 워커를 깨우던 모양을 막는다(천 64 장에서 게임 스레드 약 0.65 ms). 변이: 위치 갱신을 메시마다 태스크로 넘기면 센 수가 0 이 아니고, 병렬 본문이 남의 칸을 읽으면 정점이 어긋난다.
 */
SW_TEST_CASE( ClothLODTest, FrameEndLaunchesNoTaskPerCloth )
{
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::isEveryEngineSubsystemBound() ); // 아니면 태스크를 낼 풀이 없어, 되돌아가도 통과한다
    constexpr uint32        kClothCount = 8;
    constexpr GameSeconds   kFrame{ 1.0f / 60.0f };
    GameObjectManager       manager;
    vector<MeshComponent*>  listMesh;
    vector<ClothComponent*> listCloth;
    for ( uint32 index = 0; index < kClothCount; ++index )
    {
        GameObject* pObject = manager.createGameObject( hashed_string( "Curtain" ) );
        listMesh.push_back( pObject->addComponent<MeshComponent>() );
        listCloth.push_back( pObject->addComponent<ClothComponent>() );
        SW_REQUIRE_NOT_NULL( listMesh.back() );
        SW_REQUIRE_NOT_NULL( listCloth.back() );
        listCloth.back()->setLayer( hashed_string( "Default" ) );
        listCloth.back()->setPinMode( index % 2 == 0 ? ClothPinMode::None : ClothPinMode::TopEdge ); // 떨어지는 천과 걸린 천은 정점이 다르다
    }
    manager.beginPlay();
    manager.update( kFrame );
    manager.update( kFrame );

    s_meshUpdateTaskCount.store( 0, std::memory_order_relaxed );
    const Subscription probe = TaskProfileListener::bind( &kMeshUpdateTaskProbe );
    manager.update( kFrame );
    manager.update( kFrame );
    uint32             mismatchCount = 0;
    vector<MeshVertex> listScratch;
    for ( uint32 index = 0; index < kClothCount; ++index )
    {
        const vector<float3>& listPosition = listCloth[index]->getVertices();
        SW_REQUIRE_EQUAL( size_t( 121 ), listPosition.size() );
        SW_REQUIRE_NOT_NULL( listMesh[index]->getRawMesh() );
        const vector<MeshVertex>& listCurrent = listMesh[index]->getRawMesh()->getCPUView().getCurrentVertices( listScratch ); // 넘긴 갱신이 있으면 여기서 기다린다
        SW_REQUIRE_EQUAL( listPosition.size() * 2, listCurrent.size() );
        for ( size_t vertexIndex = 0; vertexIndex < listPosition.size(); ++vertexIndex )
        {
            mismatchCount += ClothLODTestUtil::isNear( listPosition[vertexIndex], listCurrent[vertexIndex].getPosition() ) ? 0u : 1u; // 오브젝트가 원점이라 메시 공간이 월드다
        }
    }
    SW_EXPECT_EQUAL( 0u, mismatchCount );
    SW_EXPECT_TRUE( listCloth[0]->getVertices()[0]._y < listCloth[1]->getVertices()[0]._y ); // 천마다 다른 모양이라 위 비교가 비어 있지 않다
    SW_EXPECT_EQUAL( 0u, s_meshUpdateTaskCount.load( std::memory_order_acquire ) );
}

SW_TEST_FILE_END()
