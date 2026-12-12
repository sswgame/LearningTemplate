#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/ShooterPlayerComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Math/Ray.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Character/Hit/CharacterRayHit.h"
#include "Engine/Character/Hit/MeleeHit.h"
#include "Engine/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/Environment/Surface/SurfaceKindTable.h"
#include "Engine/Object/Component/CameraComponent.h"
#include "Engine/Object/GameObject/DerivedKey.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/Prefab/PrefabCache.h"
#include "Engine/Physics/PhysicsSettings.h"
#include "Engine/Physics/Scene/ScenePhysicsSubsystem.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/SurfaceReaction/SurfaceReactionSubsystem.h"
#include "Engine/Telemetry/TelemetryEvent.h"
#include "Engine/Telemetry/TelemetrySubsystem.h"
#include "Engine/Visual/Component/MeshComponent.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Presentation/GameSound.h"
#include "Game/Framework/Runtime/Base/Presentation/IHUDViewModelBinder.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "Game/Framework/Runtime/Character/Camera/FirstPersonCameraComponent.h"
#include "Game/Framework/Runtime/Character/Combat/HitDecalComponent.h"
#include "Game/Framework/Runtime/Character/Combat/Killcam/KillcamComponent.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileDef.h"
#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Samples/Hub/Shooter3D/ShooterAvatarComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterBodyMovementComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterEnemyComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterGameModeComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterHUDViewModel.h"
#include "Game/Samples/Hub/Shooter3D/ShooterNetPawnComponent.h"

