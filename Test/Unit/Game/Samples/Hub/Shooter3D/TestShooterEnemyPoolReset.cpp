// ShooterEnemyPoolResetTest — 슈터 적을 풀(`PrefabPool`)에 돌려주면 쓰러진 적(체력 · 단계 · 래그돌 · 애니메이터 쓰러짐)이 갓 스폰한 적과 같아져 다시 `launch` 할 수 있다.
// 복제 모습이 끈 폰의 자동 빙의도 되돌린다. 쓴 시뮬레이션 상태로 다시 세운 적은 쓴 적에서 잇는다. 인스턴스는 프리팹 대신 같은 컴포넌트를 코드로 단 오브젝트다(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/Delegate/Subscription.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Character/Hit/RagdollComponent.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameMode/PrefabPool.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Character/Combat/CombatAnimationParameter.h"
#include "Game/Samples/Hub/Shooter3D/ShooterBodyMovementComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterEnemyComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/PrefabPoolComponentSpawner.h"

SW_TEST_FILE_BEGIN( TestShooterEnemyPoolReset )

using namespace sw;

namespace
{
    // getter 가 없는 칸은 반사로 읽는다. 칸 이름은 여기 한 곳에만 적는다(이름이 바뀌면 `requireCodeProperty` 가 치명 오류로 멈춘다).
    constexpr const utf8* kLaunchedField = "_bLaunched";
    constexpr const utf8* kReplicaField  = "_bReplica";

    struct ShooterEnemyPoolResetTestUtil
    {
        /** @brief 적 프리팹의 규칙 · 몸 컴포넌트를 단 오브젝트를 만드는 풀입니다(그리기 · 내비 · 외형은 에셋이 있어야 해서 뺀다). 폰은 프리팹처럼 AI 가 자동 빙의한다. */
        static PrefabPool makePool()
        {
            return PrefabPoolComponentSpawner<SkeletalAnimatorComponent, RagdollComponent, ShooterEnemyComponent, PawnComponent, ShooterBodyMovementComponent>::makePool(
                4, []( GameObject& object )
            { object.getComponent<PawnComponent>()->setAutoPossess( PawnAutoPossess::AI ); } );
        }

        /** @brief 쓰러뜨리는 맞음입니다. */
        static HitInfo makeFatalDamage()
        {
            HitInfo hit;
            hit._damage    = 1000.0f;
            hit._direction = float3{ 0.0f, 0.0f, 1.0f };
            hit._impulse   = 5.0f;
            return hit;
        }
    };
    using Util = ShooterEnemyPoolResetTestUtil;
} // namespace

