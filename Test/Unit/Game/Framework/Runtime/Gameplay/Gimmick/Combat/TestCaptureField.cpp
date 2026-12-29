#include "pch.h"

#include "Core/Math/VectorMath.h"
#include "Core/String/Name/TagID.h"

#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/CaptureFieldComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/TurretComponent.h"
#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Gimmick/Combat/TurretComponentTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <algorithm>

SW_TEST_FILE_BEGIN( TestCaptureField )

// CaptureFieldTest — 붙잡는 힘장의 궤도 계산(`CaptureSeat`)과 탄 · 강체를 붙잡고 놓는 길. 물리 씬 없이 돈다(nogpu).

using namespace sw;

namespace
{
    /** @struct CaptureSeatTestAccess @brief `CaptureSeat` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CaptureSeatTestAccess
    {
        static constexpr const utf8* kSamplePath = "samplePath";

        static float3 samplePath( const vector<float3>& listPoint, float32 cursor ) { return test::ReflectedMethod<float3( const vector<float3>&, float32 )>::callStatic<CaptureSeat>( kSamplePath, listPoint, cursor ); }
    };

    /** @struct CaptureFieldComponentTestAccess @brief `CaptureFieldComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CaptureFieldComponentTestAccess
    {
        static constexpr const utf8* kHeldCountField = "_heldCount";
        static constexpr const utf8* kCaptureCountField = "_captureCount";
        static constexpr const utf8* kReleaseCountField = "_releaseCount";
        static constexpr const utf8* kOverflowCountField = "_overflowCount";
        static constexpr const utf8* kHitCountField = "_hitCount";
        static constexpr const utf8* kStep = "step";

        static int32 getHeldCount( const CaptureFieldComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kHeldCountField ); }
        static int32 getCaptureCount( const CaptureFieldComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kCaptureCountField ); }
        static int32 getReleaseCount( const CaptureFieldComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kReleaseCountField ); }
        static int32 getOverflowCount( const CaptureFieldComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kOverflowCountField ); }
        static int32 getHitCount( const CaptureFieldComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kHitCountField ); }
        static void  step( CaptureFieldComponent& self, GameObjectManager& manager ) { test::ReflectedMethod<void( GameObjectManager& )>::call( self, kStep, manager ); }
    };

    /** @brief xz 평면의 반지름 1 S 자 궤도 대신 쓰는 네 점 고리입니다. */
    vector<float3> makeRingPath()
    {
        return vector<float3>{ float3{ 1.0f, 0.0f, 0.0f }, float3{ 0.0f, 0.0f, 1.0f }, float3{ -1.0f, 0.0f, 0.0f }, float3{ 0.0f, 0.0f, -1.0f } };
    }

    CaptureFieldComponent* addField( GameObjectManager& manager, const float3& position )
    {
        GameObject* const pObject = manager.createGameObject( hashed_string( "Field" ) );
        pObject->addComponent<SceneComponent>()->setLocalPosition( position );
        CaptureFieldComponent* const pField                              = pObject->addComponent<CaptureFieldComponent>();
        test::ReflectedFieldRead::edit<vector<float3>>( *pField, "_listPathPoint" ) = makeRingPath();
        return pField;
    }

    RigidBodyComponent* addBody( GameObjectManager& manager, const float3& position )
    {
        GameObject* const         pObject = manager.createGameObject( hashed_string( "Crate" ) );
        RigidBodyComponent* const pBody   = pObject->addComponent<RigidBodyComponent>();
        pBody->setLocalPosition( position );
        pBody->setBodyType( PhysicsBodyType::Dynamic );
        pObject->addTag( "Capture.Crate"_tag );
        return pBody;
    }
} // namespace

