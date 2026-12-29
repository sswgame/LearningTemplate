/**
 * @file TestEditorViewportRayPick.cpp
 * @brief 뷰포트 클릭 피킹(`EditorViewportRayPick::pick`)이 경계 구가 아니라 메시 상자 · 삼각형으로 고르는지 씬 밖의 지역 매니저로 봅니다(감사 E-10).
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Viewport/Model/EditorViewportRayPick.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertexAnimation.h"
#include "Engine/Rendering/Graphics/Mesh/PrimitiveMeshBuilder.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Math/RayTestInput.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEditorViewportRayPick )
using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorViewportRayPickTestAccess @brief `EditorViewportRayPick` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorViewportRayPickTestAccess
    {
        static constexpr const utf8* kGetGroundAxis = "getGroundAxis";

        static uint32 getGroundAxis( ViewDimension dimension ) { return test::ReflectedMethod<uint32( ViewDimension )>::callStatic<EditorViewportRayPick>( kGetGroundAxis, dimension ); }
    };

    struct EditorViewportRayPickTestInternal
    {
        /** @brief 내장 도형 @p pMeshID 를 단 메시 오브젝트를 @p position · @p scale 에 둡니다. */
        static sw::GameObject* spawnMesh( sw::GameObjectManager& manager, const utf8* pName, const utf8* pMeshID, const sw::float3& position, const sw::float3& scale )
        {
            sw::GameObject* pObject = manager.createGameObject( sw::hashed_string( pName ) );
            if ( pObject == nullptr )
                return nullptr;
            sw::MeshComponent* pMesh = pObject->addComponent<sw::MeshComponent>();
            if ( pMesh == nullptr )
                return nullptr;
            pMesh->setMesh( sw::PrimitiveMeshBuilder::getOrCreatePrimitive( pMeshID ) );
            pMesh->setWorldPosition( position );
            pMesh->setLocalScale( scale );
            return pObject;
        }
    };
} // namespace

/**
 * @brief [EditorViewportRayPickTest] 길고 얇은 기둥 옆 빈 곳은 아무것도 집지 않는다 — 경계 구(반지름 약 5 m)나 피벗 둘레 기본 반지름(0.35 m)이 아니라 메시가 판정한다
 */
SW_TEST_CASE( EditorViewportRayPickTest, EmptySpaceBesidePillarPicksNothing )
{
    using Internal = EditorViewportRayPickTestInternal;

    sw::GameObjectManager manager;
    sw::GameObject*       pPillar = Internal::spawnMesh( manager, "Pillar", "Cube", sw::float3{ 0.0f, 0.0f, 0.0f }, sw::float3{ 0.2f, 6.0f, 0.2f } );
    SW_REQUIRE_NOT_NULL( pPillar );
    manager.mergePendingAdds();
    manager.flushSceneTransforms();

    sw::editor::EditorViewportRayPick::PickResult result{};
    // 피벗에서 0.3 m — 기둥(반 폭 0.1 m) 밖이고 기본 반지름 안이다.
    SW_EXPECT_FALSE( sw::editor::EditorViewportRayPick::pick( &manager, sw::test::RayTestInput::makeToward( sw::float3{ 0.3f, 0.0f, -10.0f }, sw::float3{ 0.3f, 0.0f, 0.0f } ), sw::ViewDimension::Scene3D, result ) );
    SW_EXPECT_TRUE( result._pObject == nullptr );
    // 2 m 위 — 경계 구 안이고 기둥 밖이다.
    SW_EXPECT_FALSE( sw::editor::EditorViewportRayPick::pick( &manager, sw::test::RayTestInput::makeToward( sw::float3{ 1.0f, 2.0f, -10.0f }, sw::float3{ 1.0f, 2.0f, 0.0f } ), sw::ViewDimension::Scene3D, result ) );

    // 기둥 정면은 집고, 거리는 앞면(z = -0.1)까지다.
    SW_REQUIRE_TRUE( sw::editor::EditorViewportRayPick::pick( &manager, sw::test::RayTestInput::makeToward( sw::float3{ 0.0f, 2.0f, -10.0f }, sw::float3{ 0.0f, 2.0f, 0.0f } ), sw::ViewDimension::Scene3D, result ) );
    SW_EXPECT_TRUE( result._pObject == pPillar );
    SW_EXPECT_NEAR( 9.9f, result._distance, 1e-3f );
}

