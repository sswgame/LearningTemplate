#include "pch.h"

#include "Core/String/Name/TagID.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/World/Environment/Fog/SmokeCloudComponent.h"
#include "Engine/World/Environment/Fog/SmokeCloudSubsystem.h"
#include "Engine/World/Link/SceneLinkSubsystem.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SubLevelMemberComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Collision/PhysicsCastHit.h"

#include "Game/Framework/Runtime/Character/Combat/Projectile/ResolvedShot.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/TurretComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/CombatAttributeTestUtil.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Gimmick/Combat/TurretComponentTestAccess.h"

SW_TEST_FILE_BEGIN( TestTurret )

// TurretTest — 포탑이 탄도 계산(`Ballistics`)을 묶어 쓰는 길(`TurretComponent::tryComputeAim`)과 쏜 탄의 세계 질의. 물리 씬 없이 설정된 중력만 읽는다(nogpu).
// 탄도 계산 자체는 Character 층의 `BallisticsTest` 가 본다 — 포탑(Gameplay 층)은 아래층 테스트가 include 하지 못한다(Config/Build/Layers/GameFrameworkLayers.toml).

using namespace sw;

namespace
{
    /** @brief z = `_wallZ` 의 벽 하나입니다. `_bWall` 이 거짓이면 아무것도 막지 않습니다(쏜 뒤에 벽이 생기는 것을 흉내 낸다). */
    class WallRaycastQuery final : public IRaycastQuery
    {
    public:
        uint64  _wallID;
        float32 _wallZ;
        uint8   _bWall : 1;

        WallRaycastQuery()
            : _wallID{ 99 }
            , _wallZ{ 10.0f }
            , _bWall{ SW_FALSE }
        {
        }

        bool raycast( const float3& from, const float3& to, PhysicsLayerMask /*layerMask*/, uint64 /*ignoreObjectID*/, WorldRayHit& outHit ) const override
        {
            const bool bStaysOnOneSide = from._z >= _wallZ || to._z < _wallZ;
            if ( _bWall == SW_FALSE || bStaysOnOneSide )
                return false;
            outHit._fraction = ( _wallZ - from._z ) / ( to._z - from._z );
            outHit._point    = from + ( to - from ) * outHit._fraction;
            outHit._normal   = float3{ 0.0f, 0.0f, -1.0f };
            outHit._objectID = _wallID;
            return true;
        }
    };
} // namespace

/** @brief [TurretTest] 포탑의 조준: 히트스캔은 대상 그 자리, 날아가는 탄은 앞, 못 따라잡으면 쏘지 않는다 */
SW_TEST_CASE( TurretTest, TurretAimLeadsOnlyFlyingShots )
{
    const float3 origin{ 0.0f, 0.0f, 0.0f };
    const float3 target{ 0.0f, 0.0f, 20.0f };
    const float3 velocity{ 6.0f, 0.0f, 0.0f };
    float3       aimPoint{};
    float3       direction{};
    SW_REQUIRE_TRUE( TurretComponentTestAccess::tryComputeAim( origin, target, velocity, 0.0f, 0.0f, aimPoint, direction ) );
    SW_EXPECT_EQUAL( 0.0f, aimPoint._x );

    SW_REQUIRE_TRUE( TurretComponentTestAccess::tryComputeAim( origin, target, velocity, 25.0f, 0.0f, aimPoint, direction ) );
    SW_EXPECT_TRUE( aimPoint._x > 0.0f );
    SW_EXPECT_TRUE( direction._x > 0.0f );

    SW_REQUIRE_TRUE( TurretComponentTestAccess::tryComputeAim( origin, target, velocity, 25.0f, 1.0f, aimPoint, direction ) );
    SW_EXPECT_TRUE( direction._y > 0.0f ); // 중력이 있으면 위로 쏜다

    SW_EXPECT_FALSE( TurretComponentTestAccess::tryComputeAim( origin, target, float3{ 0.0f, 0.0f, 30.0f }, 25.0f, 0.0f, aimPoint, direction ) );
}

