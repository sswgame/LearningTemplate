#include "pch.h"

#include "Core/Concurrency/DiskIOForbiddenScope.h"
#include "Core/Container/unordered_set.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Memory/Memory.h"
#include "Core/TestFramework/ScopedAssertCapture.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Graphics/View/LODView.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/Visual/Component/MeshComponent.h"
#include "Engine/Visual/Component/MeshSectionComponent.h"
#include "Engine/Visual/MeshLODSettings.h"
#include "Engine/Visual/MeshLODSubsystem.h"

using namespace sw;

// MeshLODSystemTest — 메시 LOD 고르기: 워커로 나눠 고르고 게임 스레드가 차례로 넣은 결과가 컴포넌트 하나씩 직렬로 고른 결과와 같다(nogpu).

namespace
{
    struct TestMeshLODSystemInternal
    {
        /** @brief 정점 넷의 사각형(반지름 약 0.7)입니다. */
        static vector<MeshVertex> makeQuadVertices()
        {
            vector<MeshVertex> listVertex( 4 );
            const float32      arrPosition[4][2] = {
                {0.0f, 0.0f},
                {1.0f, 0.0f},
                {1.0f, 1.0f},
                {0.0f, 1.0f}
            };
            for ( size_t index = 0; index < listVertex.size(); ++index )
            {
                listVertex[index]._arrPosition[0] = arrPosition[index][0];
                listVertex[index]._arrPosition[1] = arrPosition[index][1];
                listVertex[index]._arrNormal[2]   = 1.0f;
                listVertex[index]._arrUV[0]       = arrPosition[index][0];
                listVertex[index]._arrUV[1]       = 1.0f - arrPosition[index][1];
                listVertex[index]._arrColor[3]    = 1.0f;
            }
            return listVertex;
        }

        /** @brief 단계 셋(원본 + 오차 @p firstError · @p secondError 의 거친 단계 둘)을 가진 메시입니다. */
        static shared_ptr<Mesh> makeLODMesh( float32 firstError, float32 secondError )
        {
            shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
            if ( mesh->setGeometry( makeQuadVertices(), vector<uint32>{ 0, 1, 2, 0, 2, 3 } ) == false )
                return nullptr;
            vector<MeshLODLevel> listLevel;
            for ( const float32 error : { firstError, secondError } )
            {
                MeshLODLevel level{};
                level._listVertex = makeQuadVertices();
                level._listVertex.resize( 3 );
                Mesh::computeTangents( level._listVertex );
                level._listIndex = vector<uint32>{ 0, 1, 2 };
                level._error     = error;
                listLevel.push_back( std::move( level ) );
            }
            return mesh->setLODs( std::move( listLevel ) ) ? mesh : nullptr;
        }

        /** @brief (0, 0, -10) 에서 +Z 를 보는 시야각 90° · 정사각 화면의 뷰입니다. 투영 y 배율이 1 이라 클립 w 가 곧 +Z 거리다. */
        static LODView makeView()
        {
            const float3   eye  = float3{ 0.0f, 0.0f, -10.0f };
            const float4x4 view = float4x4::makeLookAt( eye, float3{ 0.0f, 0.0f, 0.0f }, float3{ 0.0f, 1.0f, 0.0f } );
            const float4x4 proj = float4x4::makePerspectiveFieldOfView( MathUtil::kPi * 0.5f, 1.0f, 0.1f, 1000.0f );
            return LODView::make( view * proj, eye );
        }
    };
} // namespace

/**
 * @brief [MeshLODSystemTest] 허용 오차를 다시 투영하면 기준 높이 화면에서 정확히 허용 픽셀이고, 오차가 그 경계 바로 안인 단계는 고르고 바로 밖인 단계는 고르지 않는다
 * @details 단계 오차 × 투영 / 깊이 <= 허용 픽셀 판정(`LODView::computeAllowedError` · `Mesh::selectLOD`)의 경계다. 고운 쪽으로 돌아가는 여유도 이 경계에서 본다.
 *          눈이 구 안이면 허용 0(가장 고운 단계), 절두체 밖이면 허용 무한(가장 거친 단계)이다. GPU 컬링(`gpu_cull.hlsl`)도 같은 식이다.
 */
