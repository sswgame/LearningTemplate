/** @file TestForceFieldSubsystem.cpp @brief 힘장 원천 목록(`ForceFieldSubsystem`) — 방사형 충격 · 지역 필드 · 바람을 모으는 규칙입니다. */
#include "pch.h"

#include "Core/Concurrency/scoped_lock.h"
#include "Core/Container/span.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Subsystem/SubsystemSimulationRestoreContext.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Field/ForceFieldSubsystem.h"
#include "Engine/World/Physics/PhysicsFieldSample.h"
#include "Engine/World/Physics/Field/WindComponent.h"

#include "Framework/TestCaseRegistration.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestForceFieldSubsystem )

using namespace sw;

namespace
{
    /** @struct ForceFieldSubsystemTestAccess @brief `ForceFieldSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ForceFieldSubsystemTestAccess
    {
        static constexpr const utf8* kLockField = "_lock";
        static constexpr const utf8* kMapPublishedField = "_mapPublished";
        static constexpr const utf8* kListImpulseField = "_listImpulse";
        static constexpr const utf8* kListPendingImpulseField = "_listPendingImpulse";

        static uint32 getFieldCount( const ForceFieldSubsystem& self )
        {
            scoped_lock<spin_lock> lock{ const_cast<spin_lock&>( test::ReflectedFieldRead::readReference<spin_lock>( self, kLockField ) ) };
            size_t               count = 0;
            for ( const auto& [ownerID, ownerForces] : test::ReflectedFieldRead::readReference<map<uint64, vector<shadermath::VFXForceField>>>( self, kMapPublishedField ) )
            {
                count += ownerForces.size();
            }
            return static_cast<uint32>( count );
        }

        static uint32 getImpulseCount( const ForceFieldSubsystem& self )
        {
            scoped_lock<spin_lock> lock{ const_cast<spin_lock&>( test::ReflectedFieldRead::readReference<spin_lock>( self, kLockField ) ) };
            return static_cast<uint32>( test::ReflectedFieldRead::readReference<vector<ForceFieldSubsystem::Impulse>>( self, kListImpulseField ).size() + test::ReflectedFieldRead::readReference<vector<ForceFieldSubsystem::Impulse>>( self, kListPendingImpulseField ).size() );
        }
    };
} // namespace

/** @brief [ForceFieldTest] 방사형 충격은 바깥으로 밀고 시간이 다하면 사라진다. 바디에는 충격과 `_bodyPush` 가 켜진 바람만 간다 */
SW_TEST_CASE( ForceFieldTest, ImpulseExpiresAndBodyWindIsOptIn )
{
    GameObjectManager    manager;
    ForceFieldSubsystem& forceField = manager.getSubsystem<ForceFieldSubsystem>();
    forceField.addRadialImpulse( float3{}, 4.0f, 8.0f );
    forceField.addRadialImpulse( float3{}, 0.0f, 8.0f ); // 반지름 0 은 아무것도 하지 않는다
    SW_EXPECT_EQUAL( 1u, ForceFieldSubsystemTestAccess::getImpulseCount( forceField ) );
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
    SW_EXPECT_EQUAL( 0u, ForceFieldSubsystemTestAccess::getImpulseCount( forceField ) );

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
    vector<shadermath::VFXForceField> listForce( SW_VFX_MAX_FORCE_FIELD + 2u );
    for ( size_t index = 0; index < listForce.size(); ++index )
    {
        // 먼 것부터 게시한다 — 고르기가 순서를 뒤집어야 한다
        listForce[index]._center      = float3{ static_cast<float32>( listForce.size() - 1u - index ) * 10.0f, 0.0f, 0.0f };
        listForce[index]._halfExtents = float3{ 1.0f, 1.0f, 1.0f };
    }
    forceField.publishFieldList( 1u, vector<shadermath::VFXForceField>( listForce ) );
    forceField.publishFieldList( 1u, vector<shadermath::VFXForceField>( listForce ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( listForce.size() ), ForceFieldSubsystemTestAccess::getFieldCount( forceField ) );
    forceField.update( GameSeconds{ 1.0f / 60.0f } );

    vector<shadermath::VFXForceField> listCollected;
    forceField.collectFieldList( float3{}, listCollected );
    SW_REQUIRE_TRUE( listCollected.size() == SW_VFX_MAX_FORCE_FIELD );
    for ( size_t index = 0; index < listCollected.size(); ++index )
    {
        SW_EXPECT_EQUAL( static_cast<float32>( index ) * 10.0f, listCollected[index]._center._x );
    }
    forceField.removeFieldList( 1u );
    SW_EXPECT_EQUAL( 0u, ForceFieldSubsystemTestAccess::getFieldCount( forceField ) );
    SW_EXPECT_TRUE( forceField.hasSource() );
    forceField.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_FALSE( forceField.hasSource() );
}

/**
 * @brief [ForceFieldTest] 키를 새 씬에 복원하면 다음 틱의 바람 · 충격 · 중력 배율이 원래 실행과 같다
 * @details 결함: 돌풍 위상 시계가 키에 없어 되감은 뒤 돛 · 바디의 바람이 다른 위상에서 이어졌다. 실은 지역 필드는 게시자가 없어 한 프레임만 읽히고, 다시 게시되지 않으면 사라진다.
 */
SW_TEST_CASE( ForceFieldTest, RestoredKeyContinuesTheSameForces )
{
    const GameSeconds frameSeconds{ 1.0f / 60.0f };
    const float3      position{ 1.0f, 0.0f, 0.0f };
    const auto        addWind = []( GameObjectManager& manager )
    {
        WindComponent* const pWind = manager.createGameObject( hashed_string( "Wind" ) )->addComponent<WindComponent>();
        test::ReflectedFieldRead::edit<WindSettings>( *pWind, "_settings" )._bodyPush = 0.5f;
    };
    GameObjectManager    recordedManager;
    ForceFieldSubsystem& recorded = recordedManager.getSubsystem<ForceFieldSubsystem>();
    addWind( recordedManager );
    recorded.update( GameSeconds{ 1.0f } ); // 돌풍의 꼭대기(0.25 Hz)
    recorded.addRadialImpulse( float3{}, 4.0f, 8.0f );
    recorded.update( frameSeconds );
    recorded.addRadialImpulse( float3{}, 4.0f, 2.0f ); // 키를 찍을 때 아직 `update` 를 기다린다
    shadermath::VFXForceField column{};
    column._shape        = SW_VFX_FIELD_SHAPE_CYLINDER;
    column._halfExtents  = float3{ 2.0f, 2.0f, 2.0f };
    column._gravityScale = 0.25f;
    recorded.publishFieldList( 1u, vector<shadermath::VFXForceField>{ column } );
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( recorded.writeSimulationState( bytes ) );

    GameObjectManager    restoredManager;
    ForceFieldSubsystem& restored = restoredManager.getSubsystem<ForceFieldSubsystem>();
    addWind( restoredManager );
    restored.update( frameSeconds );
    SW_EXPECT_TRUE( ( restored.computeWindVelocity( position ) - recorded.computeWindVelocity( position ) ).getLength() > 0.01f );
    const unordered_map<uint64, uint64> mapObjectID;
    SW_REQUIRE_TRUE( restored.restoreSimulationState( span<const uint8>{ bytes.data(), bytes.size() }, SubsystemSimulationRestoreContext{ mapObjectID } ) );
    vector<uint8> restoredBytes;
    SW_REQUIRE_TRUE( restored.writeSimulationState( restoredBytes ) );
    SW_EXPECT_TRUE( bytes == restoredBytes );

    recorded.update( frameSeconds );
    restored.update( frameSeconds );
    SW_EXPECT_TRUE( restored.computeWindVelocity( position ) == recorded.computeWindVelocity( position ) );
    SW_EXPECT_TRUE( restored.computeBodySample( position )._acceleration == recorded.computeBodySample( position )._acceleration );
    SW_EXPECT_TRUE( recorded.computeGravityScale( position ) < 1.0f );
    SW_EXPECT_EQUAL( recorded.computeGravityScale( position ), restored.computeGravityScale( position ) );
    SW_EXPECT_EQUAL( ForceFieldSubsystemTestAccess::getImpulseCount( recorded ), ForceFieldSubsystemTestAccess::getImpulseCount( restored ) );

    restored.update( frameSeconds ); // 아무도 다시 게시하지 않았다
    SW_EXPECT_EQUAL( 1.0f, restored.computeGravityScale( position ) );

    // 잘린 바이트는 거절하고 상태를 바꾸지 않는다.
    const float3 before = restored.computeWindVelocity( position );
    SW_EXPECT_LOG( "ForceFieldSubsystem.SimulationStateUnread" );
    SW_EXPECT_FALSE( restored.restoreSimulationState( span<const uint8>{ bytes.data(), bytes.size() - 1u }, SubsystemSimulationRestoreContext{ mapObjectID } ) );
    SW_EXPECT_TRUE( before == restored.computeWindVelocity( position ) );
}

SW_TEST_FILE_END()