/** @brief [TurretTest] 포탑 탄은 쏜 뒤 사이에 생긴 벽에 맞아 끝난다(발사 순간 시야만 보지 않는다). 벽이 없으면 대상을 맞히고, 대상의 몸은 막지 않는다 */
SW_TEST_CASE( TurretTest, TurretShotStopsAtAWallThatAppearsInFlight )
{
    vector<TurretShotTarget> listTarget{
        TurretShotTarget{ float3{ 0.0f, 0.0f, 20.0f }, 7u }
    };
    ResolvedShot shot;
    shot._damage = 10.0f;
    shot._speed  = 25.0f;
    shot._range  = 40.0f;

    // 벽 없이: 0.8 초 비행 뒤 대상에 맞는다.
    WallRaycastQuery     open;
    TurretShotWorld      openWorld{ listTarget, 0.6f, open, 1u };
    ProjectileSimulation clear;
    (void)clear.spawn( ProjectileState::launch( shot, float3{}, float3{ 0.0f, 0.0f, 1.0f }, 0.0f ) );
    int32 targetHits = 0;
    for ( int32 step = 0; step < 120 && clear.getProjectiles().empty() == false; ++step )
    {
        for ( const ProjectileEvent& event : clear.step( 1.0f / 60.0f, openWorld ) )
        {
            targetHits += event._type == ProjectileEvent::Type::Hit && event._hit._type == ProjectileHitType::Target ? 1 : 0;
        }
    }
    SW_EXPECT_EQUAL( 1, targetHits );

    // 쏜 뒤(몇 걸음 날아간 다음) 벽이 생긴다: 탄은 벽에서 끝나고 대상을 맞히지 않는다.
    WallRaycastQuery     wall;
    TurretShotWorld      wallWorld{ listTarget, 0.6f, wall, 1u };
    ProjectileSimulation blocked;
    (void)blocked.spawn( ProjectileState::launch( shot, float3{}, float3{ 0.0f, 0.0f, 1.0f }, 0.0f ) );
    int32  blockedTargetHits = 0;
    int32  surfaceHits       = 0;
    float3 surfacePoint{};
    for ( int32 step = 0; step < 120 && blocked.getProjectiles().empty() == false; ++step )
    {
        wall._bWall = step >= 5 ? SW_TRUE : SW_FALSE; // 탄이 약 2 m 나간 뒤
        for ( const ProjectileEvent& event : blocked.step( 1.0f / 60.0f, wallWorld ) )
        {
            const bool bHit = event._type == ProjectileEvent::Type::Hit;
            blockedTargetHits += bHit && event._hit._type == ProjectileHitType::Target ? 1 : 0;
            if ( bHit && event._hit._type == ProjectileHitType::Surface )
            {
                ++surfaceHits;
                surfacePoint = event._hit._position;
            }
        }
    }
    SW_EXPECT_EQUAL( 0, blockedTargetHits );
    SW_EXPECT_EQUAL( 1, surfaceHits );
    SW_EXPECT_NEAR( 10.0f, surfacePoint._z, 1.0e-3f );

    // 대상 자신의 몸이 먼저 맞아도 막지 않는다(대상은 구로 맞힌다).
    WallRaycastQuery body;
    body._bWall  = SW_TRUE;
    body._wallZ  = 19.0f; // 구(반지름 0.6, 19.4 m 에서 맞는다)보다 앞
    body._wallID = 7u;
    TurretShotWorld      bodyWorld{ listTarget, 0.6f, body, 1u };
    ProjectileSimulation toBody;
    (void)toBody.spawn( ProjectileState::launch( shot, float3{}, float3{ 0.0f, 0.0f, 1.0f }, 0.0f ) );
    int32 bodyHits = 0;
    for ( int32 step = 0; step < 120 && toBody.getProjectiles().empty() == false; ++step )
    {
        for ( const ProjectileEvent& event : toBody.step( 1.0f / 60.0f, bodyWorld ) )
        {
            bodyHits += event._type == ProjectileEvent::Type::Hit && event._hit._type == ProjectileHitType::Target ? 1 : 0;
        }
    }
    SW_EXPECT_EQUAL( 1, bodyHits );
}