/**
 * @brief [EditorViewportRayPickTest] 큰 바닥 위 작은 큐브는 큐브를 집는다 — 바닥의 큰 경계 구가 먼저 맞아도 표면이 더 가까운 큐브가 이긴다. 큐브 밖은 바닥 표면까지의 거리로 바닥이다
 */
SW_TEST_CASE( EditorViewportRayPickTest, SmallCubeOnLargeFloorPicksCube )
{
    using Internal = EditorViewportRayPickTestInternal;

    sw::GameObjectManager manager;
    sw::GameObject*       pFloor = Internal::spawnMesh( manager, "Floor", "Plane", sw::float3{ 0.0f, 0.0f, 0.0f }, sw::float3{ 40.0f, 1.0f, 40.0f } );
    sw::GameObject*       pCube  = Internal::spawnMesh( manager, "SmallCube", "Cube", sw::float3{ 0.0f, 0.5f, 0.0f }, sw::float3{ 1.0f, 1.0f, 1.0f } );
    SW_REQUIRE_NOT_NULL( pFloor );
    SW_REQUIRE_NOT_NULL( pCube );
    manager.mergePendingAdds();
    manager.flushSceneTransforms();

    sw::editor::EditorViewportRayPick::PickResult result{};
    SW_REQUIRE_TRUE( sw::editor::EditorViewportRayPick::pick( &manager, sw::test::RayTestInput::makeToward( sw::float3{ 0.0f, 10.0f, -10.0f }, sw::float3{ 0.0f, 0.5f, 0.0f } ), sw::ViewDimension::Scene3D, result ) );
    SW_EXPECT_TRUE( result._pObject == pCube );

    const sw::float3 eye{ 5.0f, 10.0f, -5.0f };
    SW_REQUIRE_TRUE( sw::editor::EditorViewportRayPick::pick( &manager, sw::test::RayTestInput::makeToward( eye, sw::float3{ 5.0f, 0.0f, 5.0f } ), sw::ViewDimension::Scene3D, result ) );
    SW_EXPECT_TRUE( result._pObject == pFloor );
    SW_EXPECT_NEAR( 10.0f * sw::MathUtil::sqrt( 2.0f ), result._distance, 1e-3f );
}

/**
 * @brief [EditorViewportRayPickTest] 경계가 없는 오브젝트(빈 트랜스폼)는 여전히 피벗 둘레 기본 반지름으로 집힌다
 */
SW_TEST_CASE( EditorViewportRayPickTest, BoundlessObjectUsesFallbackRadius )
{
    sw::GameObjectManager manager;
    sw::GameObject*       pEmpty = manager.createGameObject( sw::hashed_string( "EmptyPivot" ) );
    SW_REQUIRE_NOT_NULL( pEmpty );
    sw::SceneComponent* pScene = pEmpty->addComponent<sw::SceneComponent>();
    SW_REQUIRE_NOT_NULL( pScene );
    pScene->setWorldPosition( sw::float3{ 3.0f, 0.0f, 0.0f } );
    manager.mergePendingAdds();
    manager.flushSceneTransforms();

    sw::editor::EditorViewportRayPick::PickResult result{};
    SW_REQUIRE_TRUE( sw::editor::EditorViewportRayPick::pick( &manager, sw::test::RayTestInput::makeToward( sw::float3{ 3.2f, 0.0f, -10.0f }, sw::float3{ 3.2f, 0.0f, 0.0f } ), sw::ViewDimension::Scene3D, result ) );
    SW_EXPECT_TRUE( result._pObject == pEmpty );
    SW_EXPECT_FALSE( sw::editor::EditorViewportRayPick::pick( &manager, sw::test::RayTestInput::makeToward( sw::float3{ 3.5f, 0.0f, -10.0f }, sw::float3{ 3.5f, 0.0f, 0.0f } ), sw::ViewDimension::Scene3D, result ) );
}

/**
 * @brief [EditorViewportRayPickTest] 정점 애니메이션(VAT) 메시는 레스트가 아니라 표가 그리는 자리로 집힌다 — 표의 한 프레임이 큐브를 X 로 5 m 옮겼으면 옮긴 자리를 누를 때 집고 레스트 자리는 빈 곳이다
 */
