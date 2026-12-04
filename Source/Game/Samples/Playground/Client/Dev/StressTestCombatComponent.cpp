#include "pch.h"

#include "Game/Samples/Playground/Client/Dev/StressTestCombatComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Notify/AnimationNotifyComponent.h"
#include "Engine/Character/Hit/CharacterRayHit.h"
#include "Engine/Character/Hit/RagdollComponent.h"
#include "Engine/Character/Socket/SocketBindingComponent.h"
#include "Engine/Character/Socket/SocketSetComponent.h"
#include "Engine/Graphics/Mesh/PrimitiveMeshBuilder.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Physics/Component/RigidBodyComponent.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Visual/Component/MeshComponent.h"

#include "Game/Samples/Playground/Client/Dev/StressTestSceneSettings.h"

namespace sw
{
    namespace
    {
        struct StressTestCombatComponentInternal
        {
            static constexpr const utf8* kHandSocket = "handslot.r";
        };
    } // namespace
} // namespace sw

namespace sw
{
    StressTestCombatComponent::StressTestCombatComponent()
        : _enemy{}
        , _sword{}
        , _elapsed{ 0.0f }
        , _frame{ 0 }
        , _stage{ 0 }
        , _footstepCount{ 0 }
        , _loggedSecond{ 0 }
        , _shooterRange{ 0.0f }
    {
        setCanEverTick( true );
    }

    GameObject* StressTestCombatComponent::spawnEnemy( GameObjectManager& objects, const StressTestSceneSettings& settings, const hashed_string& name,
                                                       const float3& position )
    {
        // 적에게 필요한 컴포넌트를 붙입니다. 유닛, 애니메이터(걷기와 발소리 알림), 알림 디스패치, 소켓 테이블, 래그돌(히트 존, 움찔, 기상)입니다.
        GameObject* pEnemy = objects.createGameObject( name );
        if ( pEnemy == nullptr )
            return nullptr;
        SkeletalMeshComponent*     pUnit     = pEnemy->addComponent<SkeletalMeshComponent>();
        SkeletalAnimatorComponent* pAnimator = pEnemy->addComponent<SkeletalAnimatorComponent>();
        AnimationNotifyComponent*  pNotify   = pEnemy->addComponent<AnimationNotifyComponent>();
        SocketSetComponent*        pSockets  = pEnemy->addComponent<SocketSetComponent>();
        RagdollComponent*          pRagdoll  = pEnemy->addComponent<RagdollComponent>();
        pUnit->setMeshID( settings._combatEnemyMesh );
        pUnit->setMaterialPath( settings._combatEnemyMaterial );
        pUnit->setSkeletonPath( settings._combatEnemySkeleton );
        pUnit->resolveRenderAssets();
        pUnit->setVisibilityBasedTickOption( VisibilityBasedAnimationTickOption::AlwaysTickPoseAndRefreshBones );
        pUnit->setLocalPosition( position );
        // KayKit 모델은 +Z 방향을 봅니다. 카메라(-Z 쪽)를 보도록 돌립니다.
        pUnit->setLocalRotation( float3{ 0.0f, MathUtil::kPi, 0.0f } );
        pAnimator->setAnimationSetPath( settings._combatEnemyClips );
        pAnimator->setInitialState( "Walking_A" );
        pNotify->setNotifyTablePath( settings._combatEnemyNotifies );
        pSockets->setSocketSetPath( settings._combatEnemySockets );
        pRagdoll->setPhysicsAssetPath( settings._combatEnemyPhysics );
        pRagdoll->setFlinchClip( hashed_string( "Hit_A" ) );
        pRagdoll->setGetUpClips( hashed_string( "Lie_StandUp" ), hashed_string{}, hashed_string( "Idle" ) );
        return pEnemy;
    }