/** @brief [ShooterEnemyPoolResetTest] 쓰러진 적을 돌려주고 다시 꺼내면 같은 오브젝트가 갓 스폰한 적(launch 전, 래그돌 Animated, Dead 파라미터 없음)이고 다시 launch 된다 */
SW_TEST_CASE( ShooterEnemyPoolResetTest, DeadEnemyComesBackAsFreshSpawn )
{
    GameObjectManager manager;
    PrefabPool        pool    = Util::makePool();
    GameObject*       pObject = pool.acquire( manager, "QuadShell" );
    SW_REQUIRE_NOT_NULL( pObject ); // 처음 만든 인스턴스로 풀 계약을 확인했다 — 모든 컴포넌트가 되돌리기를 구현한다
    ShooterEnemyComponent*     pEnemy    = pObject->getComponent<ShooterEnemyComponent>();
    RagdollComponent*          pRagdoll  = pObject->getComponent<RagdollComponent>();
    SkeletalAnimatorComponent* pAnimator = pObject->getComponent<SkeletalAnimatorComponent>();
    SW_REQUIRE_TRUE( pEnemy != nullptr && pRagdoll != nullptr && pAnimator != nullptr );

    SW_REQUIRE_TRUE( pEnemy->launch( GameObjectHandle{
    },
                                     AbsolutePosition{ float3{ 1.0f, 0.0f, 2.0f } }, 0.5f, 30.0f, 3.0f ) );
    pEnemy->setNetObjectID( 7 );
    CharacterHitResult::deliverHit( *pObject, Util::makeFatalDamage() ); // 무기 판정이 보내는 자리(틱 밖)
    // 시작하지 않은 풀 인스턴스라 그래프(quadshell)를 읽지 않았다 — 그 그래프의 선언을 바로 준다.
    vector<AnimationParameterEntry> listDeclared( 4 );
    listDeclared[0]._name = hashed_string( "Move" );
    listDeclared[1]._name = hashed_string( "Dead" );
    listDeclared[1]._type = AnimationParameterType::Bool;
    listDeclared[2]._name = hashed_string( "Hit" );
    listDeclared[2]._type = AnimationParameterType::Trigger;
    listDeclared[3]._name = hashed_string( "Attack" );
    listDeclared[3]._type = AnimationParameterType::Trigger;
    SW_REQUIRE_TRUE( pAnimator->getParameters().declare( listDeclared ) );
    pAnimator->getParameters().set( CombatAnimationParameter::kDead, true ); // 적의 틱이 쓰는 값이다
    SW_REQUIRE_TRUE( pEnemy->isDead() );
    SW_REQUIRE_TRUE( pRagdoll->getState() == RagdollState::Ragdoll );

    pool.release( manager, pObject->getHandle() );
    SW_REQUIRE_TRUE( pool.acquire( manager, "QuadShell" ) == pObject );
    SW_EXPECT_EQUAL( uint64{ 1 }, pool.getCreatedCount().get() );
    SW_EXPECT_FALSE( test::ReflectedFieldRead::read<bool>( *pEnemy, kLaunchedField ) );
    SW_EXPECT_FALSE( pEnemy->isDead() );
    SW_EXPECT_TRUE( pEnemy->getPhase() == ShooterEnemyPhase::Rising );
    SW_EXPECT_EQUAL( 0u, pEnemy->getNetObjectID() );
    SW_EXPECT_TRUE( pRagdoll->getState() == RagdollState::Animated );
    SW_EXPECT_FALSE( pAnimator->getParameters().get( CombatAnimationParameter::kDead ) );

    SW_EXPECT_TRUE( pEnemy->launch( GameObjectHandle{
    },
                                    AbsolutePosition{ float3{ 0.0f, 0.0f, 0.0f } }, 0.0f, 30.0f, 3.0f ) );
    SW_EXPECT_TRUE( pEnemy->isAlive() );
}

/** @brief [ShooterEnemyPoolResetTest] 쓰러진 적의 시체를 들었다 내려놓으면 그 자리에 다시 쓰러져 있고, 살아 있는 적은 들 수 있는 시체가 아니다 */
SW_TEST_CASE( ShooterEnemyPoolResetTest, CarriedCorpseIsDroppedAtTheNewPlace )
{
    GameObjectManager manager;
    PrefabPool        pool    = Util::makePool();
    GameObject*       pObject = pool.acquire( manager, "QuadShell" );
    SW_REQUIRE_NOT_NULL( pObject );
    ShooterEnemyComponent* pEnemy   = pObject->getComponent<ShooterEnemyComponent>();
    RagdollComponent*      pRagdoll = pObject->getComponent<RagdollComponent>();
    SW_REQUIRE_TRUE( pEnemy != nullptr && pRagdoll != nullptr );
    SW_REQUIRE_TRUE( pEnemy->launch( GameObjectHandle{
    },
                                     AbsolutePosition{ float3{ 1.0f, 0.0f, 2.0f } }, 0.5f, 30.0f, 3.0f ) );
    SW_EXPECT_FALSE( pEnemy->isLooseCorpse() );
    CharacterHitResult::deliverHit( *pObject, Util::makeFatalDamage() );
    SW_REQUIRE_TRUE( pEnemy->isLooseCorpse() );

    pEnemy->pickUpCorpse();
    SW_EXPECT_FALSE( pEnemy->isLooseCorpse() );
    pEnemy->releaseTrap(); // 옮기는 중인 시체는 함정 해제가 놓지 않는다
    SW_EXPECT_FALSE( pEnemy->isLooseCorpse() );
    pEnemy->dropCorpse( AbsolutePosition{ float3{ 4.0f, 0.0f, -3.0f } } );
    SW_EXPECT_TRUE( pEnemy->isLooseCorpse() );
    SW_EXPECT_TRUE( pEnemy->getPosition()._value == float3( 4.0f, 0.0f, -3.0f ) );
    SW_EXPECT_FALSE( pEnemy->canFindCorpse( Duration::fromSeconds( 1 ) ) ); // 방금 내려놓은 시체는 숨길 시간이 남았다
    SW_EXPECT_TRUE( pEnemy->canFindCorpse( Duration::fromSeconds( 0 ) ) );
    pEnemy->markCorpseDiscovered();
    SW_EXPECT_FALSE( pEnemy->canFindCorpse( Duration::fromSeconds( 0 ) ) ); // 한 번 본 시체는 다시 부르지 않는다
    SW_EXPECT_TRUE( pRagdoll->getState() == RagdollState::Ragdoll );
}