/** @brief [CaptureFieldTest] 궤도는 점을 지나는 닫힌 곡선이고, 놓는 방향은 방식마다 다르다 */
SW_TEST_CASE( CaptureFieldTest, SeatFollowsPathAndPicksReleaseDirection )
{
    const vector<float3> listPoint = makeRingPath();
    SW_EXPECT_NEAR( 1.0f, CaptureSeatTestAccess::samplePath( listPoint, 0.0f )._x, 1.0e-4f );
    SW_EXPECT_NEAR( 1.0f, CaptureSeatTestAccess::samplePath( listPoint, 1.0f )._z, 1.0e-4f );
    SW_EXPECT_NEAR( 1.0f, CaptureSeatTestAccess::samplePath( listPoint, 4.0f )._x, 1.0e-4f ); // 한 바퀴

    const float3 center{ 0.0f, 0.0f, 10.0f };
    CaptureSeat  seat;
    seat._incomingVelocity = float3{ 0.0f, 0.0f, 6.0f };
    seat.seatAt( listPoint, center, float3{ 3.0f, 0.0f, 10.0f } );
    seat.advance( listPoint, center, 8.0f, 1.0f / 60.0f );
    SW_EXPECT_TRUE( seat._position._x > 2.0f ); // 붙잡힌 자리에서 궤도로 옮겨 가는 중이다
    for ( int32 step = 0; step < 60; ++step )
    {
        seat.advance( listPoint, center, 8.0f, 1.0f / 60.0f );
    }
    SW_EXPECT_TRUE( float3::getDistance( seat._position, center ) < 1.5f );

    const float3 aim{ 1.0f, 0.0f, 0.0f };
    SW_EXPECT_NEAR( -20.0f, seat.computeReleaseVelocity( CaptureReleaseMode::Return, center, aim, 20.0f )._z, 1.0e-3f );
    SW_EXPECT_NEAR( 20.0f, seat.computeReleaseVelocity( CaptureReleaseMode::Aim, center, aim, 20.0f )._x, 1.0e-3f );
    const float3 tangent = seat.computeReleaseVelocity( CaptureReleaseMode::Tangent, center, aim, 20.0f );
    SW_EXPECT_NEAR( seat._velocity._x, tangent._x, 1.0e-4f ); // 곡선의 속도를 그대로 넘긴다
    SW_EXPECT_NEAR( seat._velocity._z, tangent._z, 1.0e-4f );
    const float3 burst = seat.computeReleaseVelocity( CaptureReleaseMode::Burst, center, aim, 20.0f );
    SW_EXPECT_TRUE( burst.dot( seat._position - center ) > 0.0f );
}

/** @brief [CaptureFieldTest] 포탑이 쏜 탄을 붙잡아 쥐고 있다가, 놓으면 되돌아가 힘장의 대상 태그를 맞힌다 */
SW_TEST_CASE( CaptureFieldTest, ShotIsHeldAndThrownBack )
{
    GameObjectManager manager;
    GameObject* const pTurretObject = manager.createGameObject( hashed_string( "Turret" ) );
    (void)pTurretObject->addComponent<SceneComponent>();
    pTurretObject->addTag( "Capture.Shooter"_tag );
    GameObject* const pVictim = manager.createGameObject( hashed_string( "Victim" ) );
    pVictim->addComponent<SceneComponent>()->setLocalPosition( float3{ 0.0f, 0.0f, 10.0f } ); // 포탑 기본 사거리(15 m) 안
    pVictim->addTag( "Player"_tag );
    TurretComponent* const pTurret = pTurretObject->addComponent<TurretComponent>();
    test::ReflectedFieldRead::edit<TagContainer>( *pTurret, "_targetTags" ).addTag( "Player"_tag );
    test::ReflectedFieldRead::write<float32>( *pTurret, "_projectileSpeed", 6.0f );
    CaptureFieldComponent* const pField = addField( manager, float3{ 0.0f, 0.0f, 3.0f } );
    test::ReflectedFieldRead::write<float32>( *pField, "_radius", 1.5f );
    test::ReflectedFieldRead::write<float32>( *pField, "_hitRadius", 1.3f ); // 고리의 x 벗어남(1 m)보다 크고 놓는 자리(2 m 밖)보다 작다
    test::ReflectedFieldRead::edit<TagContainer>( *pField, "_targetTags" ).addTag( "Capture.Shooter"_tag );

    for ( int32 step = 0; step < 29 && CaptureFieldComponentTestAccess::getHeldCount( *pField ) == 0; ++step )
    {
        TurretComponentTestAccess::stepOnce( *pTurret );
        CaptureFieldComponentTestAccess::step( *pField, manager );
    }
    SW_REQUIRE_TRUE( CaptureFieldComponentTestAccess::getHeldCount( *pField ) == 1 );
    SW_EXPECT_EQUAL( 1, CaptureFieldComponentTestAccess::getCaptureCount( *pField ) );
    for ( int32 step = 0; step < 60; ++step )
    {
        CaptureFieldComponentTestAccess::step( *pField, manager );
    }
    SW_EXPECT_EQUAL( 1, CaptureFieldComponentTestAccess::getHeldCount( *pField ) );
    // 왜곡 세기는 쥔 수 비율이다(용량 4 중 1)
    SW_EXPECT_NEAR( 0.06f * 0.25f, test::ReflectedFieldRead::read<float32>( *pField, "_distortionIntensity" ), 1.0e-5f );

    pField->releaseHeld();
    SW_EXPECT_EQUAL( 0, CaptureFieldComponentTestAccess::getHeldCount( *pField ) );
    SW_EXPECT_NEAR( 0.0f, test::ReflectedFieldRead::read<float32>( *pField, "_distortionIntensity" ), 1.0e-5f );
    SW_EXPECT_EQUAL( 1, CaptureFieldComponentTestAccess::getReleaseCount( *pField ) );
    for ( int32 step = 0; step < 60 && CaptureFieldComponentTestAccess::getHitCount( *pField ) == 0; ++step )
    {
        CaptureFieldComponentTestAccess::step( *pField, manager );
    }
    SW_EXPECT_EQUAL( 1, CaptureFieldComponentTestAccess::getHitCount( *pField ) );
}