    void StressTestCombatComponent::spawnScene( Scene& scene, const StressTestSceneSettings& settings, vector<GameObjectHandle>& outListObject )
    {
        GameObjectManager* pObjects = scene.getObjectManager();
        if ( pObjects == nullptr )
            return;

        // 바닥은 정적 강체(재질 Stone, 발소리가 고르는 바닥 종류)와 화면에 보이는 평면으로 구성합니다.
        GameObject*         pFloor     = pObjects->createGameObject( hashed_string( "CombatFloor" ) );
        RigidBodyComponent* pFloorBody = pFloor->addComponent<RigidBodyComponent>();
        MeshComponent*      pFloorMesh = pFloor->addComponent<MeshComponent>();
        PhysicsShapeDesc3D  floorBox;
        floorBox._halfExtents   = float3{ 10.0f, 0.5f, 10.0f };
        floorBox._localPosition = float3{ 0.0f, -0.5f, 0.0f };
        pFloorBody->setShape( floorBox );
        pFloorBody->setBodyType( PhysicsBodyType::Static );
        pFloorBody->setLayer( hashed_string( "Static" ) );
        pFloorBody->setMaterial( hashed_string( "Stone" ) );
        pFloorMesh->setMesh( PrimitiveMeshBuilder::createPlane( 16 ) );
        pFloorMesh->setLocalScale( float3{ 12.0f, 1.0f, 12.0f } );
        outListObject.push_back( pFloor->getHandle() );

        GameObject* pEnemy = spawnEnemy( *pObjects, settings, hashed_string( "CombatEnemy" ), float3{} );
        outListObject.push_back( pEnemy->getHandle() );

        // 칼은 강체(손을 따라갈 때는 키네마틱, 손에서 떨어지면 동적)와 메시, 소켓 부착으로 구성합니다.
        GameObject*             pSword     = pObjects->createGameObject( hashed_string( "CombatSword" ) );
        RigidBodyComponent*     pSwordBody = pSword->addComponent<RigidBodyComponent>();
        MeshComponent*          pSwordMesh = pSword->addComponent<MeshComponent>();
        SocketBindingComponent* pBinding   = pSword->addComponent<SocketBindingComponent>();
        PhysicsShapeDesc3D      blade;
        blade._halfExtents   = float3{ 0.08f, 0.62f, 0.04f };
        blade._localPosition = float3{ 0.0f, 0.42f, 0.0f };
        pSwordBody->setShape( blade );
        pSwordBody->setBodyType( PhysicsBodyType::Kinematic );
        pSwordBody->setLayer( hashed_string( "Debris" ) );
        pSwordBody->setMaterial( hashed_string( "Metal" ) );
        pSwordMesh->setMeshID( settings._combatSwordMesh );
        pSwordMesh->setMaterialPath( settings._combatSwordMaterial );
        (void)pBinding;
        outListObject.push_back( pSword->getHandle() );

        // 연출 오브젝트가 프레임 순서대로 전투 연출을 진행합니다.
        GameObject*                pGameMode = pObjects->createGameObject( hashed_string( "CombatDirector" ) );
        StressTestCombatComponent* pCombat   = pGameMode->addComponent<StressTestCombatComponent>();
        pCombat->_enemy                      = pEnemy->getHandle();
        pCombat->_sword                      = pSword->getHandle();
        pCombat->_shooterRange               = settings._combatShooterRange;
        outListObject.push_back( pGameMode->getHandle() );
    }

    void StressTestCombatComponent::followHandSocket( GameObjectManager& manager, GameObject& enemy, GameObject& sword ) const
    {
        (void)manager;
        SocketBindingComponent* pBinding = sword.getComponent<SocketBindingComponent>();
        SkeletalMeshComponent*  pUnit    = enemy.getComponent<SkeletalMeshComponent>();
        float4x4                hand;
        const bool              bHandUnavailable = pBinding == nullptr || pUnit == nullptr || pUnit->findBoneModelTransform( hashed_string( StressTestCombatComponentInternal::kHandSocket ), hand ) == false;
        if ( bHandUnavailable )
            return;
        // 유닛이 적의 루트이므로 모델 공간이 곧 루트 기준입니다. 아직 붙지 않았다면 붙이고, 이미 붙어 있다면 바뀐 손 위치만 넘깁니다.
        if ( pBinding->getState() == SocketBindingState::Bound && pBinding->getHolder() == enemy.getHandle() )
            pBinding->updateSocketTransform( hand );
        else if ( _stage < 3 )
            (void)pBinding->attachToSocket( &enemy, hashed_string( StressTestCombatComponentInternal::kHandSocket ), hand ); // 못 붙이면 바인딩이 그대로이고 다음 갱신이 다시 붙인다
    }

