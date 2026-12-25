#include "pch.h"

#include "Core/Serialization/ByteOrderCodec.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/World/Destruction/Fracture/FractureComponent.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

#include "Framework/TestCaseRegistration.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateIOTestUtil.h"
#include "Unit/Engine/World/Physics/Component/PhysicsTestBodies.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestFractureComponent )

// FractureComponentTest — 파괴 컴포넌트의 질의는 엔진(씬 · 물리) 없이 정해진다.

/**
 * @brief [FractureComponentTest] 무효 바디 · 모르는 바디의 그룹은 그룹 번호 0 이 아니라 비어 있다
 */
SW_TEST_CASE( FractureComponentTest, UnknownBodyHasNoGroup )
{
    sw::GameObject componentOwner;
    const sw::FractureComponent component{ componentOwner };
    SW_EXPECT_FALSE( component.findGroupOfBody( sw::PhysicsBodyHandle{} ).has_value() );
    SW_EXPECT_FALSE( component.findGroupOfBody( sw::PhysicsBodyHandle::fromPacked( ( uint64( 1 ) << 32 ) | 7u ) ).has_value() );
}

/**
 * @brief [FractureComponentTest] 맞은 그룹이 없거나 앵커 그룹이면 사건 자세는 그룹 번호 0 이 아니라 비어 있고, 떨어진 그룹이면 그 번호와 자세가 담긴다
 */
SW_TEST_CASE( FractureComponentTest, EventGroupPoseIsEmptyWithoutFallenGroup )
{
    SW_EXPECT_FALSE( sw::FractureBaseComponent::makeEventGroupPose( nullptr, sw::WorldOrigin{} ).has_value() );
    sw::FractureGroupState runtime;
    runtime._groupID   = 4;
    runtime._position  = sw::float3{ 1.0f, 2.0f, 3.0f };
    runtime._bAnchored = SW_TRUE;
    SW_EXPECT_FALSE( sw::FractureBaseComponent::makeEventGroupPose( &runtime, sw::WorldOrigin{} ).has_value() );
    runtime._bAnchored                             = SW_FALSE;
    const sw::optional<sw::FractureGroupPose> pose = sw::FractureBaseComponent::makeEventGroupPose( &runtime, sw::WorldOrigin{
                                                                                                                  sw::double3{ 100.0, 0.0, 0.0 }
    } );
    SW_REQUIRE_TRUE( pose.has_value() );
    SW_EXPECT_EQUAL( pose->_groupID, 4u );
    SW_EXPECT_EQUAL( pose->_position._x, 101.0f ); // 보내는 자리는 절대다
    SW_EXPECT_EQUAL( pose->_position._y, 2.0f );
}

/**
 * @brief [FractureComponentTest] 되돌린 부서진 상태는 시작하는 물리 프레임까지 보관되고 그 동안은 그 바이트가 곧 상태다. 맞은 적 없는 것은 보관할 것이 없다
 */
SW_TEST_CASE( FractureComponentTest, RestoredStateWaitsForTheFirstPhysicsFrame )
{
    sw::GameObject intactOwner;
    const sw::FractureComponent intact{ intactOwner };
    sw::vector<uint8>           bytes       = sw::StateIOTestUtil::computeStateBytes( intact );
    const sw::vector<uint8>     intactBytes = bytes;
    sw::GameObject restoredOwner;
    sw::FractureComponent   restored{ restoredOwner };
    sw::ComponentStateCodec::restoreComponent( restored, std::move( bytes ) );
    SW_EXPECT_FALSE( restored.hasPendingDamage() );
    SW_EXPECT_TRUE( sw::StateIOTestUtil::computeStateBytes( restored ) == intactBytes );

    sw::Archive broken;
    broken.writeFormatHeader( sw::StateFormatDesc{ "FRST" } );
    broken << sw::vector<uint8>{ 1, 2, 3 };
    sw::vector<uint8> snapshot;
    broken.writeData( snapshot );
    const sw::vector<uint8> expected = snapshot;
    sw::ComponentStateCodec::restoreComponent( restored, std::move( snapshot ) );
    SW_EXPECT_TRUE( restored.hasPendingDamage() );
    SW_EXPECT_TRUE( sw::StateIOTestUtil::computeStateBytes( restored ) == expected );
}

/**
 * @brief [FractureComponentTest] 잠들어 바디를 뺀 덩어리는 컴파운드 셰이프도 놓고, 조각 자세는 그 그룹의 자세와 맞는다
 * @details 2 m 벽을 0.1 배로 두어 남은 덩어리의 부피가 `keepCollisionVolume` 보다 작다. 모서리만 깨면 나머지 잎이 한 덩어리(컴파운드)로 남는다.
 */
SW_TEST_CASE( FractureComponentTest, RestingDebrisReleasesItsShapeWithItsBody )
{
    using namespace sw;
    GameObjectManager manager;
    SW_REQUIRE_NOT_NULL( test::PhysicsTestBodies::addBox2D( *manager.createGameObject( hashed_string( "Floor" ) ), float3{ 0.0f, -0.5f, 0.0f }, float2{ 10.0f, 0.5f },
                                                            PhysicsBodyType::Static, false ) );
    const TypeInfo* pType = engine::getSubsystem<TypeRegistry>().findType( hashed_string( "sw::Fracture2DComponent" ) );
    SW_REQUIRE_NOT_NULL( pType );
    GameObject* pWall = manager.createGameObject( hashed_string( "Wall" ) );
    SW_REQUIRE_NOT_NULL( pType->_addComponent( pWall ) );
    FractureBaseComponent* pFracture = pWall->getComponent<FractureBaseComponent>();
    SW_REQUIRE_NOT_NULL( pFracture );
    pFracture->setProfilePath( "engine/destruction/default.destruction.xml" );
    pFracture->setLocalScale( float3{ 0.1f, 0.1f, 0.1f } );

    manager.beginPlay();
    test::PhysicsTestBodies::runFrames( manager, 2 );
    pFracture->applyRadialDamageAtWorld( float3{ 0.1f, 0.2f, 0.0f }, 0.06f, 100000.0f, 0.0f );
    bool bSawCompound = false;
    for ( uint32 frame = 0; frame < 300; ++frame )
    {
        test::PhysicsTestBodies::runFrames( manager, 1 );
        for ( const FractureGroupState& runtime : test::ReflectedFieldRead::readReference<vector<FractureGroupState>>( *pFracture, "_listRuntime" ) )
        {
            bSawCompound = bSawCompound || runtime._shape.isValid();
            SW_EXPECT_TRUE( runtime._body.isValid() || runtime._shape.isValid() == false );
        }
    }
    SW_EXPECT_TRUE( pFracture->isFractured() );
    SW_EXPECT_TRUE( bSawCompound );
    SW_EXPECT_EQUAL( pFracture->getDynamicBodyCount(), 0u );
}

SW_TEST_FILE_END()
