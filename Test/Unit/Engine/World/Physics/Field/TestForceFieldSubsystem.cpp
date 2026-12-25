/** @file TestForceFieldSubsystem.cpp @brief 힘장 원천 목록(`ForceFieldSubsystem`) — 방사형 충격 · 지역 필드 · 바람을 모으는 규칙입니다. */
#include "pch.h"

#include "Core/Container/vector.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Field/ForceFieldSubsystem.h"
#include "Engine/World/Physics/PhysicsFieldSample.h"
#include "Engine/World/Physics/Wind/WindComponent.h"

#include "Framework/TestCaseRegistration.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestForceFieldSubsystem )

using namespace sw;

/** @brief [ForceFieldTest] 방사형 충격은 바깥으로 밀고 시간이 다하면 사라진다. 바디에는 충격과 `_bodyPush` 가 켜진 바람만 간다 */
SW_TEST_CASE( ForceFieldTest, ImpulseExpiresAndBodyWindIsOptIn )
{
    GameObjectManager    manager;
    ForceFieldSubsystem& forceField = manager.getSubsystem<ForceFieldSubsystem>();
    forceField.addRadialImpulse( float3{}, 4.0f, 8.0f );
    forceField.addRadialImpulse( float3{}, 0.0f, 8.0f ); // 반지름 0 은 아무것도 하지 않는다
    SW_EXPECT_EQUAL( 1u, forceField.getImpulseCount() );
    // 게시한 프레임의 물리 걸음은 읽지 않는다(몫은 다음 update 가 준다)
    SW_EXPECT_EQUAL( 0.0f, forceField.computeBodySample( float3{ 1.0f, 0.0f, 0.0f } )._acceleration.getLength() );
    forceField.update( GameSeconds{ 1.0f / 60.0f } );

    const PhysicsFieldSample inside = forceField.computeBodySample( float3{ 1.0f, 0.0f, 0.0f } );
    SW_EXPECT_TRUE( inside._acceleration._x > 0.0f );
    SW_EXPECT_EQUAL( 0.0f, forceField.computeBodySample( float3{ 9.0f, 0.0f, 0.0f } )._acceleration.getLength() );

    // 천이 읽는 공기 속도 — 중심에서 1 m(깊이 0.75)는 충격 속도 8 의 0.75 배다.
    SW_EXPECT_NEAR( 6.0f, forceField.computeAirVelocity( float3{ 1.0f, 0.0f, 0.0f }, float3{} )._x, 1.0e-4f );

    forceField.update( GameSeconds{ ForceFieldSubsystem::kImpulseDuration.toSecondsFloat32() } );
    forceField.update( GameSeconds{ ForceFieldSubsystem::kImpulseDuration.toSecondsFloat32() } );
    SW_EXPECT_EQUAL( 0u, forceField.getImpulseCount() );

    GameObject* const    pWindObject = manager.createGameObject( hashed_string( "Wind" ) );
    WindComponent* const pWind       = pWindObject->addComponent<WindComponent>();
    SW_REQUIRE_TRUE( pWind != nullptr );
    forceField.update( GameSeconds{ 0.1f } );
    SW_EXPECT_TRUE( forceField.computeWindVelocity( float3{} ).getLength() > 0.0f );
    SW_EXPECT_EQUAL( 0.0f, forceField.computeBodySample( float3{} )._acceleration.getLength() ); // _bodyPush 0

    test::ReflectedFieldRead::edit<WindSettings>( *pWind, "_settings" )._bodyPush = 0.5f;
    forceField.update( GameSeconds{ 0.1f } );
    SW_EXPECT_TRUE( forceField.computeBodySample( float3{} )._acceleration.getLength() > 0.0f );
    pWind->setBodyPushScale( 0.0f ); // 날씨 배율(`WeatherSceneTarget::WindBodyPush`)
    forceField.update( GameSeconds{ 0.1f } );
    SW_EXPECT_EQUAL( 0.0f, forceField.computeBodySample( float3{} )._acceleration.getLength() );
}

/** @brief [ForceFieldTest] 충격이 바디에 주는 속도 변화(가속 × 프레임 길이의 합)는 프레임 길이와 무관하다 */
SW_TEST_CASE( ForceFieldTest, ImpulseVelocityDoesNotDependOnFrameLength )
{
    for ( const float32 frameSeconds : { 1.0f / 60.0f, 1.0f / 24.0f, 0.2f } )
    {
        GameObjectManager    manager;
        ForceFieldSubsystem& forceField = manager.getSubsystem<ForceFieldSubsystem>();
        forceField.addRadialImpulse( float3{}, 4.0f, 8.0f );
        float32 speed = 0.0f;
        for ( int32 frame = 0; frame < 30; ++frame )
        {
            forceField.update( GameSeconds{ frameSeconds } );
            speed += forceField.computeBodySample( float3{ 1.0f, 0.0f, 0.0f } )._acceleration._x * frameSeconds;
        }
        SW_EXPECT_NEAR( 6.0f, speed, 1.0e-3f );
    }
}