SW_TEST_CASE( MeshLODSystemTest, ProjectedErrorBoundaryPicksLevel )
{
    using Internal                  = TestMeshLODSystemInternal;
    const MeshLODSettings& settings = MeshLODSettings::getDefault();
    const LODView          view     = Internal::makeView();
    constexpr float32      kDepth   = 30.0f;
    const float3           center{ 0.0f, 0.0f, kDepth - 10.0f };
    const float32          allowed = LODView::computeAllowedError( view, center, 0.5f, settings.computeErrorNDC() );
    // 길이 L 은 깊이 w 에서 L × 배율 / w × (높이 / 2) 픽셀이다(배율 1).
    const float32 pixels = allowed / kDepth * settings._referenceViewHeight * 0.5f;
    SW_EXPECT_NEAR( settings._maxErrorPixels, pixels, settings._maxErrorPixels * 1.0e-4f );

    const shared_ptr<Mesh> mesh = Internal::makeLODMesh( allowed * 0.999f, allowed * 1.001f );
    SW_REQUIRE_NOT_NULL( mesh.get() );
    SW_EXPECT_EQUAL( 1u, MeshLODSubsystem::selectNextLOD( *mesh, allowed, 0u ) );
    // 단계 2 에서는 허용이 여유만큼 더 줄어야 고운 쪽으로 간다 — 경계 바로 안이라 그대로다.
    SW_EXPECT_EQUAL( 2u, MeshLODSubsystem::selectNextLOD( *mesh, allowed, 2u ) );
    // 허용이 여유를 넘게 줄면(두 단계 오차 모두 여유를 둔 허용 밖) 원본까지 돌아간다.
    const float32 shrunk = allowed * 0.99f / ( 1.0f + settings._refineHysteresis );
    SW_EXPECT_EQUAL( 0u, MeshLODSubsystem::selectNextLOD( *mesh, shrunk, 2u ) );

    SW_EXPECT_EQUAL( 0.0f, LODView::computeAllowedError( view, float3{ 0.0f, 0.0f, -10.0f }, 0.5f, settings.computeErrorNDC() ) );
    SW_EXPECT_EQUAL( MathUtil::kMaxFloat, LODView::computeAllowedError( view, float3{ 0.0f, 0.0f, -50.0f }, 0.5f, settings.computeErrorNDC() ) );
}

/**
 * @brief [MeshLODSystemTest] 거리가 다른 메시 수백 개를 한 번에 고른 단계가 컴포넌트마다 `selectNextLOD`( 허용 오차, 지금 단계 ) 로 직렬로 고른 단계와 같다
 * @details 병렬 본문은 고르기만 하고 적용(`setLODIndex`)은 게임 스레드가 목록 순서로 하므로, 나누는 방법과 상관없이 결과가 같아야 한다. 단계가 둘 이상 나와야 판정이 뜻을 가진다.
 *          오차 0.05 · 0.3 은 1080 기준 1 px 에서 거리 약 27 m · 162 m 의 경계다.
 */
SW_TEST_CASE( MeshLODSystemTest, ParallelPickMatchesSerialPickPerComponent )
{
    constexpr uint32       kMeshCount = 512;
    const shared_ptr<Mesh> mesh       = TestMeshLODSystemInternal::makeLODMesh( 0.05f, 0.3f );
    SW_REQUIRE_NOT_NULL( mesh.get() );
    SW_REQUIRE_TRUE( mesh->getLODCount() > 1 );

    GameObjectManager      manager;
    vector<MeshComponent*> listComponent;
    for ( uint32 meshIndex = 0; meshIndex < kMeshCount; ++meshIndex )
    {
        GameObject* pObject = manager.createGameObject( hashed_string( "LODMesh" ) );
        SW_REQUIRE_NOT_NULL( pObject );
        MeshComponent* pMesh = pObject->addComponent<MeshComponent>();
        SW_REQUIRE_NOT_NULL( pMesh );
        pMesh->setWorldPosition( float3{ 0.0f, 0.0f, 0.5f * static_cast<float32>( meshIndex ) } ); // 눈에서 10 ~ 265 m
        pMesh->setMesh( mesh );
        listComponent.push_back( pMesh );
    }
    manager.mergePendingAdds();
    manager.flushSceneTransforms();
    SW_REQUIRE_EQUAL( kMeshCount, static_cast<uint32>( manager.getPrimitiveRegistry().getLODPrimitives().size() ) );

    MeshLODSubsystem& lodSystem = manager.getSubsystem<MeshLODSubsystem>();
    lodSystem.setViews( vector<LODView>{ TestMeshLODSystemInternal::makeView() } );
    // 기대값은 고르기 전에 같은 입력(허용 오차 · 지금 단계)으로 하나씩 구한다.
    vector<uint32> listExpected;
    for ( const MeshComponent* pMesh : listComponent )
    {
        const optional<float32> allowedError = lodSystem.computeAllowedError( *pMesh );
        SW_REQUIRE_TRUE( allowedError.has_value() );
        listExpected.push_back( MeshLODSubsystem::selectNextLOD( *mesh, *allowedError, pMesh->getLODIndex() ) );
    }

    lodSystem.update( 0.0f );

    unordered_set<uint32> uniqueSetLOD;
    for ( uint32 meshIndex = 0; meshIndex < kMeshCount; ++meshIndex )
    {
        SW_EXPECT_EQUAL( listExpected[meshIndex], listComponent[meshIndex]->getLODIndex() );
        uniqueSetLOD.insert( listComponent[meshIndex]->getLODIndex() );
    }
    SW_EXPECT_TRUE( uniqueSetLOD.size() >= 2u );
}