/** @brief [CaptureFieldTest] 놓은 탄은 편이 바뀌고 유도 대상 · 날아간 거리 · 나이를 새로 시작한다 */
SW_TEST_CASE( CaptureFieldTest, ReleasedShotChangesTeamAndDropsHomingTarget )
{
    GameObjectManager       manager;
    ProjectileCaptureSource source;
    source.setOwner( 2, ProjectileTargetID{} );
    ProjectileState homing{};
    homing._turnRate   = 3.0f;
    homing._target     = ProjectileTargetID{ 5u };
    homing._team       = 1;
    homing._travelled  = 7.0f;
    homing._age        = 1.0f;
    const uint32 heldID = source.getMutableHeld().spawn( homing );

    source.release( manager, heldID, float3{}, float3{ 0.0f, 0.0f, -5.0f } );

    SW_REQUIRE_TRUE( source.getMutableHeld().getProjectiles().empty() );
    SW_REQUIRE_TRUE( source.getMutableReleased().getProjectiles().size() == 1u );
    const ProjectileState& thrown = source.getMutableReleased().getProjectiles()[0];
    SW_EXPECT_EQUAL( 2, thrown._team );
    SW_EXPECT_TRUE( thrown._target._value == ProjectileTargetID{}._value );
    SW_EXPECT_NEAR( 0.0f, thrown._travelled, 1.0e-4f );
    SW_EXPECT_NEAR( 0.0f, thrown._age, 1.0e-4f );
    SW_EXPECT_NEAR( -5.0f, thrown._velocity._z, 1.0e-4f );
}