/** @brief [ForceFieldTest] 그림 전용 충격은 천 · 이펙트만 읽고 바디는 밀지 않는다 */
SW_TEST_CASE( ForceFieldTest, EffectOnlyImpulseSkipsBodies )
{
    GameObjectManager    manager;
    ForceFieldSubsystem& forceField = manager.getSubsystem<ForceFieldSubsystem>();
    forceField.addRadialImpulse( float3{}, 4.0f, 8.0f, false );
    forceField.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 0.0f, forceField.computeBodySample( float3{ 1.0f, 0.0f, 0.0f } )._acceleration.getLength() );
    SW_EXPECT_NEAR( 6.0f, forceField.computeAirVelocity( float3{ 1.0f, 0.0f, 0.0f }, float3{} )._x, 1.0e-4f );
}

/** @brief [ForceFieldTest] 음수 속도의 충격은 중심으로 당긴다 */
SW_TEST_CASE( ForceFieldTest, NegativeSpeedPullsInward )
{
    GameObjectManager    manager;
    ForceFieldSubsystem& forceField = manager.getSubsystem<ForceFieldSubsystem>();
    forceField.addRadialImpulse( float3{}, 4.0f, -8.0f );
    forceField.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( forceField.computeBodySample( float3{ 1.0f, 0.0f, 0.0f } )._acceleration._x < 0.0f );
    SW_EXPECT_NEAR( -6.0f, forceField.computeAirVelocity( float3{ 1.0f, 0.0f, 0.0f }, float3{} )._x, 1.0e-4f );
}

/** @brief [ForceFieldTest] 중력 배율은 덮은 지역 필드에서만 읽고, 상한을 넘을 때 높이도 재서 고른다 */
SW_TEST_CASE( ForceFieldTest, GravityScaleIsReadInsideAndTallColumnIsKept )
{
    GameObjectManager    manager;
    ForceFieldSubsystem& forceField = manager.getSubsystem<ForceFieldSubsystem>();

    shadermath::VFXForceField column{};
    column._shape        = SW_VFX_FIELD_SHAPE_CYLINDER;
    column._halfExtents  = float3{ 1.0f, 20.0f, 1.0f };
    column._gravityScale = 0.0f;
    forceField.publishFieldList( 1u, vector<shadermath::VFXForceField>{ column } );
    SW_EXPECT_EQUAL( 1.0f, forceField.computeGravityScale( float3{ 0.0f, 15.0f, 0.0f } ) ); // 게시한 프레임의 읽기는 틱 순서와 무관하게 옛 목록이다
    forceField.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 0.0f, forceField.computeGravityScale( float3{ 0.0f, 15.0f, 0.0f } ) );
    SW_EXPECT_EQUAL( 1.0f, forceField.computeGravityScale( float3{ 3.0f, 0.0f, 0.0f } ) );

    // 기둥 꼭대기 근처 — 옆 12 m 의 작은 상자 여럿보다 덮고 있는 기둥이 가깝다
    shadermath::VFXForceField box{};
    box._center      = float3{ 12.0f, 15.0f, 0.0f };
    box._halfExtents = float3{ 1.0f, 1.0f, 1.0f };
    forceField.publishFieldList( 2u, vector<shadermath::VFXForceField>( SW_VFX_MAX_FORCE_FIELD, box ) );
    forceField.update( GameSeconds{ 1.0f / 60.0f } );
    vector<shadermath::VFXForceField> listCollected;
    forceField.collectFieldList( float3{ 0.0f, 15.0f, 0.0f }, listCollected );
    SW_REQUIRE_TRUE( listCollected.size() == SW_VFX_MAX_FORCE_FIELD );
    SW_EXPECT_EQUAL( 20.0f, listCollected[0]._halfExtents._y );
}

/** @brief [ForceFieldTest] 게시자마다 필드를 바꿔 싣고, 상한을 넘으면 가까운 것부터 담는다 */
SW_TEST_CASE( ForceFieldTest, PublishReplacesAndKeepsTheNearest )
{
    GameObjectManager    manager;
    ForceFieldSubsystem& forceField = manager.getSubsystem<ForceFieldSubsystem>();
    vector<shadermath::VFXForceField> listField( SW_VFX_MAX_FORCE_FIELD + 2u );
    for ( size_t index = 0; index < listField.size(); ++index )
    {
        // 먼 것부터 게시한다 — 고르기가 순서를 뒤집어야 한다
        listField[index]._center      = float3{ static_cast<float32>( listField.size() - 1u - index ) * 10.0f, 0.0f, 0.0f };
        listField[index]._halfExtents = float3{ 1.0f, 1.0f, 1.0f };
    }
    forceField.publishFieldList( 1u, listField );
    forceField.publishFieldList( 1u, listField );
    SW_EXPECT_EQUAL( static_cast<uint32>( listField.size() ), forceField.getFieldCount() );
    forceField.update( GameSeconds{ 1.0f / 60.0f } );

    vector<shadermath::VFXForceField> listCollected;
    forceField.collectFieldList( float3{}, listCollected );
    SW_REQUIRE_TRUE( listCollected.size() == SW_VFX_MAX_FORCE_FIELD );
    for ( size_t index = 0; index < listCollected.size(); ++index )
    {
        SW_EXPECT_EQUAL( static_cast<float32>( index ) * 10.0f, listCollected[index]._center._x );
    }
    forceField.removeFieldList( 1u );
    SW_EXPECT_EQUAL( 0u, forceField.getFieldCount() );
    SW_EXPECT_TRUE( forceField.hasSource() );
    forceField.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_FALSE( forceField.hasSource() );
}

SW_TEST_FILE_END()