/** @brief [TurretTest] 숨은 대상(숨는 곳의 태그)은 AI 시각과 같이 포탑도 고르지 않고, 나오면 다시 고른다 */
SW_TEST_CASE( TurretTest, HiddenTargetIsNotPicked )
{
    GameObjectManager manager;
    GameObject* const pTurretObject = manager.createGameObject( hashed_string( "Turret" ) );
    GameObject* const pPlayer       = manager.createGameObject( hashed_string( "Player" ) );
    (void)pTurretObject->addComponent<SceneComponent>();
    pPlayer->addComponent<SceneComponent>()->setLocalPosition( float3{ 0.0f, 0.0f, 5.0f } );
    pPlayer->addTag( "Player"_tag );
    TurretComponent* const pTurret = pTurretObject->addComponent<TurretComponent>();
    test::ReflectedFieldRead::edit<TagContainer>( *pTurret, "_targetTags" ).addTag( "Player"_tag );
    manager.beginPlay();

    TurretComponentTestAccess::stepOnce( *pTurret );
    SW_EXPECT_TRUE( pTurret->getTarget() == pPlayer->getHandle() );
    pPlayer->addTag( TargetFilter::getHiddenTag() );
    TurretComponentTestAccess::stepOnce( *pTurret );
    SW_EXPECT_FALSE( pTurret->getTarget().isValid() );
    pPlayer->removeTag( TargetFilter::getHiddenTag() );
    TurretComponentTestAccess::stepOnce( *pTurret );
    SW_EXPECT_TRUE( pTurret->getTarget() == pPlayer->getHandle() );
}

/** @brief [TurretTest] 다른 세계(영역 선포의 새 세계)로 간 대상은 사거리 안이어도 놓고, 돌아오면 다시 고른다 */
SW_TEST_CASE( TurretTest, TargetInAnotherWorldIsDropped )
{
    GameObjectManager manager;
    GameObject* const pTurretObject = manager.createGameObject( hashed_string( "Turret" ) );
    GameObject* const pPlayer       = manager.createGameObject( hashed_string( "Player" ) );
    (void)pTurretObject->addComponent<SceneComponent>();
    pPlayer->addComponent<SceneComponent>()->setLocalPosition( float3{ 0.0f, 0.0f, 5.0f } );
    pPlayer->addTag( "Player"_tag );
    TurretComponent* const pTurret = pTurretObject->addComponent<TurretComponent>();
    test::ReflectedFieldRead::edit<TagContainer>( *pTurret, "_targetTags" ).addTag( "Player"_tag );
    manager.beginPlay();

    TurretComponentTestAccess::stepOnce( *pTurret );
    SW_EXPECT_TRUE( pTurret->getTarget() == pPlayer->getHandle() );
    SubLevelMemberComponent::assign( *pPlayer, "Domain_1" );
    manager.mergePendingAdds();
    TurretComponentTestAccess::stepOnce( *pTurret );
    SW_EXPECT_FALSE( pTurret->getTarget().isValid() );
    SW_EXPECT_FALSE( manager.getSubsystem<SceneLinkSubsystem>().areInSameWorld( *pTurretObject, *pPlayer ) );
    SubLevelMemberComponent::assign( *pPlayer, "" );
    TurretComponentTestAccess::stepOnce( *pTurret );
    SW_EXPECT_TRUE( pTurret->getTarget() == pPlayer->getHandle() );
}

