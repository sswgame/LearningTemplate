// WeatherShelterTest — 실내 차폐: 지붕 바디 아래는 막히고 트인 자리는 열리며, 처마 끝은 그 사이 값이다. 디바이스 없음(nogpu).
#include "pch.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/World/Environment/WeatherShelter.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestWeatherShelter )

using namespace sw;

/** @brief [WeatherShelterTest] 지붕(10 × 10 m, 높이 3 m) 가운데는 다 막히고, 먼 자리는 다 열리며, 처마 밑은 옆 하늘이 조금 열린다. 무시할 오브젝트의 바디는 지붕이 아니다 */
SW_TEST_CASE( WeatherShelterTest, RoofClosesTheSky )
{
    GameObjectManager manager;
    GameObject*       pRoof = manager.createGameObject( hashed_string( "Roof" ) );
    SW_REQUIRE_NOT_NULL( pRoof );
    RigidBodyComponent* pBody = pRoof->addComponent<RigidBodyComponent>();
    SW_REQUIRE_NOT_NULL( pBody );
    PhysicsShapeDesc3D box;
    box._type        = PhysicsShapeType3D::Box;
    box._halfExtents = float3{ 5.0f, 0.1f, 5.0f };
    pBody->setShape( box );
    pBody->setBodyType( PhysicsBodyType::Static );
    pBody->setLocalPosition( float3{ 0.0f, 3.0f, 0.0f } );
    manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } ); // 바디는 첫 물리 프레임에 생긴다
    const float3 inside{ 0.0f, 1.0f, 0.0f };
    const float3 outside{ 30.0f, 1.0f, 0.0f };
    const float3 edge{ 4.5f, 1.0f, 0.0f };
    SW_EXPECT_TRUE( WeatherShelter::isSheltered( manager, inside, WeatherShelter::kShelterDistance, 0 ) );
    SW_EXPECT_FALSE( WeatherShelter::isSheltered( manager, outside, WeatherShelter::kShelterDistance, 0 ) );
    SW_EXPECT_FALSE( WeatherShelter::isSheltered( manager, inside, WeatherShelter::kShelterDistance, pRoof->getObjectID() ) );
    SW_EXPECT_NEAR( 0.0f, WeatherShelter::computeSkyOpenness( manager, inside, WeatherShelter::kShelterDistance ), 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, WeatherShelter::computeSkyOpenness( manager, outside, WeatherShelter::kShelterDistance ), 1.0e-6f );
    const float32 edgeOpenness = WeatherShelter::computeSkyOpenness( manager, edge, WeatherShelter::kShelterDistance );
    SW_EXPECT_TRUE( 0.0f < edgeOpenness && edgeOpenness < 1.0f );
}

/** @brief [WeatherShelterTest] 머리 위의 캐릭터 · 래그돌 · 파편 몸은 지붕이 아니다. 결함이면 위층의 남 · 날아가는 잔해 밑에서 비가 그치고 그늘이 진다 */
SW_TEST_CASE( WeatherShelterTest, BodiesOverheadAreNotARoof )
{
    GameObjectManager manager;
    float32           x = 0.0f;
    for ( const utf8* pProfile : { "Character", "Ragdoll", "Debris", "Static" } )
    {
        RigidBodyComponent* pBody = manager.createGameObject( hashed_string( pProfile ) )->addComponent<RigidBodyComponent>();
        PhysicsShapeDesc3D  box;
        box._type        = PhysicsShapeType3D::Box;
        box._halfExtents = float3{ 1.0f, 0.5f, 1.0f };
        pBody->setShape( box );
        pBody->setBodyType( PhysicsBodyType::Static );
        pBody->setLayer( hashed_string( pProfile ) );
        pBody->setLocalPosition( float3{ x, 3.0f, 0.0f } );
        x += 100.0f;
    }
    manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    for ( const float32 bodyX : { 0.0f, 100.0f, 200.0f } )
    {
        const float3 below{ bodyX, 1.0f, 0.0f };
        SW_EXPECT_FALSE( WeatherShelter::isSheltered( manager, below, WeatherShelter::kShelterDistance, 0 ) );
        SW_EXPECT_NEAR( 1.0f, WeatherShelter::computeSkyOpenness( manager, below, WeatherShelter::kShelterDistance ), 1.0e-6f );
    }
    SW_EXPECT_TRUE( WeatherShelter::isSheltered( manager, float3{ 300.0f, 1.0f, 0.0f }, WeatherShelter::kShelterDistance, 0 ) ); // 같은 자리의 세상 몸은 지붕이다
}

SW_TEST_FILE_END()