/** @brief [ShooterEnemyPoolResetTest] 몸 멈춤은 건 쪽마다 따로다 — 다른 쪽이 멈춘 몸은 적을 돌려줘도 멈춰 있고(제 몫만 푼다), 그쪽이 놓아야 움직인다 */
SW_TEST_CASE( ShooterEnemyPoolResetTest, BodySuspensionsAreOwnedSeparately )
{
    GameObjectManager manager;
    PrefabPool        pool    = Util::makePool();
    GameObject*       pObject = pool.acquire( manager, "QuadShell" );
    SW_REQUIRE_NOT_NULL( pObject );
    ShooterEnemyComponent*        pEnemy    = pObject->getComponent<ShooterEnemyComponent>();
    ShooterBodyMovementComponent* pMovement = pObject->getComponent<ShooterBodyMovementComponent>();
    SW_REQUIRE_TRUE( pEnemy != nullptr && pMovement != nullptr );
    SW_EXPECT_FALSE( pMovement->isSuspended() );

    SW_REQUIRE_TRUE( pEnemy->launch( GameObjectHandle{
    },
                                     AbsolutePosition{ float3{ 0.0f, 0.0f, 0.0f } }, 0.0f, 30.0f, 3.0f ) );
    SW_EXPECT_TRUE( pMovement->isSuspended() ); // 일어나는 중
    Subscription focus = pMovement->suspend();
    pool.release( manager, pObject->getHandle() );
    SW_EXPECT_TRUE( pMovement->isSuspended() );
    focus.reset();
    SW_EXPECT_FALSE( pMovement->isSuspended() );
}

/** @brief [ShooterEnemyPoolResetTest] 복제 모습이 끈 폰의 자동 빙의(AI)는 돌려줄 때 프리팹 값으로 돌아온다 */
SW_TEST_CASE( ShooterEnemyPoolResetTest, ReplicaRestoresThePawnAutoPossess )
{
    GameObjectManager manager;
    PrefabPool        pool    = Util::makePool();
    GameObject*       pObject = pool.acquire( manager, "QuadShell" );
    SW_REQUIRE_NOT_NULL( pObject );
    ShooterEnemyComponent* pEnemy = pObject->getComponent<ShooterEnemyComponent>();
    PawnComponent*         pPawn  = pObject->getComponent<PawnComponent>();
    SW_REQUIRE_TRUE( pEnemy != nullptr && pPawn != nullptr );

    pEnemy->launchReplica( GameObjectHandle{
    },
                           AbsolutePosition{ float3{ 0.0f, 0.0f, 0.0f } }, 0.0f );
    SW_REQUIRE_TRUE( pPawn->getAutoPossess() == PawnAutoPossess::None );
    SW_EXPECT_TRUE( pObject->isTransient() ); // 서버의 적을 비춘 모습은 세이브에 실리지 않는다
    // 체력은 서버가 보낸 값 그대로다(상한이 처음 오는 때 · 깎인 때 · 서버가 되돌린 때).
    pEnemy->setReplicatedHealth( 700.0f, 1200.0f );
    SW_EXPECT_NEAR( 700.0f, pEnemy->getHealthReading()._health, 1.0e-3f );
    SW_EXPECT_NEAR( 1200.0f, pEnemy->getHealthReading()._maxHealth, 1.0e-3f );
    pEnemy->setReplicatedHealth( 0.1f, 1200.0f );
    SW_EXPECT_TRUE( pEnemy->isAlive() );
    pEnemy->setReplicatedHealth( 900.0f, 1200.0f );
    SW_EXPECT_NEAR( 900.0f, pEnemy->getHealthReading()._health, 1.0e-3f );

    pool.release( manager, pObject->getHandle() );
    SW_EXPECT_TRUE( pPawn->getAutoPossess() == PawnAutoPossess::AI );
    SW_EXPECT_FALSE( test::ReflectedFieldRead::read<bool>( *pEnemy, kReplicaField ) );
    SW_EXPECT_FALSE( pObject->isTransient() );
}