/** @brief [TurretTest] 틱에서 쏜 히트스캔이 연막에 구멍을 낸다 — 틱 중에는 쓰기 가능한 매니저를 꺼낼 수 없어 접수 길이 const 매니저를 받아야 한다 */
SW_TEST_CASE( TurretTest, TickedHitscanShotPunchesSmoke )
{
    GameObjectManager manager;
    GameObject* const pTurretObject = manager.createGameObject( hashed_string( "Turret" ) );
    GameObject* const pPlayer       = manager.createGameObject( hashed_string( "Player" ) );
    (void)pTurretObject->addComponent<SceneComponent>();
    pPlayer->addComponent<SceneComponent>()->setLocalPosition( float3{ 0.0f, 0.0f, 5.0f } );
    pPlayer->addTag( "Player"_tag );
    TurretComponent* const pTurret = pTurretObject->addComponent<TurretComponent>();
    test::ReflectedFieldRead::edit<TagContainer>( *pTurret, "_targetTags" ).addTag( "Player"_tag );
    // 신관이 남은 연막: 시야는 막지 않고 구멍은 받는다.
    SmokeCloudComponent* const pCloud = manager.createGameObject( hashed_string( "Smoke" ) )->addComponent<SmokeCloudComponent>();
    pCloud->setLocalPosition( float3{ 0.0f, 0.0f, 2.5f } );
    pCloud->setTiming( 100.0f, 0.1f, 0.0f, 0.0f );
    manager.beginPlay();

    for ( int32 frame = 0; frame < 3; ++frame )
    {
        manager.update( GameSeconds{ 1.0f / 60.0f } );
    }
    SW_EXPECT_TRUE( TurretComponentTestAccess::getShotCount( *pTurret ) > 0 );
    SW_EXPECT_FALSE( pCloud->getHoles().empty() );
}

/** @brief [TurretTest] 날아가는 탄은 지나간 구간의 연막을 걷고, 터지면 반경의 연막도 걷는다 */
SW_TEST_CASE( TurretTest, FlyingShotAndItsBlastClearSmoke )
{
    GameObjectManager manager;
    GameObject* const pTurretObject = manager.createGameObject( hashed_string( "Turret" ) );
    (void)pTurretObject->addComponent<SceneComponent>();
    SmokeCloudComponent* const pCloud = manager.createGameObject( hashed_string( "Smoke" ) )->addComponent<SmokeCloudComponent>();
    pCloud->setLocalPosition( float3{ 0.0f, 0.0f, 2.5f } );
    pCloud->setTiming( 100.0f, 0.1f, 0.0f, 0.0f );
    manager.beginPlay();

    ResolvedShot shot;
    shot._speed       = 300.0f; // 한 걸음에 5 m — 벽(z = 3)에 닿아 끝난다
    shot._range       = 40.0f;
    shot._blastRadius = 3.0f;
    WallRaycastQuery wall;
    wall._bWall = SW_TRUE;
    wall._wallZ = 3.0f;
    const vector<TurretShotTarget> listTarget;
    TurretShotWorld                world{ listTarget, 0.6f, wall, 1u };
    ProjectileSimulation           simulation;
    (void)simulation.spawn( ProjectileState::launch( shot, float3{}, float3{ 0.0f, 0.0f, 1.0f }, 0.0f ) );
    const vector<ProjectileEvent>& listEvent = simulation.step( 1.0f / 60.0f, world );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEvent.size() );

    TurretShotWorld::publishSmokeHoles( manager, simulation, listEvent );
    manager.getSubsystem<SmokeCloudSubsystem>().update( GameSeconds{ 0.01f } );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( pCloud->getHoles().size() ) );

    (void)world.applyEvent( manager, *pTurretObject, listEvent.front(), hashed_string( "Turret" ) );
    manager.getSubsystem<SmokeCloudSubsystem>().update( GameSeconds{ 0.01f } );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( pCloud->getHoles().size() ) );
}