    void StressTestCombatComponent::shootAt( GameObjectManager& manager, GameObject& enemy, const utf8* pBone, bool bFatal )
    {
        float3 target{};
        (void)SocketSetComponent::findSocketWorldPosition( enemy, hashed_string( pBone ), target ); // 벤치 — 없으면 원점을 쏠 뿐이다
        // 머리와 가슴 뼈는 해당 바디의 아래쪽 끝에 있습니다. 바디 가운데 높이에 맞도록 조금 올려서 쏩니다.
        target._y += 0.15f;
        const float3 muzzle = target + float3{ 0.0f, 0.0f, -_shooterRange };
        HitInfo      hit;
        if ( bFatal == false )
        {
            if ( CharacterRayHit::traceWeaponHit( manager, muzzle, float3{ 0.0f, 0.0f, 1.0f }, 10.0f, 0xFFFFFFFFu, getOwner(), 20.0f, 40.0f, false, hit ) )
            {
                SW_LOG_INFO_ID( "StressTestCombat.THitZoneX", "[StressTestCombat] t=%# hit '%#' zone '%#' x%# (body %#)", _elapsed, pBone, hit._zone.c_str(), hit._damageMultiplier,
                                hit._bodyIndex.has_value() ? to_string( *hit._bodyIndex ).c_str() : "none" );
            }
            return;
        }
        CharacterRayHit rayHit;
        if ( CharacterRayHit::raycast3D( manager, muzzle, float3{ 0.0f, 0.0f, 1.0f }, 10.0f, 0xFFFFFFFFu, 0, rayHit ) == false || rayHit._pObject == nullptr )
            return;
        hit._pInstigator = getOwner();
        hit._body        = rayHit._body;
        hit._point       = rayHit._point;
        hit._normal      = rayHit._normal;
        hit._direction   = float3{ 0.0f, 0.0f, 1.0f };
        hit._damage      = 100.0f;
        hit._impulse     = 180.0f;
        CharacterRayHit::resolveHitZone( *rayHit._pObject, rayHit._body, hit );
        CharacterRayHit::deliverFatalHit( *rayHit._pObject, hit );
        // 맞음 사건 없이 쓰러뜨리니 충격은 래그돌에 직접 준다(치명 사건은 충격을 주지 않는다). 벤치 기록이 바뀌지 않게 바디 가운데에 준다.
        RagdollComponent* const pRagdoll = rayHit._pObject->getComponent<RagdollComponent>();
        if ( pRagdoll != nullptr && hit._bodyIndex.has_value() )
            pRagdoll->applyHitReaction( *hit._bodyIndex, hit._direction * hit._impulse, float3{} );
        SW_LOG_INFO_ID( "StressTestCombat.TFatalHitZone", "[StressTestCombat] t=%# fatal hit '%#' zone '%#' x%# -> ragdoll", _elapsed, pBone, hit._zone.c_str(), hit._damageMultiplier );
    }

    void StressTestCombatComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const GameObjectManager& sceneManager = context.getManager();
        if ( sceneManager.resolveGameObject( _enemy ) == nullptr || sceneManager.resolveGameObject( _sword ) == nullptr )
            return;
        _elapsed += context.getDeltaTime().count();
        ++_frame;