/** @brief [CaptureFieldTest] 강체는 키네마틱으로 쥐고, 지속이 끝나면 동적으로 되돌려 놓으며, 넘치면 모두 터뜨린다 */
SW_TEST_CASE( CaptureFieldTest, BodiesExpireAndBurstOnOverflow )
{
    GameObjectManager manager;
    CaptureFieldComponent* const pField = addField( manager, float3{} );
    test::ReflectedFieldRead::edit<TagContainer>( *pField, "_bodyTags" ).addTag( "Capture.Crate"_tag );
    test::ReflectedFieldRead::write<Duration>( *pField, "_holdDuration", Duration::fromMilliseconds( 500 ) );
    RigidBodyComponent* const pCrate = addBody( manager, float3{ 2.0f, 0.0f, 0.0f } );

    CaptureFieldComponentTestAccess::step( *pField, manager );
    SW_EXPECT_EQUAL( 1, CaptureFieldComponentTestAccess::getHeldCount( *pField ) );
    SW_EXPECT_TRUE( pCrate->getBodyType() == PhysicsBodyType::Kinematic );
    // 시전자가 움직이면 궤도가 따라간다
    const float3 moved{ 0.0f, 0.0f, -6.0f };
    pField->getOwner().getComponent<SceneComponent>()->setLocalPosition( moved );
    for ( int32 step = 0; step < 20; ++step )
    {
        CaptureFieldComponentTestAccess::step( *pField, manager );
    }
    SW_EXPECT_TRUE( float3::getDistance( pCrate->getWorldPosition(), moved ) < 1.5f );
    for ( int32 step = 0; step < 20; ++step )
    {
        CaptureFieldComponentTestAccess::step( *pField, manager );
    }
    SW_EXPECT_EQUAL( 0, CaptureFieldComponentTestAccess::getHeldCount( *pField ) );
    SW_EXPECT_TRUE( pCrate->getBodyType() == PhysicsBodyType::Dynamic );

    CaptureFieldComponent* const pSmall = addField( manager, float3{ 0.0f, 0.0f, 50.0f } );
    test::ReflectedFieldRead::edit<TagContainer>( *pSmall, "_bodyTags" ).addTag( "Capture.Crate"_tag );
    test::ReflectedFieldRead::write<int32>( *pSmall, "_capacity", 1 );
    test::ReflectedFieldRead::write<bool>( *pSmall, "_bBurstOnOverflow", true );
    RigidBodyComponent* const pFirst  = addBody( manager, float3{ 2.0f, 0.0f, 50.0f } );
    RigidBodyComponent* const pSecond = addBody( manager, float3{ -2.0f, 0.0f, 50.0f } );

    CaptureFieldComponentTestAccess::step( *pSmall, manager );
    SW_EXPECT_EQUAL( 1, CaptureFieldComponentTestAccess::getOverflowCount( *pSmall ) );
    SW_EXPECT_EQUAL( 0, CaptureFieldComponentTestAccess::getHeldCount( *pSmall ) );
    SW_EXPECT_EQUAL( 2, CaptureFieldComponentTestAccess::getReleaseCount( *pSmall ) );
    SW_EXPECT_TRUE( pFirst->getBodyType() == PhysicsBodyType::Dynamic );
    SW_EXPECT_TRUE( pSecond->getBodyType() == PhysicsBodyType::Dynamic );
}

/** @brief [CaptureFieldTest] 쥔 강체의 오브젝트 id 는 상태를 뜰 때 id 기록에 든다 — 빠지면 그 대상이 파일 id 를 받지 못해 다른 실행에서 옛 id 를 읽는다 */
SW_TEST_CASE( CaptureFieldTest, HeldBodyIDIsRecordedOnCapture )
{
    GameObjectManager            manager;
    CaptureFieldComponent* const pField = addField( manager, float3{} );
    test::ReflectedFieldRead::edit<TagContainer>( *pField, "_bodyTags" ).addTag( "Capture.Crate"_tag );
    RigidBodyComponent* const pCrate = addBody( manager, float3{ 2.0f, 0.0f, 0.0f } );
    CaptureFieldComponentTestAccess::step( *pField, manager );
    SW_REQUIRE_TRUE( CaptureFieldComponentTestAccess::getHeldCount( *pField ) == 1 );

    vector<uint8>  bytes;
    vector<uint64> listRecorded;
    SW_REQUIRE_TRUE( ComponentStateCodec::captureObject( pField->getOwner(), bytes, &listRecorded ) );
    // 몸 기록의 id 와 쥔 자리의 열쇠, 두 번이다
    SW_EXPECT_EQUAL( 2, ContainerUtil::countIf( listRecorded, [pCrate]( const uint64 objectID )
                        { return objectID == pCrate->getOwner().getObjectID(); } ) );
}

SW_TEST_CASE( CaptureFieldTest, HomingShotPicksTheTargetAheadOfIt )
{
    GameObjectManager              manager;
    const ScenePhysicsRaycastQuery sceneQuery{ manager };
    const vector<TurretShotTarget> listTarget{
        TurretShotTarget{ float3{ 0.0f, 0.0f, -10.0f }, 1 },
        TurretShotTarget{ float3{ 1.0f, 0.0f, 10.0f }, 2 }
    };
    const TurretShotWorld world{ listTarget, 0.5f, sceneQuery, 0 };
    ProjectileState       shot;
    shot._velocity   = float3{ 0.0f, 0.0f, 5.0f };
    shot._bReflected = SW_TRUE;
    float3 point{};
    SW_REQUIRE_TRUE( world.tryGetTargetPoint( shot, point ) );
    SW_EXPECT_NEAR( point._z, 10.0f, 1e-4f );
}

SW_TEST_FILE_END()