/**
 * @brief [MeshLODSystemTest] 디스크 IO 를 막은 구간(렌더 스레드 패킷)에서 기본 정책을 읽어도 단언이 없다
 * @details GPU 컬링(`FramePassRecorder::fillCullParams`)이 렌더 스레드에서 처음 읽을 수 있다. 변이: `getDefault` 를 처음 부를 때 파일을 읽는 꼴로 되돌리면
 *          이 테스트가 먼저 불렀을 때 구간 안 파일 읽기가 단언한다.
 */
SW_TEST_CASE( MeshLODSystemTest, DefaultSettingsReadWithoutDiskIO )
{
    const test::ScopedAssertCapture capture;
    {
        const DiskIOForbiddenScope forbidden;
        SW_EXPECT_TRUE( MeshLODSettings::getDefault()._referenceViewHeight >= 1.0f );
    }
    SW_EXPECT_EQUAL( 0u, capture.getCount() );
}

/**
 * @brief [MeshLODSystemTest] 빈 뷰 목록(카메라를 지운 프레임)은 "뷰 없음" 이라 지난 단계를 둔다
 * @details 빈 목록을 "뷰를 받았다" 로 치면 화면 크기가 모두 0 이라 가장 거친 단계로 가고, 카메라가 돌아온 첫 프레임을 그 단계로 그렸다.
 */
SW_TEST_CASE( MeshLODSystemTest, EmptyViewListKeepsLastLOD )
{
    const shared_ptr<Mesh> mesh = TestMeshLODSystemInternal::makeLODMesh( 0.05f, 0.3f );
    SW_REQUIRE_NOT_NULL( mesh.get() );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "LODMesh" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    MeshComponent* pMesh = pObject->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setMesh( mesh ); // 눈에서 10 m
    manager.mergePendingAdds();
    manager.flushSceneTransforms();

    MeshLODSubsystem& lodSystem = manager.getSubsystem<MeshLODSubsystem>();
    lodSystem.setViews( vector<LODView>{ TestMeshLODSystemInternal::makeView() } );
    lodSystem.update( 0.0f );
    const uint32 picked = pMesh->getLODIndex();
    SW_REQUIRE_TRUE( picked + 1 < mesh->getLODCount() ); // 가장 거친 단계가 아니어야 판정이 뜻을 가진다

    lodSystem.setViews( vector<LODView>{} );
    SW_EXPECT_FALSE( lodSystem.hasViews() );
    SW_EXPECT_FALSE( lodSystem.computeAllowedError( *pMesh ).has_value() ); // 무한이 아니라 값 없음 — 무한이면 고르는 쪽이 가장 거친 단계로 간다
    SW_EXPECT_TRUE( lodSystem.needsCPUSelection() );
    lodSystem.update( 0.0f );
    SW_EXPECT_EQUAL( picked, pMesh->getLODIndex() );
}

/**
 * @brief [MeshLODSystemTest] 한 오너에 메시 컴포넌트가 둘이어도 구간은 따르는 주 메시(첫 메시 컴포넌트)의 단계만 받는다. 단계를 넣는 차례와 상관없다
 * @details LOD 목록에 든 차례는 비동기 로드가 도착한 차례라 실행마다 다를 수 있다. 다른 메시 컴포넌트가 구간 단계를 쓰면 그 차례로 이긴 쪽이 갈렸다.
 *          메시를 새로 빌린 구간(`followSourceMesh`)도 주 메시가 이미 고른 단계로 시작한다.
 */
SW_TEST_CASE( MeshLODSystemTest, SectionFollowsSourceMeshRegardlessOfApplyOrder )
{
    const shared_ptr<Mesh> mesh = TestMeshLODSystemInternal::makeLODMesh( 0.05f, 0.3f );
    SW_REQUIRE_NOT_NULL( mesh.get() );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "LODOwner" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    MeshComponent*        pSource  = pObject->addComponent<MeshComponent>();
    MeshSectionComponent* pSection = pObject->addComponent<MeshSectionComponent>();
    MeshComponent*        pOther   = pObject->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pSource );
    SW_REQUIRE_NOT_NULL( pSection );
    SW_REQUIRE_NOT_NULL( pOther );
    pSource->setMesh( mesh );
    pOther->setMesh( mesh );
    manager.mergePendingAdds();
    SW_REQUIRE_TRUE( pSection->findSourceMeshComponent() == pSource );
    SW_REQUIRE_TRUE( pSection->getRawMesh() == mesh.get() );

    // 주 메시 먼저, 다른 메시 나중.
    pSource->setLODIndex( 1 );
    pOther->setLODIndex( 2 );
    SW_EXPECT_EQUAL( 1u, pSection->getLODIndex() );
    // 거꾸로.
    pOther->setLODIndex( 0 );
    pSource->setLODIndex( 2 );
    pOther->setLODIndex( 1 );
    SW_EXPECT_EQUAL( 2u, pSection->getLODIndex() );

    pSection->setLODIndex( 0 ); // 구간 자신의 단계만 흩뜨린다(구간은 남에게 건네지 않는다)
    pSection->followSourceMesh();
    SW_EXPECT_EQUAL( 2u, pSection->getLODIndex() );
}