/**
 * @brief [ShooterEnemyPoolResetTest] 코덱이 뜬 상태로 다시 세운 적은 체력 · 상한 · 단계 · 자리 · 요 · 몸 이동이 쓴 적과 같다
 * @details 감독이 복원 뒤 적을 다시 세우는 길(`ShooterGameModeComponent::spawnRestoredEnemy`)의 적 쪽 절반이다.
 */
SW_TEST_CASE( ShooterEnemyPoolResetTest, RestoredEnemyContinuesFromTheWrittenState )
{
    GameObjectManager manager;
    PrefabPool        pool      = Util::makePool();
    GameObject*       pWritten  = pool.acquire( manager, "QuadShell" );
    GameObject*       pRestored = pool.acquire( manager, "QuadShell" );
    SW_REQUIRE_TRUE( pWritten != nullptr && pRestored != nullptr );
    ShooterEnemyComponent* pSource = pWritten->getComponent<ShooterEnemyComponent>();
    ShooterEnemyComponent* pTarget = pRestored->getComponent<ShooterEnemyComponent>();
    SW_REQUIRE_TRUE( pSource != nullptr && pTarget != nullptr );

    SW_REQUIRE_TRUE( pSource->launch( GameObjectHandle{
    },
                                      AbsolutePosition{ float3{ 1.0f, 0.0f, 2.0f } }, 0.5f, 30.0f, 3.0f ) );
    HitInfo hit = Util::makeFatalDamage();
    hit._damage = 5.0f;
    CharacterHitResult::deliverHit( *pWritten, hit );
    SW_REQUIRE_TRUE( pSource->isAlive() );
    Archive archive;
    StateIO::writeObject( *pSource, archive ); // 코덱이 뜨는 길(`ComponentStateCodec::captureObject`)과 같은 본문
    vector<uint8> bytes;
    archive.writeData( bytes );
    // 감독은 몸 상태가 오기 전에 부른다(`GameObjectManager::restoreDerivedStates` 가 뒤에 입힌다). 받을 때까지 새 판의 값으로 붙지 않고 기다린다.
    SW_REQUIRE_TRUE( pTarget->launchRestored( GameObjectHandle{} ) );
    SW_EXPECT_FALSE( test::ReflectedFieldRead::read<bool>( *pTarget, kLaunchedField ) );
    sw::ComponentStateCodec::restoreComponent( *pTarget, std::move( bytes ) ); // 받는 때 읽고 붙는다

    SW_REQUIRE_TRUE( test::ReflectedFieldRead::read<bool>( *pTarget, kLaunchedField ) );
    SW_EXPECT_TRUE( pTarget->isAlive() );
    SW_EXPECT_NEAR( pSource->getHealthReading()._health, pTarget->getHealthReading()._health, 1.0e-6f );
    SW_EXPECT_NEAR( 30.0f, pTarget->getHealthReading()._maxHealth, 1.0e-6f );
    SW_EXPECT_TRUE( pTarget->getPhase() == pSource->getPhase() );
    SW_EXPECT_TRUE( pTarget->getPosition()._value == float3( 1.0f, 0.0f, 2.0f ) );
    SW_EXPECT_NEAR( 0.5f, pTarget->getYaw(), 1.0e-6f );
    const ShooterBodyMovementComponent* pSourceMovement = pWritten->getComponent<ShooterBodyMovementComponent>();
    const ShooterBodyMovementComponent* pTargetMovement = pRestored->getComponent<ShooterBodyMovementComponent>();
    SW_REQUIRE_TRUE( pSourceMovement != nullptr && pTargetMovement != nullptr );
    SW_EXPECT_TRUE( pTargetMovement->getFeetPosition()._value == pSourceMovement->getFeetPosition()._value );
    SW_EXPECT_EQUAL( pSourceMovement->getTeleportCount(), pTargetMovement->getTeleportCount() );
    SW_EXPECT_TRUE( pTargetMovement->isSuspended() ); // 일어나는 중이라 멈춘 채로 선다
}