#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {

        struct ShooterPlayerComponentInternal
        {
            /** @brief 맞힘 표시가 떠 있는 시간입니다. */
            static constexpr Duration kHitMarkerDuration = Duration::fromMilliseconds( 150 );

            /**
             * @brief 몸 리그가 체형의 다리 길이로 몸을 올린 높이(`rest_leg_lift` 를 내는 노드 — 발 디딤)입니다. 리그가 없거나 아직 묶이지 않았으면 0 입니다.
             * @details 쉬는 자세의 값이라 걷기 클립의 골반 출렁임이 섞이지 않는다 — 눈높이 · 조준 원점이 프레임마다 흔들리지 않는다.
             */
            /** @brief 몸 리그의 다리 들림입니다. 리그가 아직 서지 않았으면 모른다(빈 값) — 되살린 직후 몸이 다시 서기 전에 0 으로 덮지 않게. */
            static optional<float32> readBodyLegLift( const GameObject* pBody )
            {
                const PoseModifierComponent* pRig = pBody != nullptr ? pBody->getComponent<PoseModifierComponent>() : nullptr;
                if ( pRig == nullptr || pRig->isRigReady() == false )
                    return nullopt;
                const RigInstance& instance = pRig->getRigInstance();
                for ( uint32 nodeIndex = 0; nodeIndex < instance.getNodeCount(); ++nodeIndex )
                {
                    float32 lift = 0.0f;
                    if ( instance.getNode( nodeIndex ).getOutputValue( hashed_string( "rest_leg_lift" ), lift ) )
                        return lift;
                }
                return 0.0f;
            }

            /** @brief 총구 섬광 구가 보이는 시간입니다. */
            static constexpr Duration kMuzzleFlashLifetimeSeconds = Duration::fromMilliseconds( 50 );

            static constexpr const utf8* kArrWeaponAction[ShooterPlayerComponent::kWeaponCount] = { "Weapon1", "Weapon2", "Weapon3" };
            // 폰 스키마의 버튼과 아날로그 이름이다(플레이어는 같은 이름의 입력 맵 액션을 쓰고, 자동 플레이 AI 는 그 이름을 누른다).
            static constexpr const utf8* kFireButton         = "Fire";
            static constexpr const utf8* kMeleeButton        = "Melee";
            static constexpr uint32      kMeleeBladeSamples  = 4;
            static constexpr const utf8* kReloadButton       = "Reload";
            static constexpr const utf8* kSwitchWeaponButton = "SwitchWeapon";
            static constexpr const utf8* kViewWeaponName     = "ViewWeapon";
            static constexpr const utf8* kMuzzleSocket       = "Muzzle";
            static constexpr const utf8* kBodyMuzzleSocket   = "MainHand.Muzzle";
            static constexpr const utf8* kEyesSocket         = "Eyes";

            /**
             * @brief 탄 맞음 줄 @p reaction 의 데칼을 세웁니다. 상자 · 바닥은 맞은 면(밖 법선 @p normal)에 붙이고, 몸(@p bodyID 가 0 이 아님)은 탄 방향 @p direction 뒤,
             *        없으면 아래의 @p reach 안 움직이지 않는 면에 튄다(데칼은 투영이라 움직이는 몸 위에서 미끄러진다 — `HitDecalComponent::findSurface` 와 같은 면 찾기).
             *        면 법선이 없으면 오류를 한 번 남기고 세우지 않는다(폴백 없음). 몸 뒤 · 아래에 면이 없으면(허공) 조용히 세우지 않는다.
             */
            static void placeHitDecal( GameObjectManager& manager, const SurfaceReactionDef& reaction, const float3& point, const float3& normal, uint64 bodyID, const float3& direction,
                                       float32 reach )
            {
                float3 surfacePoint  = point;
                float3 surfaceNormal = normal;
                if ( bodyID != 0 )
                {
                    HitInfo hit;
                    hit._point     = point;
                    hit._direction = direction;
                    CharacterRayHit surface;
                    if ( HitDecalComponent::findSurface( manager, hit, reach, bodyID, surface ) == false )
                        return;
                    surfacePoint  = surface._point;
                    surfaceNormal = surface._normal;
                }
                if ( surfaceNormal.getLengthSquared() <= MathUtil::kEpsilon )
                {
                    SW_LOG_ERROR_ONCE_ID( "ShooterPlayer.HitNormalMissing", "[Shooter] shot hit at (%#, %#, %#) has no surface normal - the hit decal is not placed", surfacePoint._x, surfacePoint._y,
                                          surfacePoint._z );
                    return;
                }
                manager.getSubsystem<SurfaceReactionSubsystem>().spawnDecal( reaction, surfacePoint, surfaceNormal );
            }

            /** @brief 같은 오브젝트에서 컴포넌트 이름이 @p pName 인 T 를 반환합니다. 없으면 nullptr 입니다. */
            template <typename T>
            static T* findNamed( const GameObject& owner, const utf8* pName )
            {
                const hashed_string name( pName );
                T*                  pFound = nullptr;
                owner.forEachComponentOfType<T>( [&name, &pFound]( T* pComponent )
                {
                    if ( pFound == nullptr && pComponent->getComponentName() == name )
                        pFound = pComponent;
                } );
                return pFound;
            }

            /** @brief 아이템의 외형에서 소켓 에셋을 가진 첫 부품의 소켓 에셋을 반환합니다(무기의 총구). 없으면 빈 이름입니다. */
            static hashed_string findItemSocketSet( const AppearanceDatabase& database, const hashed_string& itemID )
            {
                const ItemCatalog*   pItems  = database.getItemCatalog();
                const ItemDef*       pItem   = pItems != nullptr ? pItems->find( itemID ) : nullptr;
                const ItemVisualDef* pVisual = pItem != nullptr ? database.getVisuals().findVisual( pItem->_visualID ) : nullptr;
                if ( pVisual == nullptr )
                    return hashed_string{};
                for ( const AppearancePartDef& part : pVisual->_listPart )
                {
                    if ( part._socketSet.empty() == false )
                        return part._socketSet.key();
                }
                return hashed_string{};
            }

            /** @brief 물리 설정 표에서 레이어 이름의 질의 비트입니다. 표가 없거나 이름이 없으면 false 입니다. */
            [[nodiscard]] static bool findLayerMask( const GameObjectManager& manager, const hashed_string& layer, uint32& outMask )
            {
                const PhysicsSettings* pSettings  = manager.getSubsystem<ScenePhysicsSubsystem>().findSettings();
                const optional<uint8>  layerIndex = pSettings != nullptr ? pSettings->findLayerIndex( layer ) : optional<uint8>{};
                if ( layerIndex.has_value() == false )
                    return false;
                outMask = 1u << *layerIndex;
                return true;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    ShooterPlayerComponent::ShooterPlayerComponent()
        : _weaponSockets{}
        , _listPendingShot{}
        , _listPendingSwing{}
        , _listMeleeCurrent{}
        , _listMeleeHitTarget{}
        , _listPendingEffect{}
        , _listPendingTracer{}
        , _soundQueue{}
        , _body{}
        , _restore{}
        , _bodyMuzzle{ 0.0f, 0.0f, 0.0f }
        , _serverHealth{ 0.0f }
        , _hudViewModel{}
        , _bWeaponModelDirty{ SW_FALSE }
        , _bViewWeaponSynced{ SW_FALSE }
        , _bFlushScheduled{ SW_FALSE }
        , _bRoundJustRestarted{ SW_FALSE }
        , _bFirstPerson{ SW_TRUE }
        , _bViewModeDirty{ SW_TRUE }
        , _bBodyRequested{ SW_FALSE }
        , _bServerHealth{ SW_FALSE }
        , _bMeleeActive{ SW_FALSE }
        , _bBodyMuzzleFound{ SW_FALSE }
        , _bServerOut{ SW_FALSE }
        , _bOut{ SW_FALSE }
        , _bRemoteBody{ SW_FALSE }
        , _reserved{ 0 }
    {
        setCanEverTick( true );
    }

    ShooterPlayerComponent::~ShooterPlayerComponent() = default;

    optional<PawnControllerKind> ShooterPlayerComponent::findControllerKind() const
    {
        const GameObject* const        pOwner   = getOwner();
        const GameObjectManager* const pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        const PawnComponent* const     pPawn    = pOwner != nullptr ? pOwner->getComponent<PawnComponent>() : nullptr;
        if ( pPawn == nullptr || pManager == nullptr )
            return nullopt;
        return ControlSystem::findControllerKind( *pManager, *pPawn );
    }

    void ShooterPlayerComponent::copySetup( const ShooterPlayerComponent& source, const float3& spawnPosition )
    {
        linkGameMode( source.getGameMode() );
        _spawnPosition            = spawnPosition;
        _bodyPrefab               = source._bodyPrefab;
        _listWeaponID             = source._listWeaponID;
        _eyeHeight                = source._eyeHeight;
        _maxHealth                = source._maxHealth;
        _regenDelaySeconds        = source._regenDelaySeconds;
        _regenPerSecond           = source._regenPerSecond;
        _downSeconds              = source._downSeconds;
        _hitboxLayer              = source._hitboxLayer;
        _shotImpulse              = source._shotImpulse;
        _meleeDamage              = source._meleeDamage;
        _meleeImpulse             = source._meleeImpulse;
        _meleeReach               = source._meleeReach;
        _meleeRadius              = source._meleeRadius;
        _meleeArc                 = source._meleeArc;
        _meleeDurationSeconds     = source._meleeDurationSeconds;
        _hitEffectLifetimeSeconds = source._hitEffectLifetimeSeconds;
        _bodyDecalReach           = source._bodyDecalReach;
        _tracerLifetimeSeconds    = source._tracerLifetimeSeconds;
        _muzzleFlashColor         = source._muzzleFlashColor;
        _landSound                = source._landSound;
        _hitEnemySound            = source._hitEnemySound;
        _hitCoverSound            = source._hitCoverSound;
        _bRemoteBody              = SW_TRUE;
        _bFirstPerson             = SW_FALSE;
        _bViewWeaponSynced        = SW_TRUE; // 손에 든 1인칭 총이 없다
    }

    void ShooterPlayerComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        // 데이터(무기 정의 · 체력 설정)를 들이고 첫 값(장전 · 가득 찬 체력)을 둔 뒤 받은 상태를 연다. 받은 플레이어(리플레이 키 · 세이브)는 연 값이 첫 값을 덮어
        // 탄약 · 쿨다운 · 퍼짐 난수 · 체력을 읽은 값에서 잇는다. 시작 자리 · 시작 시점은 새 판에서만 둔다.
        if ( equipWeapons() == false )
        {
            setCanEverTick( false ); // 무기 데이터가 틀리면 플레이어가 서지 않는다 — 이유는 equipWeapons 가 남겼다
            return;
        }
        HealthRules settings;
        settings._maxHealth               = _maxHealth;
        settings._healthRegenDelaySeconds = _regenDelaySeconds;
        settings._healthRegenRate         = _regenPerSecond;
        if ( _healthMachine.initialize( settings ) == false )
        {
            setCanEverTick( false ); // 체력 설정이 범위 밖이면 플레이어가 서지 않는다 — 이유는 HealthStateMachine 가 남겼다
            return;
        }
        _weaponIndex           = 0;
        _downTimer             = 0.0f;
        const bool bFreshSpawn = _restore.open( *this ) == GameStateInitResult::Fresh;
        if ( bFreshSpawn == false && _weaponIndex >= kWeaponCount )
        {
            SW_LOG_ERROR_ID( "ShooterPlayer.RestoredWeaponSlotOutOfRange", "[Shooter] the restored weapon slot %# is not one of the %# slots - the player does not stand", _weaponIndex, kWeaponCount );
            setCanEverTick( false );
            return;
        }
        GameObject*                   pOwner    = getOwner();
        FirstPersonCameraComponent*   pCamera   = pOwner != nullptr ? pOwner->getComponent<FirstPersonCameraComponent>() : nullptr;
        ShooterBodyMovementComponent* pMovement = findMovement();
        if ( pMovement == nullptr )
            SW_LOG_ERROR_ID( "ShooterPlayer.PlayerObjectNoShooterBodyMovementComponent", "[Shooter] the player object has no ShooterBodyMovementComponent - the player cannot move" );
        else if ( bFreshSpawn )
            pMovement->teleport( AbsolutePosition{ _spawnPosition } );
        if ( pCamera != nullptr )
        {
            if ( bFreshSpawn )
                pCamera->setAngles( 0.0f, 0.0f );
            pCamera->setEyePosition( getEyePosition() );
        }
        _bWeaponModelDirty = SW_TRUE;
        _bViewModeDirty    = SW_TRUE;
        _bBodyRequested    = SW_TRUE;
        scheduleFlush();
        SW_LOG_INFO_ID( "ShooterPlayer.ArenaReadyWASDMove", "[Shooter] arena is ready - WASD move, mouse look, LMB fire, R reload, 1/2/3 or Q/E weapons, Space jump, Shift sprint, C camera, Esc mouse" );
    }

    void ShooterPlayerComponent::onEndPlay()
    {
        GameObject*          pHUDOwner = getOwner();
        IHUDViewModelBinder* pBinder   = game::findSubsystem<IHUDViewModelBinder>();
        const bool           bBound    = pBinder != nullptr && _hudViewModel != nullptr;
        if ( pHUDOwner != nullptr && bBound )
            (void)pBinder->bindHUDViewModel( *pHUDOwner, nullptr ); // 뷰모델은 이 컴포넌트와 함께 사라진다 — HUD 에서 먼저 뗀다
        despawnViews();
        _restore.close();
        Component::onEndPlay();
    }

    void ShooterPlayerComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
        // 몸 이동은 자기 코덱이 없고 오브젝트 상태도 그 상태 칸을 싣지 않는다(상태 바이트 뿌리) — 적처럼 주인의 바이트에 함께 싣는다.
        ShooterBodyMovementComponent* pMovement = findMovement();
        if ( pMovement != nullptr )
            io.reflected( *pMovement );
    }

    void ShooterPlayerComponent::despawnViews()
    {
        GameObject*        pOwner   = getOwner();
        GameObjectManager* pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        if ( pManager != nullptr )
            destroyBodyObject( *pManager, _body );
        _body             = GameObjectHandle{};
        _bodyEyeHeight    = 0.0f;
        _bodyLegLift      = 0.0f;
        _bBodyMuzzleFound = SW_FALSE;
        _bBodyRequested   = SW_TRUE;
    }

    void ShooterPlayerComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _bRoundJustRestarted                                  = SW_FALSE;
        GameObject*                     pOwner                = getOwner();
        FirstPersonCameraComponent*     pCamera               = pOwner != nullptr ? pOwner->getComponent<FirstPersonCameraComponent>() : nullptr;
        const ShooterGameModeComponent* pGameMode             = findGameMode<ShooterGameModeComponent>();
        const bool                      bMissingCameraContext = pCamera == nullptr || pGameMode == nullptr || context.getDeltaTime().count() <= 0.0f;
        if ( bMissingCameraContext )
            return;
        const GameSeconds stepTime{ MathUtil::min( context.getDeltaTime().count(), 0.1f ) }; // 긴 프레임을 자른 게임 시간
        const float32     step = stepTime.count();

        // 시점 카메라의 프리셋(1인칭, 3인칭, 궤도, CCTV)이 바뀌면 틱이 끝난 뒤 가시성을 맞춘다.
        const bool bFirstPerson = queryFirstPerson();
        if ( bFirstPerson != ( _bFirstPerson == SW_TRUE ) )
        {
            _bFirstPerson   = bFirstPerson ? SW_TRUE : SW_FALSE;
            _bViewModeDirty = SW_TRUE;
        }
        // 몸(같은 그룹에서 틱하는 남의 오브젝트)의 값은 틱 뒤에 사본으로 받는다 — 이 틱은 지난 프레임의 사본을 쓴다(`refreshBodySnapshot`).
        context.deferPostTickOnComponent( *this, []( ShooterPlayerComponent& player )
        { player.refreshBodySnapshot(); } );

        ShooterBodyMovementComponent* pMovement  = findMovement();
        const bool                    bNetDriven = pMovement != nullptr && pMovement->isNetDriven(); // 무기 · 발동은 네트 걸음이 한다(`stepNetCommand`)
        if ( bNetDriven == false )
            advanceWeapons( stepTime );
        _healthMachine.update( stepTime );
        _timeSinceShot += step;
        (void)_hitMarkerTimer.update( stepTime );
        if ( _healthMachine.isAlive() == false )
        {
            // 쓰러짐 클립이 도는 동안 멈춰 있다가 판을 처음부터 다시 시작한다.
            _downTimer += step;
            pCamera->setEyePosition( getEyePosition() );
            scheduleFlush(); // HUD 갱신을 예약한다. 쓰러짐 클립이 끝나면 판도 다시 시작한다.
            return;
        }

        // 조종자(사람 또는 자동 플레이 AI)가 틱 앞에 폰에 넣은 의도만 읽는다. 조종자가 없으면 의도는 0 이다(서 있는다).
        const bool           bStill = bNetDriven || ( pMovement != nullptr && pMovement->isSuspended() );
        const PawnComponent* pPawn  = bStill ? nullptr : pOwner->getComponent<PawnComponent>();
        if ( pMovement != nullptr && pMovement->stepMovement( pGameMode->getBoxes(), pGameMode->getFloorSteps(), step ) )
            _soundQueue.queueEvent( _landSound );
        if ( pPawn != nullptr )
            runIntent( *pGameMode, *pCamera, *pPawn, pPawn->getIntent(), step, 0u );

        _lookYaw = pCamera->getLook().getYaw();
        pCamera->setEyePosition( getEyePosition() );
        _arrWeapon[_weaponIndex].queueSound( _soundQueue ); // 무기 표의 소리 — 플레이어 자신의 총이라 2D 다
        // HUD 는 틱이 끝난 뒤 넣는다(위젯은 게임 스레드만 고친다). 탄약, 체력, 맞음 표시가 거의 매 프레임 바뀐다.
        scheduleFlush();
    }

    void ShooterPlayerComponent::advanceWeapons( GameSeconds frameTime )
    {
        for ( WeaponState& weapon : _arrWeapon )
        {
            weapon.update( frameTime );
        }
    }

    void ShooterPlayerComponent::runIntent( const ShooterGameModeComponent& gameMode, FirstPersonCameraComponent& camera, const PawnComponent& pawn, const ControlIntent& intent, float32 step, uint32 commandTick )
    {
        using Internal = ShooterPlayerComponentInternal;
        applyWeaponIntent( pawn, intent );
        // 발동은 사건마다 누른 순간의 시선 · 보던 시각으로 쏜다(서브틱). 누르고 있는 연사는 이 의도의 시선 · 시각이다.
        const optional<int32> fireButton  = pawn.findButton( hashed_string( Internal::kFireButton ) );
        const optional<int32> meleeButton = pawn.findButton( hashed_string( Internal::kMeleeButton ) );
        bool                  bPressed    = false;
        bool                  bMelee      = false;
        for ( const ControlTrigger& trigger : intent._listTrigger )
        {
            bMelee = bMelee || ( meleeButton.has_value() && trigger.getButton() == *meleeButton );
            if ( fireButton.has_value() == false || trigger.getButton() != *fireButton )
                continue;
            bPressed = true;
            fireWeapon( gameMode, camera, OrientationUtil::computeLookDirection( trigger.getYaw(), trigger.getPitch() ), trigger.getViewTick(), true );
        }
        if ( bPressed == false && intent.isDown( fireButton ) )
            fireWeapon( gameMode, camera, OrientationUtil::computeLookDirection( intent._controlYaw, intent._controlPitch ), intent._viewTick, false );
        if ( _bMeleeActive == SW_TRUE )
        {
            _meleeElapsed += step;
        }
        else if ( bMelee )
        {
            _bMeleeActive = SW_TRUE;
            _meleeElapsed = 0.0f;
            _listMeleePrevious.clear();
            _listMeleeHitTarget.clear();
        }
        if ( _bMeleeActive == SW_FALSE )
            return;
        PendingSwing& swing = _listPendingSwing.emplace_back();
        swing._viewTick     = intent._viewTick;
        swing._eye          = computeAimOrigin();
        swing._yaw          = intent._controlYaw;
        swing._pitch        = intent._controlPitch;
        swing._fraction     = MathUtil::min( _meleeElapsed / _meleeDurationSeconds.toSecondsFloat32(), 1.0f );
        swing._step         = commandTick;
        if ( swing._fraction >= 1.0f )
            _bMeleeActive = SW_FALSE;
    }

    void ShooterPlayerComponent::stepNetCommand( GameObjectManager& manager, const ControlIntent& intent, StepSeconds commandStep, uint32 commandTick )
    {
        const float32                   step      = commandStep.count();
        const GameObject*               pOwner    = getOwner();
        FirstPersonCameraComponent*     pCamera   = pOwner != nullptr ? getOwner()->getComponent<FirstPersonCameraComponent>() : nullptr;
        const PawnComponent*            pPawn     = pOwner != nullptr ? pOwner->getComponent<PawnComponent>() : nullptr;
        const ShooterGameModeComponent* pGameMode = findGameMode<ShooterGameModeComponent>();
        advanceWeapons( commandStep );
        const bool bIdle = pCamera == nullptr || pPawn == nullptr || pGameMode == nullptr || isAlive() == false || isServerDown();
        if ( bIdle )
            return;
        runIntent( *pGameMode, *pCamera, *pPawn, intent, step, commandTick );
        resolveShots( manager );
        resolveMelee( manager );
        pCamera->setEyePosition( getEyePosition() ); // 걸음 뒤의 자리로 이번 프레임을 그린다
    }

    void ShooterPlayerComponent::takeDamage( float32 amount )
    {
        if ( _bRoundJustRestarted == SW_TRUE || _healthMachine.isAlive() == false )
            return;
        const HealthDamageResult  result    = _healthMachine.applyDamage( amount );
        GameObject*               pOwner    = getOwner();
        const GameObjectManager*  pManager  = pOwner != nullptr ? pOwner->getManager() : nullptr;
        const GameObject*         pObject   = pManager != nullptr ? pManager->resolveGameObject( getGameMode() ) : nullptr;
        ShooterGameModeComponent* pGameMode = pObject != nullptr ? pObject->getComponent<ShooterGameModeComponent>() : nullptr;
        if ( result._bIgnored == SW_TRUE )
            return;
        ++_hitReactionCount;
        if ( pGameMode != nullptr )
            pGameMode->reportPlayerDamage( amount );
        if ( result._bDied == SW_FALSE )
            return;
        _downTimer = 0.0f;
        if ( pGameMode != nullptr )
        {
            SW_LOG_INFO_ID( "ShooterPlayer.YouOverrunWaveAfter", "[Shooter] you were overrun on wave %# after %# kills - starting over", pGameMode->getWave(), pGameMode->getKillCount() );
            TelemetrySubsystem* pTelemetry = game::findSubsystem<TelemetrySubsystem>();
            if ( pTelemetry != nullptr )
            {
                TelemetryEvent roundEnded( "progression.roundEnded" );
                roundEnded.setInt( "wave", pGameMode->getWave() ).setInt( "kills", pGameMode->getKillCount() );
                roundEnded.setFloat( "seconds", static_cast<float64>( pGameMode->getPacingDirector().getTime() ) );
                roundEnded.setFloat( "accuracy", _shotCount > 0u ? static_cast<float64>( _hitCount ) / static_cast<float64>( _shotCount ) : 0.0 );
                (void)pTelemetry->record( roundEnded );
            }
        }
    }

    void ShooterPlayerComponent::applyServerReport( uint32 confirmedHitCount, uint32 killCount, float32 health, bool bOut )
    {
        _serverHealth    = health;
        _serverKillCount = killCount;
        _bServerHealth   = SW_TRUE;
        _bServerOut      = bOut ? SW_TRUE : SW_FALSE;
        if ( confirmedHitCount <= _hitCount )
            return;
        _hitCount = confirmedHitCount;
        _hitMarkerTimer.start( ShooterPlayerComponentInternal::kHitMarkerDuration );
        _soundQueue.queueEvent( _hitEnemySound );
    }

    void ShooterPlayerComponent::recordMeleeHit()
    {
        ++_hitCount;
        _hitMarkerTimer.start( ShooterPlayerComponentInternal::kHitMarkerDuration );
        _soundQueue.queueEvent( _hitEnemySound );
    }

    void ShooterPlayerComponent::addWaveAmmo()
    {
        for ( WeaponState& weapon : _arrWeapon )
        {
            weapon.addReserveAmmo( weapon.getDef()._magazineSize * 2 );
        }
    }

    void ShooterPlayerComponent::restoreHealth( float32 amount )
    {
        (void)_healthMachine.heal( MathUtil::max( 0.0f, amount ) );
    }

    float32 ShooterPlayerComponent::computeAmmoShortage() const
    {
        const WeaponState& weapon   = _arrWeapon[_weaponIndex];
        const float32      wanted   = static_cast<float32>( MathUtil::max( 1, weapon.getDef()._magazineSize * 4 ) );
        const float32      carrying = static_cast<float32>( weapon.getMagazineAmmo() + weapon.getReserveAmmo() );
        return MathUtil::clamp( 1.0f - carrying / wanted, 0.0f, 1.0f );
    }

    float32 ShooterPlayerComponent::chooseEyeHeight( float32 settingHeight, float32 bodyEyeHeight, float32 bodyLegLift, bool bNetDriven )
    {
        return bNetDriven || bodyEyeHeight <= 0.0f ? settingHeight : bodyEyeHeight + bodyLegLift;
    }

    float32 ShooterPlayerComponent::computeEyeHeight() const
    {
        const ShooterBodyMovementComponent* pMovement = findMovement();
        return chooseEyeHeight( _eyeHeight, _bodyEyeHeight, _bodyLegLift, pMovement != nullptr && pMovement->isNetDriven() );
    }

    float3 ShooterPlayerComponent::computeAimOrigin() const
    {
        const GameObjectManager* const pManager = getOwner() != nullptr ? getOwner()->getManager() : nullptr;
        const AbsolutePosition         eye      = getFeetPosition() + float3{ 0.0f, computeEyeHeight(), 0.0f };
        return pManager != nullptr ? pManager->getWorldOrigin().toLocal( eye ) : eye._value;
    }

    float3 ShooterPlayerComponent::getEyePosition() const
    {
        const GameObjectManager* const pManager = getOwner() != nullptr ? getOwner()->getManager() : nullptr;
        const AbsolutePosition         eye      = getDisplayFeetPosition() + float3{ 0.0f, computeEyeHeight(), 0.0f };
        return pManager != nullptr ? pManager->getWorldOrigin().toLocal( eye ) : eye._value;
    }

    AbsolutePosition ShooterPlayerComponent::getFeetPosition() const
    {
        const ShooterBodyMovementComponent* pMovement = findMovement();
        return pMovement != nullptr ? pMovement->getFeetPosition() : AbsolutePosition{ _spawnPosition };
    }

    AbsolutePosition ShooterPlayerComponent::getDisplayFeetPosition() const
    {
        const ShooterBodyMovementComponent* pMovement = findMovement();
        return pMovement != nullptr ? pMovement->getDisplayFeetPosition() : AbsolutePosition{ _spawnPosition };
    }

    float3 ShooterPlayerComponent::getMoveVelocity() const
    {
        const ShooterBodyMovementComponent* pMovement = findMovement();
        return pMovement != nullptr ? pMovement->getMoveVelocity() : float3{ 0.0f, 0.0f, 0.0f };
    }

    bool ShooterPlayerComponent::isOnGround() const
    {
        const ShooterBodyMovementComponent* pMovement = findMovement();
        return pMovement == nullptr || pMovement->isOnGround();
    }

    ShooterBodyMovementComponent* ShooterPlayerComponent::findMovement() const
    {
        const GameObject* pOwner = getOwner();
        return pOwner != nullptr ? pOwner->getComponent<ShooterBodyMovementComponent>() : nullptr;
    }

    hashed_string ShooterPlayerComponent::getWeaponItem( int32 weaponIndex ) const
    {
        const bool bInRange = 0 <= weaponIndex && weaponIndex < kWeaponCount;
        return bInRange ? _arrWeapon[weaponIndex].getDef()._itemID.key() : hashed_string{};
    }

    // ------------------------------------------------------------------------------
    // 입력, 이동, 사격(DuringPhysics, 자기 오브젝트)
    // ------------------------------------------------------------------------------
    bool ShooterPlayerComponent::equipWeapons()
    {
        const WeaponCatalog*     pCatalog     = game::findSubsystem<const WeaponCatalog>();
        const ProjectileCatalog* pProjectiles = game::findSubsystem<const ProjectileCatalog>();
        if ( pCatalog == nullptr || pProjectiles == nullptr )
        {
            SW_LOG_ERROR_ID( "ShooterPlayer.NoWeaponCatalogGameService", "[Shooter] no WeaponCatalog or ProjectileCatalog game service - the player cannot be armed" );
            return false;
        }
        const size_t slotCount = static_cast<size_t>( kWeaponCount );
        if ( _listWeaponID.size() != slotCount )
        {
            SW_LOG_ERROR_ID( "ShooterPlayer.PlayerNeedsWeaponIds", "[Shooter] the player needs %# weapon ids (has %#) - the player cannot be armed", kWeaponCount,
                             static_cast<uint32>( _listWeaponID.size() ) );
            return false;
        }
        bool bArmed = true;
        for ( int32 weaponIndex = 0; weaponIndex < kWeaponCount; ++weaponIndex )
        {
            const CatalogKey<WeaponDef>& weaponID = _listWeaponID[static_cast<size_t>( weaponIndex )];
            const WeaponDef*             pDef     = pCatalog->find( weaponID.key() );
            if ( pDef == nullptr )
            {
                SW_LOG_ERROR_ID( "ShooterPlayer.WeaponSlotNamesWhich", "[Shooter] weapon slot %# names '%#', which is not in the weapon catalog", weaponIndex + 1, weaponID.c_str() );
                bArmed = false;
                continue;
            }
            if ( pDef->_itemID.empty() )
            {
                SW_LOG_ERROR_ID( "ShooterPlayer.WeaponNoItemWeapon", "[Shooter] weapon '%#' has no item in the weapon catalog - its name and look come from the item", weaponID.c_str() );
                bArmed = false;
                continue;
            }
            // 기본 탄과 받음은 게임이 기동할 때 봤다(`WeaponCatalog::validateProjectiles`). 여기서 틀리면 그 슬롯이 서지 않는다.
            // 받은 상태는 장전 뒤에 열려 탄약 · 쿨다운 · 퍼짐 난수를 덮는다(정의 · 탄은 지금 데이터 그대로다).
            const ProjectileDef* pProjectile = pProjectiles->find( pDef->_projectileID.key() );
            const bool           bEquipped   = pProjectile != nullptr && _arrWeapon[weaponIndex].equip( *pDef, *pProjectile, pDef->_maxReserveAmmo / 2,
                                                                                                        WorldSeed::makeForWorld( *this, 0x51ed270bu + static_cast<uint32>( weaponIndex ) ) );
            bArmed                           = bArmed && bEquipped;
        }
        return bArmed;
    }

    bool ShooterPlayerComponent::loadProjectile( const hashed_string& projectileID )
    {
        const ProjectileCatalog* pProjectiles = game::findSubsystem<const ProjectileCatalog>();
        WeaponState&             weapon       = _arrWeapon[_weaponIndex];
        const hashed_string&     wanted       = projectileID.empty() ? weapon.getDef()._projectileID.key() : projectileID;
        const ProjectileDef*     pProjectile  = pProjectiles != nullptr ? pProjectiles->find( wanted ) : nullptr;
        if ( pProjectile == nullptr )
        {
            SW_LOG_ERROR_ID( "ShooterPlayer.ProjectileUnknown", "[Shooter] projectile '%#' is not in the projectile catalog", wanted.c_str() );
            return false;
        }
        return weapon.loadProjectile( *pProjectile, {} ); // 부착물은 아직 없다 — 장전만 바꾼다
    }

    int32 ShooterPlayerComponent::chooseWeaponSlot( const PawnComponent& pawn, const ControlIntent& intent, int32 currentSlot )
    {
        using Internal   = ShooterPlayerComponentInternal;
        int32 nextWeapon = currentSlot;
        for ( int32 weaponIndex = 0; weaponIndex < kWeaponCount; ++weaponIndex )
        {
            if ( intent.wasTriggered( pawn.findButton( hashed_string( Internal::kArrWeaponAction[weaponIndex] ) ) ) )
                nextWeapon = weaponIndex;
        }
        // SwitchWeapon 은 축(Q는 -1, E는 +1)이라 버튼으로는 "발동"만 온다. 방향은 같은 이름의 아날로그 부호가 정한다.
        const hashed_string   switchName( Internal::kSwitchWeaponButton );
        const optional<int32> analogIndex            = pawn.findAnalog( switchName );
        const bool            bWeaponSwitchRequested = intent.wasTriggered( pawn.findButton( switchName ) ) && analogIndex.has_value() && 0 <= *analogIndex &&
                                          *analogIndex < ControlIntent::kAnalogCount;
        if ( bWeaponSwitchRequested )
        {
            const float32 direction = intent._arrAnalog[*analogIndex];
            if ( direction > 0.0f )
                nextWeapon = ( currentSlot + 1 ) % kWeaponCount;
            else if ( direction < 0.0f )
                nextWeapon = ( currentSlot + kWeaponCount - 1 ) % kWeaponCount;
        }
        return nextWeapon;
    }

    void ShooterPlayerComponent::applyWeaponIntent( const PawnComponent& pawn, const ControlIntent& intent )
    {
        switchWeapon( chooseWeaponSlot( pawn, intent, _weaponIndex ) );
        if ( intent.wasTriggered( pawn.findButton( hashed_string( ShooterPlayerComponentInternal::kReloadButton ) ) ) && _arrWeapon[_weaponIndex].startReload() )
            SW_LOG_INFO_ID( "ShooterPlayer.Reloading", "[Shooter] reloading %#", _arrWeapon[_weaponIndex].getDef()._name.c_str() );
    }

    void ShooterPlayerComponent::fireWeapon( const ShooterGameModeComponent& gameMode, FirstPersonCameraComponent& camera, const float3& aimDirection, ControlViewTick viewTick, bool bJustPressed )
    {
        WeaponState& weapon = _arrWeapon[_weaponIndex];
        Ray          aim;
        aim._origin    = computeAimOrigin();
        aim._direction = aimDirection;
        WeaponShot             shot;
        const WeaponFireResult result = weapon.pullTrigger( aim, bJustPressed, shot );
        if ( result == WeaponFireResult::EmptyMagazine )
            SW_LOG_INFO_ID( "ShooterPlayer.EmptyReloadingReserve", "[Shooter] %# empty - reloading (%# in reserve)", weapon.getDef()._name.c_str(), weapon.getReserveAmmo() );
        else if ( result == WeaponFireResult::OutOfAmmo && bJustPressed )
            SW_LOG_INFO_ID( "ShooterPlayer.OutAmmoSwitchWeapons", "[Shooter] %# is out of ammo - switch weapons", weapon.getDef()._name.c_str() );
        if ( result != WeaponFireResult::Fired )
            return;

        ++_shotCount;
        _timeSinceShot = 0.0f;
        float3     muzzle;
        const bool bHasMuzzle = _bRemoteBody == SW_FALSE && findMuzzlePosition( muzzle ); // 서버가 세운 몸은 보는 화면이 없다
        // 총구 섬광은 총구에 잠깐 빛나는 구다. 총구가 없으면(오류를 남겼다) 섬광 · 탄도선 없이 판정만 한다.
        if ( bHasMuzzle )
        {
            EffectRequest flash;
            flash._position        = muzzle;
            flash._size            = _bFirstPerson == SW_TRUE ? 0.05f : 0.12f;
            flash._color           = _muzzleFlashColor;
            flash._lifetimeSeconds = ShooterPlayerComponentInternal::kMuzzleFlashLifetimeSeconds;
            _listPendingEffect.push_back( flash );
        }
        // 판정은 눈에서 한다. 상자 · 바닥까지는 여기서 재고, 적(물리 히트박스)은 틱이 끝난 뒤 그 거리 안에서 묻는다(resolveShots).
        const ResolvedShot& loaded = weapon.getShot();
        for ( const Ray& ray : shot._listRay )
        {
            PendingShot pending;
            pending._ray           = ray;
            pending._muzzle        = muzzle;
            pending._projectileID  = loaded._projectileID;
            pending._tracerColor   = loaded._tracerColor;
            pending._tracerWidth   = loaded._tracerWidth;
            pending._coverDistance = traceCover( gameMode, ray, pending._coverNormal );
            pending._range         = loaded._range;
            pending._damage        = loaded._damage;
            pending._pierceCount   = loaded._pierceCount;
            pending._volley        = _shotCount;
            pending._viewTick      = viewTick;
            pending._bHasMuzzle    = bHasMuzzle;
            _listPendingShot.push_back( pending );
        }
        // 반동은 위로 튀고 옆으로 살짝 흔든다.
        const float32 kick = weapon.getDef()._recoilPitch.radians();
        camera.addRecoil( kick, kick * 0.25f * ( ( _shotCount % 2u ) == 0u ? 1.0f : -1.0f ) );
    }

    float32 ShooterPlayerComponent::traceCover( const ShooterGameModeComponent& gameMode, const Ray& ray, float3& outNormal ) const
    {
        float32 nearest     = _arrWeapon[_weaponIndex].getShot()._range;
        Ray     absoluteRay = ray; // 막는 상자 · 바닥은 절대 자리다
        absoluteRay._origin = gameMode.getOwner()->getManager()->getWorldOrigin().toAbsolute( ray._origin );
        outNormal           = float3{};
        for ( const ShooterArenaBox& box : gameMode.getBoxes() )
        {
            float32 distance = 0.0f;
            float3  normal{};
            if ( box.intersectRay( absoluteRay, nearest, distance, normal ) && distance < nearest )
            {
                nearest   = distance;
                outNormal = normal; // 돌린 상자면 돌린 면의 법선이다
            }
        }
        // 바닥
        if ( ray._direction._y < -MathUtil::kLooseEpsilon )
        {
            const float32 floorDistance = -absoluteRay._origin._y / ray._direction._y;
            if ( floorDistance < nearest )
            {
                nearest   = floorDistance;
                outNormal = float3{ 0.0f, 1.0f, 0.0f };
            }
        }
        return nearest;
    }

    void ShooterPlayerComponent::resolveShots( GameObjectManager& manager )
    {
        using Internal = ShooterPlayerComponentInternal;
        if ( _listPendingShot.empty() )
            return;
        uint32     hitboxMask = 0;
        const bool bHasMask   = Internal::findLayerMask( manager, _hitboxLayer, hitboxMask );
        if ( bHasMask == false )
            SW_LOG_ERROR_ID( "ShooterPlayer.HitboxLayerNotPhysics", "Hitbox layer '%#' is not in the physics settings - shots cannot hit enemies", _hitboxLayer.c_str() );
        GameObject*                              pOwner        = getOwner();
        const uint64                             ownerID       = pOwner != nullptr ? pOwner->getObjectID() : 0;
        const ProjectileCatalog*                 pProjectiles  = game::findSubsystem<const ProjectileCatalog>();
        const shared_ptr<const SurfaceKindTable> pSurfaceTable = SurfaceKindTable::findDefault(); // 못 읽으면 까닭을 남기고 탄착 섬광만 없다
        // 네트: 서버는 쏜 클라이언트가 보던 시각으로 되감아 정하고(랙 보정), 클라이언트는 탄도선 · 탄착만 예측한다 — 맞음을 전달하지 않는다.
        ShooterNetPawnComponent* pNetPawn   = findNetPawn( manager );
        const bool               bRewound   = pNetPawn != nullptr && pNetPawn->isServer();
        const bool               bPredicted = pNetPawn != nullptr && pNetPawn->isClient();
        KillcamComponent*        pKillcam   = KillcamComponent::findInScene( manager ); // 씬에 킬캠이 없으면 기록하지 않는다
        size_t                   shotHead   = 0;
        while ( shotHead < _listPendingShot.size() )
        {
            // 한 방아쇠(산탄은 광선 여럿)에 소리 · 맞음 수는 하나만 낸다. 적을 맞혔으면 쇳소리, 상자나 벽을 맞혔으면 나무 소리다.
            const uint32 volley    = _listPendingShot[shotHead]._volley;
            bool         bAnyHit   = false;
            bool         bHitCover = false;
            for ( ; shotHead < _listPendingShot.size() && _listPendingShot[shotHead]._volley == volley; ++shotHead )
            {
                const PendingShot&   shot        = _listPendingShot[shotHead];
                const ProjectileDef* pProjectile = pProjectiles != nullptr ? pProjectiles->find( shot._projectileID ) : nullptr;
                float32              distance    = shot._coverDistance;
                bool                 bHitBody    = false;
                float3               hitNormal   = shot._coverNormal; ///< 탄이 멈춘 면의 밖 법선(몸이면 히트박스 면, 아니면 상자 · 바닥 면)
                uint64               hitBodyID   = 0;                 ///< 탄이 멈춘 몸의 오브젝트(몸에 멈췄을 때만)
                // 관통: 맞은 적 바로 뒤에서 남은 선분을 다시 묻는다(언리얼 SweepMulti 처럼 한 발의 명중을 차례로 모은다). 관통 수가 다하면 그 몸에서 멈추고,
                // 더 맞을 적이 없으면 상자 · 바닥 · 사거리까지 간다. 명중은 킬캠 기록(판정 결과)으로도 남는다 — 연출은 다시 판정하지 않는다.
                KillcamShot record;
                record.begin( shot._ray._origin, shot._ray._direction, static_cast<float64>( _shotCount ) );
                Ray     segment     = shot._ray;
                float32 travelled   = 0.0f;
                uint64  ignoreID    = ownerID;
                int32   piercesLeft = shot._pierceCount;
                bool    bPierced    = false;
                for ( ;; )
                {
                    CharacterRayHit rayHit;
                    const float32   maxDistance = shot._coverDistance - travelled;
                    const bool      bRayHit     = bHasMask && maxDistance > 0.0f &&
                                         ( bRewound ? pNetPawn->raycastRewound( manager, *pOwner, segment, maxDistance, hitboxMask, ignoreID, shot._viewTick, rayHit )
                                                    : CharacterRayHit::raycast3D( manager, segment._origin, segment._direction, maxDistance, hitboxMask, ignoreID, rayHit ) );
                    ShooterEnemyComponent*  pEnemy  = bRayHit && rayHit._pObject != nullptr ? rayHit._pObject->getComponent<ShooterEnemyComponent>() : nullptr;
                    ShooterPlayerComponent* pVictim = bRewound && bRayHit && pEnemy == nullptr ? rayHit.findMutableObject( manager )->getComponent<ShooterPlayerComponent>() : nullptr; // 다른 플레이어는 되감은 캡슐로만 맞는다
                    if ( pEnemy == nullptr && pVictim == nullptr )
                    {
                        if ( bPierced )
                        {
                            // 꿰뚫은 뒤 더 맞을 적이 없다 — 탄은 막는 것까지 간다.
                            distance  = shot._coverDistance;
                            bHitBody  = false;
                            hitNormal = shot._coverNormal;
                        }
                        break;
                    }
                    const float32 hitDistance = travelled + rayHit._distance;
                    distance                  = hitDistance;
                    bHitBody                  = true;
                    hitNormal                 = rayHit._normal;
                    hitBodyID                 = rayHit._pObject->getObjectID();
                    KillcamHit killcamHit;
                    killcamHit._position = rayHit._point;
                    killcamHit._target   = rayHit._pObject->getHandle();
                    killcamHit._distance = hitDistance;
                    if ( pVictim != nullptr )
                    {
                        const bool bHitLanded = strikePlayer( *pVictim, shot._damage );
                        bAnyHit               = bAnyHit || bHitLanded;
                        killcamHit._bKilled   = bHitLanded && pVictim->isAlive() == false ? SW_TRUE : SW_FALSE;
                    }
                    else if ( bPredicted == false )
                    {
                        // 쓰러진 적(래그돌)도 맞고 밀린다 — 맞음 수 · 맞음 표시는 산 적만 센다.
                        const bool    bAlive = pEnemy->isAlive();
                        const HitInfo hit    = CharacterRayHit::makeHitInfo( rayHit, pOwner, shot._ray._direction, shot._damage, _shotImpulse );
                        CharacterRayHit::deliverHit( *rayHit.findMutableObject( manager ), hit );
                        bAnyHit             = bAnyHit || bAlive;
                        killcamHit._zone    = hit._zone;
                        killcamHit._bKilled = bAlive && pEnemy->isDead() ? SW_TRUE : SW_FALSE;
                        // 탄의 맞음 동작은 맞은 적의 태그 문맥으로 부른다(상태 이상 · 표시 같은 탄 고유 반응).
                        const GameObject* pEnemyObject  = pEnemy->getOwner();
                        const bool        bHasHitAction = pProjectile != nullptr && pEnemyObject != nullptr && pProjectile->_listHitAction.empty() == false;
                        if ( bHasHitAction )
                        {
                            ActionContext context;
                            context._world.set<SubjectTagsSlot>( &pEnemyObject->getTags() );
                            context._pOwner = this;
                            ProjectileDef::runHitActions( pProjectile->_listHitAction, context );
                        }
                    }
                    (void)record.addHit( killcamHit ); // 상한(`KillcamShot::kMaxHits`)을 넘는 명중은 연출에 싣지 않는다
                    if ( piercesLeft <= 0 )
                        break;
                    --piercesLeft;
                    bPierced                      = true;
                    constexpr float32 kPierceStep = 0.01f; // 맞은 면 바로 뒤에서 다시 묻는다(같은 몸은 ignoreID 로 건너뛴다)
                    segment._origin               = rayHit._point + shot._ray._direction * kPierceStep;
                    travelled                     = hitDistance + kPierceStep;
                    ignoreID                      = rayHit._pObject->getObjectID();
                }
                record.finish( shot._ray.getPoint( distance ) );
                if ( pKillcam != nullptr && record.getHits().empty() == false )
                    pKillcam->recordShot( record );
                const float3 end = shot._ray.getPoint( distance );
                // 탄도선은 총구에서 맞은 위치까지 이은 선이다. 색 · 두께는 탄의 궤적이다. 1인칭이면 시점 총의 총구라 총 앞에서 시작해 화면에 보인다.
                if ( shot._bHasMuzzle )
                {
                    _listPendingTracer.push_back( TracerRequest{ shot._tracerColor, shot._muzzle, end, shot._tracerWidth } );
                    _lastTracerWidth      = shot._tracerWidth;
                    _lastTracerStartAhead = ( shot._muzzle - shot._ray._origin ).dot( shot._ray._direction );
                }
                // 탄착 효과는 탄과 표면의 조합이다(표면 종류 표의 탄 맞음 줄). 표면 종류는 이 게임이 정한다: 적의 몸은 Flesh, 상자 · 바닥은 Default.
                // shortcut: 맞은 콜라이더의 물리 재질(SurfaceSample::resolveHit)이 아니라 몸 · 엄폐 둘로 묻는다 — 아레나 소품마다 재질을 적으면 그 재질로 바꾼다.
                const SurfaceKindDef* const pSurface =
                    pProjectile != nullptr && pSurfaceTable != nullptr ? pSurfaceTable->findKind( hashed_string( bHitBody ? kSurfaceBody : kSurfaceCover ) ) : nullptr;
                const SurfaceReactionDef* const pImpact = pSurface != nullptr ? pSurface->findReaction( SurfaceEvent::ProjectileHit, false, pProjectile->_tags ) : nullptr;
                if ( distance < shot._range && pImpact != nullptr )
                {
                    EffectRequest effect;
                    effect._position        = end;
                    effect._size            = pImpact->_effectSize;
                    effect._color           = pImpact->_effectColor;
                    effect._lifetimeSeconds = _hitEffectLifetimeSeconds;
                    _listPendingEffect.push_back( effect );
                    if ( pImpact->_decal.empty() == false )
                        Internal::placeHitDecal( manager, *pImpact, end, hitNormal, bHitBody ? hitBodyID : 0, shot._ray._direction, _bodyDecalReach );
                }
                if ( distance < shot._range )
                    bHitCover = bHitCover || ( bHitBody == false && manager.getWorldOrigin().toAbsolute( end )._y > 0.05f );
            }
            if ( bAnyHit )
            {
                ++_hitCount;
                _hitMarkerTimer.start( ShooterPlayerComponentInternal::kHitMarkerDuration );
                _soundQueue.queueEvent( _hitEnemySound );
            }
            else if ( bHitCover )
            {
                _soundQueue.queueEvent( _hitCoverSound );
            }
        }
        _listPendingShot.clear();
    }

    void ShooterPlayerComponent::resolveMelee( GameObjectManager& manager )
    {
        using Internal     = ShooterPlayerComponentInternal;
        GameObject* pOwner = getOwner();
        if ( _listPendingSwing.empty() || pOwner == nullptr )
            return;
        uint32 hitboxMask = 0;
        if ( Internal::findLayerMask( manager, _hitboxLayer, hitboxMask ) == false )
        {
            SW_LOG_ERROR_ID( "ShooterPlayer.MeleeHitboxLayerNotPhysics", "Hitbox layer '%#' is not in the physics settings - melee cannot hit enemies", _hitboxLayer.c_str() );
            _bMeleeActive = SW_FALSE;
            _listPendingSwing.clear();
            return;
        }
        ShooterNetPawnComponent* pNetPawn   = findNetPawn( manager );
        const bool               bPredicted = pNetPawn != nullptr && pNetPawn->isClient();
        for ( const PendingSwing& swing : _listPendingSwing )
        {
            // 칼날은 눈에서 시선 앞으로 뻗은 선이고, 창 동안 요로 호를 그린다. 시선은 서버 · 클라이언트가 같은 의도에서 온다.
            const float32 yaw     = swing._yaw + ( swing._fraction - 0.5f ) * _meleeArc.radians();
            const float3  forward = OrientationUtil::computeLookDirection( yaw, swing._pitch );
            MeleeHit::makeBlade( swing._eye + forward * ( _meleeReach * 0.25f ), swing._eye + forward * _meleeReach, Internal::kMeleeBladeSamples, _listMeleeCurrent );

            MeleeHitParams params;
            params._kind      = hashed_string( Internal::kMeleeButton );
            params._radius    = _meleeRadius;
            params._damage    = _meleeDamage;
            params._impulse   = _meleeImpulse;
            params._layerMask = hitboxMask;
            params._step      = swing._step;
            vector<MeleeHit> listHit;
            const uint32     hitCount = MeleeHit::sweep( *pOwner, _listMeleePrevious, _listMeleeCurrent, params, bPredicted ? MeleeHitAuthority::Predicted : MeleeHitAuthority::Authority, _listMeleeHitTarget, listHit );
            for ( const MeleeHit& hit : listHit )
            {
                // 예측이다 — 맞은 것을 서버에 주장하고 표시는 서버가 인정한 뒤에 낸다(`applyServerReport`).
                const GameObject*            pTarget = manager.resolveGameObject( hit._target );
                const ShooterEnemyComponent* pEnemy  = pTarget != nullptr ? pTarget->getComponent<ShooterEnemyComponent>() : nullptr;
                if ( bPredicted && pEnemy != nullptr )
                    pNetPawn->queueMeleeClaim( pEnemy->getNetObjectID(), swing._step );
            }
            bool bHitLanded = bPredicted == false && hitCount > 0;
            if ( pNetPawn != nullptr && pNetPawn->isServer() )
            {
                // 다른 플레이어는 히트박스가 없다 — 사격과 같은 되감은 캡슐로 판정한다. 창 하나에 한 번이다.
                vector<GameObjectHandle> listPlayer;
                pNetPawn->collectRewoundMelee( manager, *pOwner, _listMeleePrevious, _listMeleeCurrent, _meleeRadius, swing._viewTick, listPlayer );
                for ( const GameObjectHandle target : listPlayer )
                {
                    GameObject*             pTarget = manager.resolveGameObject( target );
                    ShooterPlayerComponent* pVictim = pTarget != nullptr ? pTarget->getComponent<ShooterPlayerComponent>() : nullptr;
                    if ( pVictim == nullptr || VectorUtil::contains( _listMeleeHitTarget, target ) )
                        continue;
                    _listMeleeHitTarget.push_back( target );
                    bHitLanded = strikePlayer( *pVictim, _meleeDamage ) || bHitLanded;
                }
            }
            if ( bHitLanded )
                recordMeleeHit();
            _listMeleePrevious.swap( _listMeleeCurrent );
        }
        _listPendingSwing.clear();
    }

    bool ShooterPlayerComponent::strikePlayer( ShooterPlayerComponent& inoutVictim, float32 damage )
    {
        if ( inoutVictim.isAlive() == false )
            return false;
        inoutVictim.takeDamage( damage );
        if ( inoutVictim.isAlive() == false )
            recordKill();
        return true;
    }

    bool ShooterPlayerComponent::findMuzzlePosition( float3& outMuzzle )
    {
        using Internal = ShooterPlayerComponentInternal;
        if ( _bFirstPerson == SW_FALSE )
        {
            // 몸이 든 무기는 외형의 소켓 이름 공간(슬롯 이름과 무기 소켓)으로 찾는다 — 몸은 남의 오브젝트라 틱 뒤에 받은 사본이다(`refreshBodySnapshot`).
            if ( _bBodyMuzzleFound == SW_FALSE )
            {
                SW_LOG_ERROR_ID( "ShooterPlayer.BodyMuzzleMissing", "[Shooter] the body has no '%#' socket for weapon '%#' - no tracer or muzzle flash", Internal::kBodyMuzzleSocket,
                                 getWeaponItem( _weaponIndex ).c_str() );
                return false;
            }
            outMuzzle = _bodyMuzzle;
            return true;
        }
        // 1인칭에서는 손에 든 총(카메라 자식)과 그 무기의 총구 소켓을 쓴다. 무기 외형(itemvisuals.xml)의 소켓 에셋이 Muzzle 을 가져야 한다.
        const GameObject*         pOwner      = getOwner();
        const MeshComponent*      pViewWeapon = pOwner != nullptr ? Internal::findNamed<MeshComponent>( *pOwner, Internal::kViewWeaponName ) : nullptr;
        const AppearanceDatabase* pDatabase   = game::findSubsystem<AppearanceDatabase>();
        const hashed_string       socketPath  = pDatabase != nullptr ? Internal::findItemSocketSet( *pDatabase, getWeaponItem( _weaponIndex ) ) : hashed_string{};
        const SocketSet*          pSockets    = socketPath.empty() ? nullptr : _weaponSockets.findSocketSet( socketPath );
        const SocketDef*          pMuzzle     = pSockets != nullptr ? pSockets->findSocket( hashed_string( Internal::kMuzzleSocket ) ) : nullptr;
        if ( pViewWeapon == nullptr || pMuzzle == nullptr )
        {
            SW_LOG_ERROR_ID( "ShooterPlayer.ViewMuzzleMissing", "[Shooter] first-person weapon '%#' has no '%#' socket (view weapon %#, socket set '%#') - no tracer or muzzle flash",
                             getWeaponItem( _weaponIndex ).c_str(), Internal::kMuzzleSocket, pViewWeapon != nullptr ? "found" : "missing", socketPath.c_str() );
            return false;
        }
        outMuzzle = ( pMuzzle->makeLocalTransform() * pViewWeapon->getWorldMatrix() ).getTranslation();
        return true;
    }

    void ShooterPlayerComponent::refreshBodySnapshot()
    {
        using Internal          = ShooterPlayerComponentInternal;
        const GameObject* pBody = findBodyObject();
        // 눈높이는 몸의 Eyes 소켓(바인드 포즈)이 정하고, 체형의 다리 길이가 몸을 올린 만큼 따라 오른다. 몸이 조립되기 전에는 속성 값을 쓴다.
        const CharacterAppearanceComponent* pAppearance = pBody != nullptr ? pBody->getComponent<CharacterAppearanceComponent>() : nullptr;
        if ( _bodyEyeHeight <= 0.0f )
        {
            float4x4 eyes;
            if ( pAppearance != nullptr && pAppearance->findBindSocketTransform( hashed_string( Internal::kEyesSocket ), eyes ) )
                _bodyEyeHeight = MathUtil::max( 0.5f, eyes.getTranslation()._y );
        }
        const optional<float32> legLift = Internal::readBodyLegLift( pBody );
        if ( legLift.has_value() )
            _bodyLegLift = *legLift;
        float4x4 muzzle;
        _bBodyMuzzleFound = pAppearance != nullptr && pAppearance->findSocketWorldTransform( hashed_string( Internal::kBodyMuzzleSocket ), muzzle ) ? SW_TRUE : SW_FALSE;
        if ( _bBodyMuzzleFound == SW_TRUE )
            _bodyMuzzle = muzzle.getTranslation();
    }

    void ShooterPlayerComponent::switchWeapon( int32 weaponIndex )
    {
        const bool bInvalidWeaponSwitch = weaponIndex == _weaponIndex || weaponIndex < 0 || weaponIndex >= kWeaponCount;
        if ( bInvalidWeaponSwitch )
            return;
        _weaponIndex       = weaponIndex;
        _bWeaponModelDirty = SW_TRUE;
        SW_LOG_INFO_ID( "Shooter.WeaponEquipped", "[Shooter] %# - %#/%#", _arrWeapon[weaponIndex].getDef()._name.c_str(), _arrWeapon[weaponIndex].getMagazineAmmo(),
                        _arrWeapon[weaponIndex].getReserveAmmo() );
    }

    bool ShooterPlayerComponent::queryFirstPerson() const
    {
        const GameObject*        pOwner   = getOwner();
        const GameObjectManager* pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        if ( pManager == nullptr )
            return true;
        if ( _bRemoteBody == SW_TRUE )
            return false;
        // 이 오브젝트를 따라가는 게임 카메라 디렉터(시점 카메라)의 프리셋 모드를 구한다.
        // 틱마다 묻는다. 씬 전체를 훑지 않고 등록된 디렉터만 본다. 이 오브젝트를 따라가는 디렉터는 하나다 — 둘이면 오류로 기본(1인칭)이다(등록 순서로 고르지 않는다).
        const GameObjectHandle         self            = pOwner->getHandle();
        const CameraDirectorComponent* pCameraDirector = pManager->getComponentRegistry().findUnique<CameraDirectorComponent>( [&self]( const CameraDirectorComponent& director )
        { return director.isPendingDestroy() == false && director.getTarget() == self; } );
        const CameraPresetDef*         pPreset         = pCameraDirector != nullptr ? pCameraDirector->getCatalog().find( pCameraDirector->getActivePresetID() ) : nullptr;
        return pPreset == nullptr || pPreset->_view._mode == CameraPresetMode::FirstPerson;
    }

    void ShooterPlayerComponent::updateHUD()
    {
        GameObject* pOwner = getOwner();
        if ( pOwner == nullptr || _bRemoteBody == SW_TRUE )
            return;
        // 값만 넣는다. 위젯은 HUD 문서의 바인딩이 연결한다(같은 값이면 알리지 않는다). 조준선은 1인칭에서만 보이고(다른 시점에서는 몸이 보인다),
        // 맞음 표시는 맞힌 직후 1인칭에서만 보인다. 무기 이름은 무기 테이블의 이름(원문)이 현지화 키이며, 글 위젯이 문화권에 맞게 해석한다.
        if ( _hudViewModel == nullptr )
            _hudViewModel = make_unique<ShooterHUDViewModel>();
        ShooterHUDViewModel* pViewModel = _hudViewModel.get();
        // HUD 는 클라이언트 전용이다 — 창구가 없으면(전용 서버) 값만 들고 보일 곳이 없다. 같은 뷰모델이면 거는 일은 아무것도 하지 않는다.
        if ( IHUDViewModelBinder* pBinder = game::findSubsystem<IHUDViewModelBinder>() )
            (void)pBinder->bindHUDViewModel( *pOwner, pViewModel );
        const bool bCrosshair = _bFirstPerson == SW_TRUE && _healthMachine.isAlive() && isServerDown() == false;
        pViewModel->setCrosshairShown( bCrosshair );
        pViewModel->setHitMarkerShown( bCrosshair && _hitMarkerTimer.isActive() );
        if ( _bServerHealth == SW_TRUE )
            pViewModel->setHealth( _serverHealth, _maxHealth > 0.0f ? _serverHealth / _maxHealth : 0.0f );
        else
            pViewModel->setHealth( _healthMachine.getHealth(), _healthMachine.getHealthRatio() );
        const WeaponState& weapon = getCurrentWeapon();
        pViewModel->setAmmo( weapon.getMagazineAmmo(), weapon.getReserveAmmo() );
        // 무기의 이름은 무기의 장비 아이템(무기 표의 item)의 이름 하나가 원본이고, 아이템 표의 원문이 현지화 키다. 두 줄(WeaponName · ItemName)이 같은 값을 읽는다.
        // 아이템 표가 없거나 아이템이 표에 없으면 이름 줄을 비운다.
        const AppearanceDatabase* pDatabase = game::findSubsystem<AppearanceDatabase>();
        const ItemCatalog*        pItems    = pDatabase != nullptr ? pDatabase->getItemCatalog() : nullptr;
        const ItemDef*            pItem     = pItems != nullptr ? pItems->find( getWeaponItem( _weaponIndex ) ) : nullptr;
        const string_view         itemName  = pItem != nullptr ? string_view( pItem->_name ) : string_view{};
        pViewModel->setWeaponName( itemName );
        pViewModel->setItemName( itemName );
    }

    void ShooterPlayerComponent::onWorldOriginShifted( const float3& delta )
    {
        Component::onWorldOriginShifted( delta );
        for ( float3& point : _listMeleePrevious )
        {
            point = point + delta; // 지난 프레임의 칼날은 씬 자리다
        }
    }

    void ShooterPlayerComponent::restartRound()
    {
        GameObject*               pOwner    = getOwner();
        GameObjectManager*        pManager  = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        GameObject*               pObject   = pManager != nullptr ? pManager->resolveGameObject( getGameMode() ) : nullptr;
        ShooterGameModeComponent* pGameMode = pObject != nullptr ? pObject->getComponent<ShooterGameModeComponent>() : nullptr;
        if ( pGameMode != nullptr )
            pGameMode->restartRound();
        resetMatch();
    }

    void ShooterPlayerComponent::resetMatch()
    {
        _killCount = 0;
        _downCount = 0;
        _bOut      = SW_FALSE;
        resetRound();
    }

    void ShooterPlayerComponent::finishDown( GameObjectManager& manager, ShooterGameModeComponent* pGameMode )
    {
        ShooterNetPawnComponent* const pNetPawn = findNetPawn( manager );
        if ( pNetPawn == nullptr || pNetPawn->isServer() == false )
        {
            if ( pGameMode == nullptr || pGameMode->requestMatchEnd( pGameMode->getKillCount() ) == false ) // 매치는 쓰러지면 끝난다 — 결과를 내고 돌아간다
                restartRound();
            return;
        }
        const bool bMatch = pGameMode != nullptr && pNetPawn->isMatchServer() && pNetPawn->hasController( *getOwner() );
        if ( bMatch )
        {
            ++_downCount;
            if ( _downCount >= pGameMode->getMatchDownLimit() )
            {
                _bOut = SW_TRUE; // 클라이언트가 이 표시를 보고 매치를 끝낸다 — 나갈 때까지 쓰러진 채다
                pNetPawn->reportMatchScore( *getOwner() );
                SW_LOG_INFO_ID( "ShooterPlayer.MatchOver", "[Shooter] the match of one player is over after %# downs and %# kills", _downCount, _killCount );
                return;
            }
        }
        // 매치 · 여럿이 두는 서버는 그 사람만 다시 태어난다 — 남은 사람의 적 · 처치 수는 그대로다. 혼자면 예전처럼 판을 다시 연다.
        const bool bAlone = pGameMode == nullptr || pGameMode->getPlayerViews().size() <= 1u;
        if ( bMatch == false && bAlone )
        {
            restartRound();
            return;
        }
        resetRound();
        SW_LOG_INFO_ID( "ShooterPlayer.BornAgain", "[Shooter] a player is born again with %# health (down %#)", getHealth(), _downCount );
    }

    ShooterNetPawnComponent* ShooterPlayerComponent::findNetPawn( GameObjectManager& manager ) const
    {
        const GameObject*               pGameModeObject = manager.resolveGameObject( getGameMode() );
        const ShooterGameModeComponent* pGameMode       = pGameModeObject != nullptr ? pGameModeObject->getComponent<ShooterGameModeComponent>() : nullptr;
        GameObject*                     pSession        = pGameMode != nullptr ? manager.resolveGameObject( pGameMode->getPlayer() ) : nullptr;
        return pSession != nullptr ? pSession->getComponent<ShooterNetPawnComponent>() : nullptr;
    }

    void ShooterPlayerComponent::resetRound()
    {
        _healthMachine.respawn();
        _downTimer                              = 0.0f;
        _bRoundJustRestarted                    = SW_TRUE;
        ShooterBodyMovementComponent* pMovement = findMovement();
        if ( pMovement != nullptr )
            pMovement->teleport( AbsolutePosition{ _spawnPosition } );
        for ( WeaponState& weapon : _arrWeapon )
        {
            weapon.addReserveAmmo( weapon.getDef()._maxReserveAmmo );
        }
        GameObject*                 pOwner  = getOwner();
        FirstPersonCameraComponent* pCamera = pOwner != nullptr ? pOwner->getComponent<FirstPersonCameraComponent>() : nullptr;
        if ( pCamera != nullptr )
        {
            pCamera->setAngles( 0.0f, 0.0f );
            pCamera->setEyePosition( getEyePosition() );
        }
    }

    // ------------------------------------------------------------------------------
    // 틱이 끝난 뒤(게임 스레드). 다른 오브젝트에 쓰는 일.
    // ------------------------------------------------------------------------------
    bool ShooterPlayerComponent::hasPending() const
    {
        return _listPendingShot.empty() == false || _listPendingSwing.empty() == false || _listPendingEffect.empty() == false || _listPendingTracer.empty() == false || _soundQueue.isEmpty() == false ||
               _bWeaponModelDirty == SW_TRUE || _bViewWeaponSynced == SW_FALSE || _bViewModeDirty == SW_TRUE || _bBodyRequested == SW_TRUE;
    }

    void ShooterPlayerComponent::scheduleFlush()
    {
        const GameObject*        pOwner   = getOwner();
        const GameObjectManager* pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        if ( pManager == nullptr || _bFlushScheduled == SW_TRUE )
            return;
        _bFlushScheduled = SW_TRUE;
        pManager->executeOrDeferPostTickOnComponent( *this, []( ShooterPlayerComponent& player )
        { player.flushPending(); } );
    }

    void ShooterPlayerComponent::flushPending()
    {
        _bFlushScheduled            = SW_FALSE;
        GameObject*        pOwner   = getOwner();
        GameObjectManager* pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        if ( pManager == nullptr )
            return;
        if ( _bBodyRequested == SW_TRUE )
            spawnBody();
        // 쏜 광선을 적의 히트박스에 묻고 맞음을 보낸다. 적은 움찔하거나 쓰러지고, 디렉터가 다음 틱에 센다. 탄도선 · 탄착 · 소리도 여기서 쌓인다.
        resolveShots( *pManager );
        resolveMelee( *pManager );
        const GameObject*         pGameModeObject = pManager->resolveGameObject( getGameMode() );
        ShooterGameModeComponent* pGameMode       = pGameModeObject != nullptr ? pGameModeObject->getComponent<ShooterGameModeComponent>() : nullptr;
        if ( pGameMode != nullptr )
        {
            for ( const EffectRequest& effect : _listPendingEffect )
            {
                pGameMode->spawnEffect( effect._position, effect._size, effect._color, effect._lifetimeSeconds );
            }
            for ( const TracerRequest& tracer : _listPendingTracer )
            {
                pGameMode->spawnTracer( tracer._from, tracer._to, tracer._width, tracer._color, _tracerLifetimeSeconds );
            }
        }
        _listPendingEffect.clear();
        _listPendingTracer.clear();
        _soundQueue.playAll();
        if ( _bWeaponModelDirty == SW_TRUE )
        {
            _bWeaponModelDirty = SW_FALSE;
            _bViewWeaponSynced = SW_FALSE; // 몸이 새 무기를 조립한 뒤(다음 틱 뒤) 1인칭 총이 그 부품을 따른다
            // 몸의 무기는 외형의 MainHand 슬롯이다(같은 소켓 이름 MainHand.Muzzle 이 새 무기의 총구를 가리킨다).
            GameObject*                   pBody       = findMutableBodyObject();
            CharacterAppearanceComponent* pAppearance = pBody != nullptr ? pBody->getComponent<CharacterAppearanceComponent>() : nullptr;
            if ( pAppearance != nullptr )
                pAppearance->setSlotItem( hashed_string( "MainHand" ), getWeaponItem( _weaponIndex ) );
        }
        if ( _bViewWeaponSynced == SW_FALSE )
            syncViewWeapon();
        if ( _bViewModeDirty == SW_TRUE )
            applyViewMode();
        updateHUD();
        const bool bDownTimeOver = _healthMachine.isAlive() == false && _downTimer >= _downSeconds.toSecondsFloat32();
        if ( bDownTimeOver && _bOut == SW_FALSE )
            finishDown( *pManager, pGameMode );
        // 접속한 매치의 끝은 서버가 정한다 — 서버가 센 처치 수로 끝내고 돌아간다.
        if ( _bServerOut == SW_TRUE && pGameMode != nullptr )
            (void)pGameMode->requestMatchEnd( _serverKillCount );
    }

    void ShooterPlayerComponent::spawnBody()
    {
        _bBodyRequested                     = SW_FALSE;
        GameObject*        pOwner           = getOwner();
        GameObjectManager* pManager         = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        const bool         bCannotSpawnBody = pManager == nullptr || pManager->resolveGameObject( _body ) != nullptr;
        if ( bCannotSpawnBody )
            return;
        const GameObjectHandle  body    = spawnBodyObject( *pManager, "PlayerBody" );
        GameObject*             pBody   = pManager->resolveGameObject( body );
        ShooterAvatarComponent* pAvatar = pBody != nullptr ? pBody->getComponent<ShooterAvatarComponent>() : nullptr;
        if ( pAvatar == nullptr )
            return; // 이유는 spawnBodyObject 가 남겼다(프리팹을 적지 않은 플레이어는 몸이 없다)
        // 자기 몸만 이 플레이어가 세운 것으로 적는다. 원격 몸(`ShooterNetPawnComponent`)은 복제가 세우고 복원이 다시 세우지 않아 차례에 넣으면 자기 몸의 차례가 밀린다.
        // 시작이 건 플러시는 틱 밖이면 그 자리에서 돌아, 상태 복원이 시작을 부르는 동안 몸이 서고 리플레이 키가 (플레이어, 0)으로 짝짓는다. 몸은 한 번에 하나라 열쇠가 하나다.
        recordDerived( *pBody, DerivedKey::make( 0, 0 ) );
        pAvatar->setPlayer( pOwner );
        CharacterAppearanceComponent* pAppearance = pBody->getComponent<CharacterAppearanceComponent>();
        if ( pAppearance != nullptr )
            pAppearance->setSlotItem( hashed_string( "MainHand" ), getWeaponItem( _weaponIndex ) );
        pAvatar->setFirstPerson( _bFirstPerson == SW_TRUE );
        _body = body;
    }

    GameObjectHandle ShooterPlayerComponent::spawnBodyObject( GameObjectManager& manager, const utf8* pName ) const
    {
        AssetManager* const pAssets = game::findSubsystem<AssetManager>();
        if ( pAssets == nullptr || _bodyPrefab.empty() )
            return GameObjectHandle{};
        GameObject* const pBody = pAssets->getAssetCache<PrefabCache>().spawn( &manager, _bodyPrefab, SpawnLifetime::Derived, pName );
        if ( pBody != nullptr && pBody->getComponent<ShooterAvatarComponent>() != nullptr )
            return pBody->getHandle();
        SW_LOG_ERROR_ID( "ShooterPlayer.BodyPrefabNoShooterAvatarComponent", "[Shooter] body prefab '%#' has no ShooterAvatarComponent - the player has no visible body", _bodyPrefab.c_str() );
        if ( pBody != nullptr )
            manager.destroyGameObject( pBody );
        return GameObjectHandle{};
    }

    void ShooterPlayerComponent::destroyBodyObject( GameObjectManager& manager, GameObjectHandle body )
    {
        GameObject* const pBody = manager.resolveGameObject( body );
        if ( pBody == nullptr )
            return;
        // 부품(투구, 무기)은 몸의 자식으로 붙어 있지만, 외형이 스폰한 것이라 외형이 정리한다.
        CharacterAppearanceComponent* const pAppearance = pBody->getComponent<CharacterAppearanceComponent>();
        if ( pAppearance != nullptr )
            pAppearance->despawnParts();
        manager.destroyGameObject( pBody );
    }

    void ShooterPlayerComponent::syncViewWeapon()
    {
        // 1인칭 총(카메라 자식)은 몸의 MainHand 부품과 같은 메시 · 머티리얼이다 — 무기 외형(itemvisuals.xml)이 하나의 원본이다(씬에 총 메시 목록을 따로 두지 않는다).
        using Internal                               = ShooterPlayerComponentInternal;
        GameObject* const                   pOwner   = getOwner();
        GameObject* const                   pBody    = findMutableBodyObject();
        const CharacterAppearanceComponent* pLook    = pBody != nullptr ? pBody->getComponent<CharacterAppearanceComponent>() : nullptr;
        const GameObjectManager* const      pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        const bool                          bHasLook = pOwner != nullptr && pLook != nullptr && pManager != nullptr;
        if ( bHasLook == false )
            return;
        const GameObject* const pPart     = pManager->resolveGameObject( pLook->findSlotPartObject( hashed_string( "MainHand" ) ) );
        const MeshComponent*    pPartMesh = pPart != nullptr ? pPart->getComponent<MeshComponent>() : nullptr;
        MeshComponent* const    pView     = Internal::findNamed<MeshComponent>( *pOwner, Internal::kViewWeaponName );
        const bool              bBothMesh = pPartMesh != nullptr && pView != nullptr;
        if ( bBothMesh == false || pPartMesh->getMeshID().empty() )
            return; // 아직 조립 전이다 — 다음 틱에 다시 본다
        pView->setMeshID( pPartMesh->getMeshID() );
        pView->setMaterialPath( pPartMesh->getMaterialPath().view() );
        // 시점 총은 카메라를 따라 피치로 움직이고 몸은 요만 돈다 — 손을 몸의 숨은 무기에 두면 아래를 볼 때 보이는 총과 떨어진다. 몸의 리그가 보이는 총의 소켓을 잡게 한다(언리얼 True First Person 의 손 IK).
        const AppearanceDatabase* pDatabase = game::findSubsystem<AppearanceDatabase>();
        const hashed_string       socketSet = pDatabase != nullptr ? Internal::findItemSocketSet( *pDatabase, getWeaponItem( _weaponIndex ) ) : hashed_string{};
        PoseModifierComponent*    pRig      = pBody->getComponent<PoseModifierComponent>();
        if ( pRig != nullptr && socketSet.empty() == false )
            pRig->linkRigidComponentUnit( hashed_string( Internal::kViewWeaponName ), pView, _weaponSockets.findSharedSocketSet( socketSet ) );
        _bViewWeaponSynced = SW_TRUE;
    }

    void ShooterPlayerComponent::applyViewMode()
    {
        using Internal         = ShooterPlayerComponentInternal;
        _bViewModeDirty        = SW_FALSE;
        GameObject*    pOwner  = getOwner();
        MeshComponent* pWeapon = pOwner != nullptr ? Internal::findNamed<MeshComponent>( *pOwner, Internal::kViewWeaponName ) : nullptr;
        if ( pWeapon != nullptr )
            pWeapon->setVisible( _bFirstPerson == SW_TRUE );
        // 1인칭에서는 머리만 숨긴다(눈이 머리 안에 있다). 몸 · 다리는 보이고, 몸 무기 대신 시점 무기가 보인다(`ShooterAvatarComponent::setFirstPerson`).
        GameObject*             pBody   = findMutableBodyObject();
        ShooterAvatarComponent* pAvatar = pBody != nullptr ? pBody->getComponent<ShooterAvatarComponent>() : nullptr;
        if ( pAvatar != nullptr )
            pAvatar->setFirstPerson( _bFirstPerson == SW_TRUE );
    }

    const GameObject* ShooterPlayerComponent::findBodyObject() const
    {
        const GameObject*        pOwner   = getOwner();
        const GameObjectManager* pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        return pManager != nullptr ? pManager->resolveGameObject( _body ) : nullptr;
    }

    GameObject* ShooterPlayerComponent::findMutableBodyObject()
    {
        GameObject*        pOwner   = getOwner();
        GameObjectManager* pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        return pManager != nullptr ? pManager->resolveGameObject( _body ) : nullptr;
    }
} // namespace sw