        // 적 · 칼의 컴포넌트(알림 기록 · 래그돌)는 다른 워커가 같은 순간 틱하며 쓸 수 있어 틱 안에서 읽지 않는다 — 읽기 · 물리 · 질의 · 스폰 모두
        // 틱이 끝난 뒤(게임 스레드)로 미룹니다. 이 틱은 워커 스레드에서 실행될 수 있습니다.
        context.deferPostTickOnComponent( *this, []( StressTestCombatComponent& combat, GameObjectManager& manager )
        {
            StressTestCombatComponent* pCombat      = &combat;
            GameObjectManager*         pManager     = &manager;
            GameObject*                pEnemyObject = pManager->resolveGameObject( pCombat->_enemy );
            GameObject*                pSwordObject = pManager->resolveGameObject( pCombat->_sword );
            if ( pEnemyObject == nullptr || pSwordObject == nullptr )
                return;
            pCombat->logFootstep( *pEnemyObject );
            pCombat->logEverySecond( *pEnemyObject, *pSwordObject );
            pCombat->followHandSocket( *pManager, *pEnemyObject, *pSwordObject );
            if ( pCombat->_stage == 0 && pCombat->_frame >= 60 )
            {
                pCombat->shootAt( *pManager, *pEnemyObject, "head", false );
                pCombat->_stage = 1;
            }
            else if ( pCombat->_stage == 1 && pCombat->_frame >= 120 )
            {
                pCombat->shootAt( *pManager, *pEnemyObject, "chest", false );
                pCombat->_stage = 2;
            }
            else if ( pCombat->_stage == 2 && pCombat->_frame >= 180 )
            {
                pCombat->shootAt( *pManager, *pEnemyObject, "chest", true );
                SocketBindingComponent* pBinding = pSwordObject->getComponent<SocketBindingComponent>();
                if ( pBinding != nullptr && pBinding->release( SocketReleaseMode::Physics, float3{ 1.2f, 2.0f, -1.0f } ) )
                    SW_LOG_INFO_ID( "StressTestCombat.TSwordReleasedPhysics", "[StressTestCombat] t=%# sword released from '%#' to physics", pCombat->_elapsed, StressTestCombatComponentInternal::kHandSocket );
                pCombat->_stage = 3;
            }
            else if ( pCombat->_stage == 3 && pCombat->_frame >= 900 )
            {
                RagdollComponent* pRagdoll        = pEnemyObject->getComponent<RagdollComponent>();
                const bool        bRagdollSettled = pRagdoll != nullptr && pRagdoll->isAsleep() && pRagdoll->startGetUp();
                if ( bRagdollSettled )
                    SW_LOG_INFO_ID( "StressTestCombat.TRagdollSettledGet", "[StressTestCombat] t=%# ragdoll settled -> get up", pCombat->_elapsed );
                pCombat->_stage = 4;
            }
        } );
    }

    void StressTestCombatComponent::logFootstep( const GameObject& enemy )
    {
        const AnimationNotifyComponent* pNotify = enemy.getComponent<AnimationNotifyComponent>();
        static const hashed_string      s_footstep( "Footstep" );
        for ( size_t actionIndex = 0; pNotify != nullptr && actionIndex < pNotify->getActions().size(); ++actionIndex )
        {
            const AnimationNotifyAction& action = pNotify->getActions()[actionIndex];
            if ( action._handler == s_footstep )
            {
                ++_footstepCount;
                SW_LOG_INFO_ID( "StressTestCombat.TFootstepSurface", "[StressTestCombat] t=%# footstep '%#' surface '%#'", _elapsed, action._notify.c_str(), action._detail.c_str() );
            }
        }
    }

    void StressTestCombatComponent::logEverySecond( const GameObject& enemy, const GameObject& sword )
    {
        const uint32 second = static_cast<uint32>( _elapsed );
        if ( second == _loggedSecond )
            return;
        _loggedSecond = second;
        // `[[maybe_unused]]` 를 붙인 이유: 아래 SW_LOG_INFO 에서만 쓰이는데, 그 매크로는 Shipping 빌드에서 사라집니다.
        [[maybe_unused]] const RagdollComponent* pRagdoll = enemy.getComponent<RagdollComponent>();
        [[maybe_unused]] const float3            swordAt  = sword.getPrimarySceneComponent() != nullptr ? sword.getPrimarySceneComponent()->getWorldPosition() : float3{};
        SW_LOG_INFO_ID( "StressTestCombat.TFootstepsRagdollState", "[StressTestCombat] t=%# footsteps %# ragdoll state %# sword (%#, %#, %#)", second, _footstepCount,
                        pRagdoll != nullptr ? static_cast<uint32>( pRagdoll->getState() ) : 0u, swordAt._x, swordAt._y, swordAt._z );
    }
} // namespace sw