/** @brief [ShooterEnemyPoolResetTest] 옮기는 중인 시체는 다시 세워도 옮기는 중이다 — 함정 해제가 놓지 않고 내려놓아야 풀린다 */
SW_TEST_CASE( ShooterEnemyPoolResetTest, RestoredCorpseKeepsItsGrip )
{
    GameObjectManager manager;
    PrefabPool        pool      = Util::makePool();
    GameObject*       pWritten  = pool.acquire( manager, "QuadShell" );
    GameObject*       pRestored = pool.acquire( manager, "QuadShell" );
    SW_REQUIRE_TRUE( pWritten != nullptr && pRestored != nullptr );
    ShooterEnemyComponent* pSource = pWritten->getComponent<ShooterEnemyComponent>();
    ShooterEnemyComponent* pTarget = pRestored->getComponent<ShooterEnemyComponent>();
    SW_REQUIRE_TRUE( pSource != nullptr && pTarget != nullptr );
    SW_REQUIRE_TRUE( pSource->launch( GameObjectHandle{
    },
                                      AbsolutePosition{ float3{ 1.0f, 0.0f, 2.0f } }, 0.5f, 30.0f, 3.0f ) );
    CharacterHitResult::deliverHit( *pWritten, Util::makeFatalDamage() );
    pSource->pickUpCorpse();

    Archive archive;
    StateIO::writeObject( *pSource, archive );
    vector<uint8> bytes;
    archive.writeData( bytes );
    SW_REQUIRE_TRUE( pTarget->launchRestored( GameObjectHandle{} ) );
    sw::ComponentStateCodec::restoreComponent( *pTarget, std::move( bytes ) );

    SW_REQUIRE_TRUE( pTarget->isDead() );
    pTarget->releaseTrap();
    SW_EXPECT_FALSE( pTarget->isLooseCorpse() );
    pTarget->dropCorpse( AbsolutePosition{ float3{ 4.0f, 0.0f, -3.0f } } );
    SW_EXPECT_TRUE( pTarget->isLooseCorpse() );
}

/** @brief [ShooterEnemyPoolResetTest] 월드 원점을 옮긴 씬에서 선 적의 시뮬레이션 자리는 절대 그대로이고, 모습만 원점만큼 옮긴 씬 자리에 선다 */
SW_TEST_CASE( ShooterEnemyPoolResetTest, ShiftedOriginMovesOnlyTheView )
{
    GameObjectManager manager;
    manager.setWorldOrigin( double3{ 100.0, 0.0, -50.0 } );
    GameObject* const      pObject = manager.createGameObject( hashed_string( "Enemy" ) );
    SceneComponent* const  pScene  = pObject->addComponent<SceneComponent>();
    ShooterEnemyComponent* pEnemy  = pObject->addComponent<ShooterEnemyComponent>();
    SW_REQUIRE_TRUE( pEnemy != nullptr && pScene != nullptr );

    SW_REQUIRE_TRUE( pEnemy->launch( GameObjectHandle{
    },
                                     AbsolutePosition{ float3{ 101.0f, 0.0f, -48.0f } }, 0.5f, 30.0f, 3.0f ) );
    SW_EXPECT_TRUE( pEnemy->getPosition()._value == float3( 101.0f, 0.0f, -48.0f ) );
    SW_EXPECT_TRUE( pScene->getWorldPosition() == float3( 1.0f, 0.0f, 2.0f ) );
}

SW_TEST_FILE_END()