/** @brief [TurretTest] 쓰러진 대상은 고르지 않고 부활하면 다시 고른다 — 쓰러짐 태그는 체력 원천의 알림이 붙이고 뗀다 */
SW_TEST_CASE( TurretTest, DeadTargetIsNotPicked )
{
    GameObjectManager manager;
    GameObject* const pTurretObject = manager.createGameObject( hashed_string( "Turret" ) );
    GameObject* const pPlayer       = manager.createGameObject( hashed_string( "Player" ) );
    (void)pTurretObject->addComponent<SceneComponent>();
    pPlayer->addComponent<SceneComponent>()->setLocalPosition( float3{ 0.0f, 0.0f, 5.0f } );
    pPlayer->addTag( "Player"_tag );
    AbilitySystemComponent* const pStats = pPlayer->addComponent<AbilitySystemComponent>();
    SW_REQUIRE_NOT_NULL( AbilitySystemComponentTestAccess::addAttributeSet( *pStats, test::CombatAttributeTestUtil::makeCombatAttributeSet() ) );
    SW_REQUIRE_TRUE( pStats->setAttributeBaseValue( CombatAttributes::health(), 10.0f ) );
    TurretComponent* const pTurret = pTurretObject->addComponent<TurretComponent>();
    test::ReflectedFieldRead::edit<TagContainer>( *pTurret, "_targetTags" ).addTag( "Player"_tag );
    manager.beginPlay();

    TurretComponentTestAccess::stepOnce( *pTurret );
    SW_EXPECT_TRUE( pTurret->getTarget() == pPlayer->getHandle() );
    GimmickUtil::applyDamage( *pPlayer, nullptr, hashed_string( "Hazard" ), 50.0f );
    SW_REQUIRE_TRUE( pStats->getHealthReading()._bDead == SW_TRUE );
    SW_EXPECT_FALSE( TargetFilter::isSelectable( *pPlayer ) );
    TurretComponentTestAccess::stepOnce( *pTurret );
    SW_EXPECT_FALSE( pTurret->getTarget().isValid() );
    // 다시 세웠다 — 풀 반환처럼 쓰러짐 표시째 걷고 세트를 다시 준다(체력이 차면 쓰러짐 태그를 뗀다)
    SW_REQUIRE_TRUE( pStats->resetToSpawnState() == SpawnStateReset::Reset );
    SW_REQUIRE_NOT_NULL( AbilitySystemComponentTestAccess::addAttributeSet( *pStats, test::CombatAttributeTestUtil::makeCombatAttributeSet() ) );
    SW_EXPECT_FALSE( pStats->getHealthReading()._bDead == SW_TRUE );
    TurretComponentTestAccess::stepOnce( *pTurret );
    SW_EXPECT_TRUE( pTurret->getTarget() == pPlayer->getHandle() );
}

/** @brief [TurretTest] 날아가는 탄이 없어도 지난 대상과 그 자리는 상태에 실린다 — 빠지면 되돌린 첫 스텝의 대상 속도가 0 이라 조준이 갈린다 */
SW_TEST_CASE( TurretTest, StateCarriesTrackedTargetWithoutProjectiles )
{
    GameObjectManager manager;
    GameObject* const pTurretObject = manager.createGameObject( hashed_string( "Turret" ) );
    GameObject* const pPlayer       = manager.createGameObject( hashed_string( "Player" ) );
    (void)pTurretObject->addComponent<SceneComponent>();
    pPlayer->addComponent<SceneComponent>()->setLocalPosition( float3{ 0.0f, 0.0f, 5.0f } );
    pPlayer->addTag( "Player"_tag );
    TurretComponent* const pTurret = pTurretObject->addComponent<TurretComponent>();
    test::ReflectedFieldRead::edit<TagContainer>( *pTurret, "_targetTags" ).addTag( "Player"_tag );
    manager.beginPlay();
    TurretComponentTestAccess::stepOnce( *pTurret );

    vector<uint8> bytes;
    SW_REQUIRE_TRUE( ComponentStateCodec::captureObject( *pTurretObject, bytes ) );
    GameObject* const pRestoredObject = manager.createGameObject( hashed_string( "Restored" ) );
    (void)pRestoredObject->addComponent<SceneComponent>();
    TurretComponent* const pRestored = pRestoredObject->addComponent<TurretComponent>();
    ComponentStateCodec::restoreObject( *pRestoredObject, bytes );

    const float3& position = test::ReflectedFieldRead::readReference<float3>( *pRestored, "_previousTargetPosition" );
    SW_EXPECT_NEAR( 5.0f, position._z, 1.0e-4f );
}

SW_TEST_FILE_END()