SW_TEST_CASE( EditorViewportRayPickTest, VertexAnimatedMeshPicksDrawnPose )
{
    sw::shared_ptr<sw::Mesh> mesh = sw::PrimitiveMeshBuilder::createPrimitive( "Cube" );
    SW_REQUIRE_NOT_NULL( mesh.get() );
    const uint32           vertexCount = mesh->getVertexCount();
    sw::vector<sw::float3> listPosition;
    sw::vector<sw::float3> listNormal;
    for ( const sw::MeshVertex& vertex : mesh->getCPUView().getVertices() )
    {
        listPosition.push_back( sw::float3{ vertex._arrPosition[0] + 5.0f, vertex._arrPosition[1], vertex._arrPosition[2] } );
        listNormal.push_back( vertex.getNormal() );
    }
    sw::shared_ptr<sw::MeshVertexAnimation> animation = sw::make_shared<sw::MeshVertexAnimation>();
    animation->_frameCount                            = 1;
    animation->_vertexCount                           = vertexCount;
    animation->_duration                              = sw::Duration::fromSeconds( 1 );
    SW_REQUIRE_TRUE( animation->quantize( listPosition, listNormal ) );
    mesh->setVertexAnimation( animation );

    sw::GameObjectManager manager;
    sw::GameObject*       pCrowd = manager.createGameObject( sw::hashed_string( "VertexAnimated" ) );
    SW_REQUIRE_NOT_NULL( pCrowd );
    sw::MeshComponent* pMesh = pCrowd->addComponent<sw::MeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setMesh( mesh );
    pMesh->setBoundsRadius( 6.0f ); // 컬링 구가 그리는 자리를 덮는다(VAT 메시는 데이터가 반지름을 적는다)
    manager.mergePendingAdds();
    manager.flushSceneTransforms();

    sw::editor::EditorViewportRayPick::PickResult result{};
    SW_REQUIRE_TRUE( sw::editor::EditorViewportRayPick::pick( &manager, sw::test::RayTestInput::makeToward( sw::float3{ 5.0f, 0.0f, -10.0f }, sw::float3{ 5.0f, 0.0f, 0.0f } ), sw::ViewDimension::Scene3D, result ) );
    SW_EXPECT_TRUE( result._pObject == pCrowd );
    SW_EXPECT_NEAR( 9.5f, result._distance, 1e-2f );
    SW_EXPECT_FALSE( sw::editor::EditorViewportRayPick::pick( &manager, sw::test::RayTestInput::makeToward( sw::float3{ 0.0f, 0.0f, -10.0f }, sw::float3{ 0.0f, 0.0f, 0.0f } ), sw::ViewDimension::Scene3D, result ) );
}

/**
 * @brief [EditorViewportRayPickTest] 바닥은 보기 차원이 정한다 — 2D 직교 카메라(+Z 를 보는 레이)는 Z = 0 에 닿고, 같은 레이로 3D 바닥(Y = 0)은 나란해 닿지 않는다.
 *        결함이면 자가 2D 에서도 Y = 0 만 보아 아무 점도 잡지 못했다
 */
SW_TEST_CASE( EditorViewportRayPickTest, GroundFollowsTheViewDimension )
{
    const sw::Ray flatRay = sw::test::RayTestInput::makeToward( sw::float3{ 3.0f, 4.0f, -10.0f }, sw::float3{ 3.0f, 4.0f, 0.0f } );
    sw::float3    hitPoint{};
    SW_REQUIRE_TRUE( sw::editor::EditorViewportRayPick::rayHitsGround( flatRay, sw::ViewDimension::Flat2D, hitPoint ) );
    SW_EXPECT_NEAR( 3.0f, hitPoint._x, 1e-4f );
    SW_EXPECT_NEAR( 4.0f, hitPoint._y, 1e-4f );
    SW_EXPECT_EQUAL( 0.0f, hitPoint._z );
    SW_EXPECT_FALSE( sw::editor::EditorViewportRayPick::rayHitsGround( flatRay, sw::ViewDimension::Scene3D, hitPoint ) );
    SW_EXPECT_EQUAL( 2u, EditorViewportRayPickTestAccess::getGroundAxis( sw::ViewDimension::Flat2D ) );
    SW_EXPECT_EQUAL( 1u, EditorViewportRayPickTestAccess::getGroundAxis( sw::ViewDimension::Scene3D ) );
}

SW_TEST_FILE_END()
