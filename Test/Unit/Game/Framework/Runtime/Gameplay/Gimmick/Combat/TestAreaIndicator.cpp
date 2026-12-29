#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/AreaIndicatorComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestAreaIndicator )

using namespace sw;

namespace
{
    /** @struct AreaIndicatorComponentTestAccess @brief `AreaIndicatorComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AreaIndicatorComponentTestAccess
    {
        static constexpr const utf8* kRebuildVertices = "rebuildVertices";

        static void rebuildVertices( const vector<float3>& listPoint, uint32 rowCount, vector<MeshVertex>& outListVertex ) { test::ReflectedMethod<void( const vector<float3>&, uint32, vector<MeshVertex>& )>::callStatic<AreaIndicatorComponent>( kRebuildVertices, listPoint, rowCount, outListVertex ); }
    };
} // namespace

SW_TEST_CASE( AreaIndicatorTest, ShapeContains )
{
    AreaShape shape{};
    shape._radius      = 4.0f;
    shape._innerRadius = 1.0f;
    SW_EXPECT_TRUE( shape.contains( 0.0f, -2.0f ) );
    SW_EXPECT_FALSE( shape.contains( 0.0f, 0.5f ) ); // 고리 안쪽
    shape._type      = AreaShapeType::Sector;
    shape._halfAngle = Radians::fromDegrees( 45.0f );
    SW_EXPECT_TRUE( shape.contains( 1.0f, 2.0f ) );
    SW_EXPECT_FALSE( shape.contains( 0.0f, -2.0f ) );
    shape._type  = AreaShapeType::Line;
    shape._width = 1.0f;
    SW_EXPECT_TRUE( shape.contains( 0.4f, 3.9f ) );
    SW_EXPECT_FALSE( shape.contains( 0.6f, 2.0f ) );
}

SW_TEST_CASE( AreaIndicatorTest, DrawnPointsAreInsideTheShape )
{
    AreaShape shape{};
    shape._type      = AreaShapeType::Sector;
    shape._radius    = 2.0f;
    shape._halfAngle = Radians::fromDegrees( 60.0f );
    const float2 point = shape.computePoint( 0.25f, 0.5f );
    SW_EXPECT_TRUE( shape.contains( point._x, point._y ) );
}

SW_TEST_CASE( AreaIndicatorTest, BuildKeepsVertexCount )
{
    vector<float3> listPoint( AreaIndicatorComponent::kPointCount, float3{ 0.0f, 0.0f, 0.0f } );
    listPoint.back() = float3{ 1.0f, 0.0f, 1.0f };
    vector<MeshVertex> listVertex;
    AreaIndicatorComponentTestAccess::rebuildVertices( listPoint, 1, listVertex );
    SW_EXPECT_EQUAL( static_cast<size_t>( AreaIndicatorComponent::kRowCount * AreaIndicatorComponent::kVerticesPerRow ), listVertex.size() );
    // 채우지 않은 행은 첫 점에 접는다.
    SW_EXPECT_NEAR( 0.0f, listVertex.back().getPosition()._x, 0.0001f );
}

/** @brief [AreaIndicatorTest] 범위 표시의 바닥은 땅 층이다 — 대상 태그가 없는 캐릭터가 서 있어도 그 몸 위로 올라가지 않는다 */
SW_TEST_CASE( AreaIndicatorTest, GroundSkipsUntaggedCharacters )
{
    GameObjectManager manager;
    const auto        addBox = [&manager]( const utf8* pName, const float3& position, const float3& halfExtents, const utf8* pProfile )
    {
        RigidBodyComponent* pBody = manager.createGameObject( hashed_string( pName ) )->addComponent<RigidBodyComponent>();
        PhysicsShapeDesc3D  box;
        box._type        = PhysicsShapeType3D::Box;
        box._halfExtents = halfExtents;
        pBody->setShape( box );
        pBody->setBodyType( PhysicsBodyType::Static );
        pBody->setLayer( hashed_string( pProfile ) );
        pBody->setLocalPosition( position );
    };
    addBox( "Floor", float3{ 0.0f, -1.0f, 0.0f }, float3{ 10.0f, 0.5f, 10.0f }, "Static" ); // 윗면 y -0.5
    addBox( "Bystander", float3{ 0.0f, 0.5f, 0.0f }, float3{ 0.5f, 1.0f, 0.5f }, "Character" );
    manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );

    GameObject* pObject = manager.createGameObject( hashed_string( "Area" ) );
    (void)pObject->addComponent<SceneComponent>();
    AreaIndicatorComponent* pIndicator = pObject->addComponent<AreaIndicatorComponent>(); // 시작 전이라 띠 메시는 없고 바닥 점만 찾는다
    AreaShape               shape{};
    shape._radius = 2.0f;
    pIndicator->showPreview( manager, shape );
    const vector<float3>& listPoint = test::ReflectedFieldRead::readReference<vector<float3>>( *pIndicator, "_listPoint" );
    SW_REQUIRE_EQUAL( static_cast<size_t>( AreaIndicatorComponent::kPointCount ), listPoint.size() );
    for ( const float3& point : listPoint )
    {
        SW_EXPECT_NEAR( -0.5f, point._y, 0.05f ); // 바닥 + 띄움. 몸 위면 1.5
    }
}

SW_TEST_FILE_END()
