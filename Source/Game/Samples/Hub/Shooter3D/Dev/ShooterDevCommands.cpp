/**
 * @file ShooterDevCommands.cpp
 * @brief 슈터 플레이어(`ShooterPlayerComponent`)의 치트(`cheat.ammo` · `cheat.shooter.*`)와 감시 값(`Shooter.*`), 게임 모드의 효과 풀 감시 값입니다. `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Math/Ray.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Diagnostics/Telemetry/TelemetryEvent.h"
#include "Engine/Diagnostics/Telemetry/TelemetrySubsystem.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Character/Hit/MeleeHit.h"
#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Physics/PhysicsSettings.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/GameMode/Interface/IHUDViewModelBinder.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "Game/Framework/Runtime/Character/Camera/FirstPersonCameraComponent.h"
#include "Game/Framework/Runtime/Character/Combat/Killcam/KillcamComponent.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileDef.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Samples/Hub/Shooter3D/ShooterAutoAimControllerComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterEffectComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterEnemyComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterGameModeComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterHUDViewModel.h"
#include "Game/Samples/Hub/Shooter3D/ShooterInvasionComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterNetPawnComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterPlayerComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterViewComponent.h"

#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct ShooterDevCommandsInternal
        {
            /** @brief 활성 씬의 슈터 플레이어를 모읍니다. 씬이 없거나 하나도 없으면 그 까닭(문장이 명령 답이다)입니다. */
            [[nodiscard]] static expected<vector<ShooterPlayerComponent*>> collectPlayers()
            {
                GameObjectManager* const pManager = game::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                    return unexpected( Error{ ErrorKind::NotFound, "cheat: no active scene" } );
                vector<ShooterPlayerComponent*> listPlayer;
                for ( ShooterPlayerComponent* pPlayer : pManager->getComponentRegistry().getAll<ShooterPlayerComponent>() )
                {
                    listPlayer.push_back( pPlayer );
                }
                // 서버에서 아무도 조종하지 않는 씬의 몸은 판을 두는 사람이 아니다.
                VectorUtil::removeIf( listPlayer, [pManager]( const ShooterPlayerComponent* pPlayer )
                {
                    const ShooterGameModeComponent* const pGameMode = GameModeComponent::resolve<ShooterGameModeComponent>( *pManager, pPlayer->getGameMode() );
                    return pGameMode != nullptr && pGameMode->getPlayerViews().empty() == false &&
                           VectorUtil::findBy<&ShooterPlayerView::_object>( pGameMode->getPlayerViews(), pPlayer->getOwner().getHandle() ) == nullptr;
                } );
                if ( listPlayer.empty() )
                    return unexpected( Error{ ErrorKind::NotFound, "cheat: no ShooterPlayerComponent in the active scene" } );
                return listPlayer;
            }

            /** @brief `cheat.ammo` — 탄 보상과 같이 무기마다 탄창 두 개를 예비 탄에 더합니다. */
            static DevCommandResult runAmmo( const vector<string>& /*listArgument*/ )
            {
                expected<vector<ShooterPlayerComponent*>> collected = collectPlayers();
                if ( collected.has_value() == false )
                    return DevCommandFailure::make( collected.error() );
                const vector<ShooterPlayerComponent*> listPlayer = std::move( *collected );
                for ( ShooterPlayerComponent* pPlayer : listPlayer )
                {
                    pPlayer->addWaveAmmo();
                }
                return DevCommandReply::okFormat( "cheat.ammo refilled %# player(s)", listPlayer.size() );
            }

            /** @brief `cheat.shooter.heal` — 살아 있는 슈터 플레이어의 체력을 가득 채웁니다(쓰러진 플레이어는 `HealthStateMachine` 가 회복을 받지 않는다). */
            static DevCommandResult runHeal( const vector<string>& /*listArgument*/ )
            {
                expected<vector<ShooterPlayerComponent*>> collected = collectPlayers();
                if ( collected.has_value() == false )
                    return DevCommandFailure::make( collected.error() );
                const vector<ShooterPlayerComponent*> listPlayer  = std::move( *collected );
                int32                                 healedCount = 0;
                for ( ShooterPlayerComponent* pPlayer : listPlayer )
                {
                    if ( pPlayer->isAlive() == false )
                        continue;
                    pPlayer->restoreHealth( pPlayer->getMaxHealth() ); // 최대 체력만큼 채우면 가득 찬다(heal 이 최대에서 자른다).
                    ++healedCount;
                }
                return DevCommandReply::okFormat( "cheat.shooter.heal healed %# of %# player(s)", healedCount, listPlayer.size() );
            }

            /**
             * @brief `cheat.shooter.god` — 슈터 플레이어의 피해 면역을 뒤집습니다. 첫 플레이어의 지금 값을 기준으로 모두 같은 값이 됩니다.
             * @details `cheat.god`(어빌리티 시스템 태그)은 `HealthStateMachine` 를 쓰는 슈터 플레이어에 닿지 않아 따로 둔다.
             */
            static DevCommandResult runGod( const vector<string>& /*listArgument*/ )
            {
                expected<vector<ShooterPlayerComponent*>> collected = collectPlayers();
                if ( collected.has_value() == false )
                    return DevCommandFailure::make( collected.error() );
                const vector<ShooterPlayerComponent*> listPlayer = std::move( *collected );
                const bool                            bImmune    = listPlayer.front()->isDamageImmune() == false;
                for ( ShooterPlayerComponent* pPlayer : listPlayer )
                {
                    pPlayer->setDamageImmune( bImmune );
                }
                return DevCommandReply::okFormat( "%#%# player(s)", string( bImmune ? "cheat.shooter.god on for " : "cheat.shooter.god off for " ), listPlayer.size() );
            }

            /** @brief `cheat.shooter.invade` — 처치 수를 기다리지 않고 난입 저격수를 부릅니다. */
            static DevCommandResult runInvade( const vector<string>& /*listArgument*/ )
            {
                expected<vector<ShooterPlayerComponent*>> collected = collectPlayers();
                if ( collected.has_value() == false )
                    return DevCommandFailure::make( collected.error() );
                for ( ShooterPlayerComponent* pPlayer : *collected )
                {
                    ShooterInvasionComponent* const pInvasion = pPlayer->getOwner().getComponent<ShooterInvasionComponent>();
                    if ( pInvasion == nullptr )
                        continue;
                    pInvasion->callInvasion();
                    return DevCommandReply::ok( "cheat.shooter.invade called the invading sniper" );
                }
                return DevCommandFailure::make( "cheat.shooter.invade: no shooter player takes invasions" );
            }

            /** @brief `cheat.shooter.down` — 살아 있는 슈터 플레이어를 바로 쓰러뜨립니다(면역은 끈다). 쓰러짐 뒤 판 다시 열기 · 매치 끝내기를 적을 기다리지 않고 보는 시나리오의 손입니다. */
            static DevCommandResult runDown( const vector<string>& /*listArgument*/ )
            {
                expected<vector<ShooterPlayerComponent*>> collected = collectPlayers();
                if ( collected.has_value() == false )
                    return DevCommandFailure::make( collected.error() );
                const vector<ShooterPlayerComponent*> listPlayer = std::move( *collected );
                int32                                 downCount  = 0;
                for ( ShooterPlayerComponent* pPlayer : listPlayer )
                {
                    pPlayer->setDamageImmune( false );
                    pPlayer->takeDamage( pPlayer->getMaxHealth() );
                    downCount += pPlayer->isAlive() ? 0 : 1;
                }
                if ( downCount == 0 )
                    return DevCommandFailure::make( "cheat.shooter.down: no shooter player went down" );
                return DevCommandReply::okFormat( "cheat.shooter.down downed %# of %# player(s)", downCount, listPlayer.size() );
            }

            /** @brief 눈에서 겨눌 곳까지의 방향 @p toTarget 을 시점의 요 · 피치(위가 +)로 돌립니다. */
            static void aimCameraAlong( FirstPersonCameraComponent& camera, const float3& toTarget )
            {
                camera.setAngles( OrientationUtil::computeYaw( toTarget ), OrientationUtil::computePitch( toTarget ) );
            }

            /** @brief `cheat.shooter.face` —가장 가까운 남의 몸 가운데를 바라봅니다(접속한 클라이언트). 두 사람이 서로 쏘는 시나리오의 손입니다. */
            static DevCommandResult runFace( const vector<string>& /*listArgument*/ )
            {
                expected<vector<ShooterPlayerComponent*>> collected = collectPlayers();
                if ( collected.has_value() == false )
                    return DevCommandFailure::make( collected.error() );
                for ( ShooterPlayerComponent* pPlayer : *collected )
                {
                    GameObject&                      owner    = pPlayer->getOwner();
                    const ShooterNetPawnComponent*   pNetPawn = owner.getComponent<ShooterNetPawnComponent>();
                    FirstPersonCameraComponent*      pCamera  = owner.getComponent<FirstPersonCameraComponent>();
                    const optional<AbsolutePosition> target   = pNetPawn != nullptr ? pNetPawn->findNearestRemotePawn( pPlayer->getFeetPosition() ) : nullopt;
                    if ( pCamera == nullptr || target.has_value() == false )
                        continue;
                    const float3 eye    = owner.getManager()->getWorldOrigin().toAbsolute( pPlayer->getEyePosition() );
                    const float3 toBody = target->_value + float3{ 0.0f, kFaceHeight, 0.0f } - eye;
                    aimCameraAlong( *pCamera, toBody );
                    return DevCommandReply::ok( "cheat.shooter.face turned to the nearest player" );
                }
                return DevCommandFailure::make( "cheat.shooter.face: no other player in sight" );
            }

            static constexpr float32 kFaceHeight = 0.9f; ///< 겨누는 높이(몸 가운데, m) — 반동이 위로 튀어도 몸 안에 남는다

            /**
             * @brief `cheat.shooter.aim <object|enemy> [height]` — 슈터 플레이어를 이름 붙은 오브젝트의 자리(주 씬 컴포넌트, 위로 height m)로, `enemy` 면 가장 가까운 적의 가슴으로 돌립니다.
             * @details 정해진 벽 · 바닥 · 몸을 쏘는 시나리오의 손이다(`shooter_3d_hit_decals`). 겨눌 것이 없으면 그 까닭이 답이고 돌리지 않는다.
             */
            static DevCommandResult runAim( const vector<string>& listArgument )
            {
                float32    height     = 0.0f;
                const bool bBadHeight = listArgument.size() == 2 && StringUtil::parseFloat( listArgument[1], height ) == false;
                if ( bBadHeight )
                    return DevCommandFailure::invalidArguments();
                expected<vector<ShooterPlayerComponent*>> collected = collectPlayers();
                if ( collected.has_value() == false )
                    return DevCommandFailure::make( collected.error() );
                const bool bEnemy = listArgument.front() == "enemy";
                for ( ShooterPlayerComponent* pPlayer : *collected )
                {
                    GameObject&                 owner    = pPlayer->getOwner();
                    const GameObjectManager*    pManager = owner.getManager();
                    FirstPersonCameraComponent* pCamera  = owner.getComponent<FirstPersonCameraComponent>();
                    if ( pCamera == nullptr )
                        continue;
                    const WorldOrigin&              origin = pManager->getWorldOrigin();
                    const float3                    eye    = origin.toAbsolute( pPlayer->getEyePosition() );
                    optional<float3>                target;
                    const ShooterGameModeComponent* pGameMode = bEnemy ? GameModeComponent::resolve<ShooterGameModeComponent>( *pManager, pPlayer->getGameMode() ) : nullptr;
                    if ( pGameMode != nullptr )
                    {
                        float32 best = MathUtil::kMaxFloat;
                        for ( const ShooterEnemyView& view : pGameMode->getEnemyViews() )
                        {
                            const float3  chest    = view.computeAimPoint() + float3{ 0.0f, height, 0.0f };
                            const float32 distance = float3::getDistance( eye, chest );
                            if ( distance < best )
                            {
                                best   = distance;
                                target = chest;
                            }
                        }
                    }
                    else if ( bEnemy == false )
                    {
                        const expected<GameObject*> found = AutomationTarget::find( engine::ActiveSceneUtil::findActiveObjectManager(), listArgument.front() );
                        if ( found.has_value() == false )
                            return DevCommandFailure::make( found.error() );
                        const SceneComponent* pScene = ( *found )->getPrimarySceneComponent();
                        if ( pScene != nullptr )
                            target = origin.toAbsolute( pScene->getWorldPosition() ) + float3{ 0.0f, height, 0.0f };
                    }
                    if ( target.has_value() == false )
                        return DevCommandFailure::makeFormat( "cheat.shooter.aim: nothing named '%#' to aim at", listArgument.front() );
                    aimCameraAlong( *pCamera, *target - eye );
                }
                return DevCommandReply::okFormat( "cheat.shooter.aim turned %# player(s) to '%#'", collected->size(), listArgument.front() );
            }

            /** @brief `cheat.shooter.projectile [id]` — 슈터 플레이어의 지금 무기에 탄을 장전합니다. id 를 빼면 그 무기의 기본 탄입니다(무기 · 탄 조합 시나리오). */
            static DevCommandResult runProjectile( const vector<string>& listArgument )
            {
                expected<vector<ShooterPlayerComponent*>> collected = collectPlayers();
                if ( collected.has_value() == false )
                    return DevCommandFailure::make( collected.error() );
                const vector<ShooterPlayerComponent*> listPlayer   = std::move( *collected );
                const hashed_string                   projectileID = listArgument.empty() ? hashed_string{} : hashed_string( listArgument.front() );
                int32                                 loadedCount  = 0;
                for ( ShooterPlayerComponent* pPlayer : listPlayer )
                {
                    loadedCount += pPlayer->loadProjectile( projectileID ) ? 1 : 0; // 거절한 까닭은 장전이 남겼다
                }
                return DevCommandReply::okFormat( "cheat.shooter.projectile loaded '%#' for %# of %# player(s)", projectileID.c_str(), loadedCount, listPlayer.size() );
            }

            /** @brief `cheat.shooter.attach <id>` — 슈터 플레이어의 지금 무기에 부착물을 붙입니다(부착물 시나리오). */
            static DevCommandResult runAttach( const vector<string>& listArgument )
            {
                expected<vector<ShooterPlayerComponent*>> collected = collectPlayers();
                if ( collected.has_value() == false )
                    return DevCommandFailure::make( collected.error() );
                const vector<ShooterPlayerComponent*> listPlayer    = std::move( *collected );
                const hashed_string                   attachmentID  = listArgument.empty() ? hashed_string{} : hashed_string( listArgument.front() );
                int32                                 attachedCount = 0;
                for ( ShooterPlayerComponent* pPlayer : listPlayer )
                {
                    attachedCount += pPlayer->attach( attachmentID ) ? 1 : 0; // 거절한 까닭은 부착이 남겼다
                }
                return DevCommandReply::okFormat( "cheat.shooter.attach attached '%#' for %# of %# player(s)", attachmentID.c_str(), attachedCount, listPlayer.size() );
            }
        };

        struct ShooterEffectWatchInternal
        {
            /** @brief 감시 값 `Shooter.EffectsShowing` 입니다. 지금 보이는 탄착 · 섬광 구와 탄도선 수입니다(수명이 다해 숨은 풀 인스턴스는 빠진다). */
            [[nodiscard]] static bool readEffectsShowing( const SceneIterationKey& key, const GameObjectManager* pManager, float64& outValue )
            {
                if ( pManager == nullptr )
                    return false;
                uint32 showing = 0;
                pManager->forEachComponentOfType<ShooterEffectComponent>( key, [&showing]( const ShooterEffectComponent* pEffect )
                { showing += pEffect->isIdle() ? 0u : 1u; } );
                outValue = static_cast<float64>( showing );
                return true;
            }

            /** @brief 감시 값 `Shooter.NearestEnemyDistance` 입니다. 첫 슈터 플레이어의 눈에서 가장 가까운 적 가슴까지 거리(m)이고, 적이 없으면 값이 없습니다. */
            [[nodiscard]] static bool readNearestEnemyDistance( const ShooterPlayerComponent& player, float64& outValue )
            {
                const GameObjectManager*        pManager  = player.findManager();
                const ShooterGameModeComponent* pGameMode = pManager != nullptr ? GameModeComponent::resolve<ShooterGameModeComponent>( *pManager, player.getGameMode() ) : nullptr;
                if ( pGameMode == nullptr || pGameMode->getEnemyViews().empty() )
                    return false;
                const float3 eye  = pManager->getWorldOrigin().toAbsolute( player.getEyePosition() );
                float32      best = MathUtil::kMaxFloat;
                for ( const ShooterEnemyView& view : pGameMode->getEnemyViews() )
                {
                    best = MathUtil::min( best, float3::getDistance( eye, view.computeAimPoint() ) );
                }
                outValue = static_cast<float64>( best );
                return true;
            }
        };
    } // namespace

    // 플레이어 · 몸 · 게임 모드 하나의 값을 읽는 감시 값(`Shooter.WeaponIndex` · `Shooter.FloorX` · `Shooter.StrideScale` 등)은 그 컴포넌트의 FUNCTION · PROPERTY( Watch ) 다.
    // 여기 남은 감시 값은 씬 전체를 돌거나(`EffectsShowing`) 감시 값만 쓰는 계산(적 가슴 거리 · 손 IK 오차)이다. 치트는 씬의 슈터 플레이어를 모두 돌고 인자를 손으로 읽는다.
    SW_DEV_COMMAND( CheatAmmo, "cheat.ammo", "cheat.ammo", "Add two magazines of reserve ammo to every weapon of every shooter player", &ShooterDevCommandsInternal::runAmmo );
    SW_DEV_COMMAND( CheatShooterHeal, "cheat.shooter.heal", "cheat.shooter.heal", "Fill the health of every living shooter player", &ShooterDevCommandsInternal::runHeal );
    SW_DEV_COMMAND( CheatShooterGod, "cheat.shooter.god", "cheat.shooter.god", "Toggle damage immunity of every shooter player", &ShooterDevCommandsInternal::runGod );
    SW_DEV_COMMAND( CheatShooterInvade, "cheat.shooter.invade", "cheat.shooter.invade", "Call the invading sniper into the round now", &ShooterDevCommandsInternal::runInvade );
    SW_DEV_COMMAND( CheatShooterDown, "cheat.shooter.down", "cheat.shooter.down", "Down every living shooter player at once (clears damage immunity)", &ShooterDevCommandsInternal::runDown );
    SW_DEV_COMMAND( CheatShooterFace, "cheat.shooter.face", "cheat.shooter.face", "Turn the connected player toward the nearest other player", &ShooterDevCommandsInternal::runFace );
    SW_DEV_COMMAND( CheatShooterAim, "cheat.shooter.aim", "cheat.shooter.aim <object|enemy> [height]",
                    "Turn every shooter player toward a named object (plus height m), or toward the chest of the nearest enemy", &ShooterDevCommandsInternal::runAim );
    SW_DEV_COMMAND( ShooterProjectile, "cheat.shooter.projectile", "cheat.shooter.projectile [<projectile id>]",
                    "Load a projectile into the current weapon of every shooter player (no id: the weapon's own projectile)", &ShooterDevCommandsInternal::runProjectile );
    SW_DEV_COMMAND( ShooterAttach, "cheat.shooter.attach", "cheat.shooter.attach <attachment id>", "Attach a weapon attachment to the current weapon of every shooter player",
                    &ShooterDevCommandsInternal::runAttach );
    SW_AUTOMATION_SCENE_WATCH( shooterEffectsShowing, "Shooter.EffectsShowing", "Hit and flash spheres and tracers showing now (pool instances whose lifetime ran out are hidden)",
                               &ShooterEffectWatchInternal::readEffectsShowing, Simulation );
    SW_AUTOMATION_COMPONENT_WATCH( shooterNearestEnemyDistance, "Shooter.NearestEnemyDistance", "Distance (m) from the first shooter player's eye to the nearest enemy chest; no value without enemies",
                                   ShooterPlayerComponent, &ShooterEffectWatchInternal::readNearestEnemyDistance, Simulation );

    namespace
    {
        struct ShooterAvatarWatchInternal
        {
            /**
             * @brief 첫 몸의 리그에서 지금 켜진(가중치 > 0) 2 본 IK 노드의 `reach_error` 중 가장 큰 값입니다(미터). 손이 총의 Grip · SupportHand 에 닿지 않으면 0 보다 크다.
             * @details 1인칭 · 3인칭 · 두 손 견착이 켜는 손 IK 를 노드 이름 없이 한 번에 본다 — 슬롯이 바뀌면 켜진 노드가 바뀐다. 리그가 묶이지 않았으면 프로브가 없는 것으로 보고한다.
             */
            [[nodiscard]] static bool readHandReachError( const ShooterViewComponent& avatar, float64& outValue )
            {
                const PoseModifierComponent* pRig = avatar.getOwner().getComponent<PoseModifierComponent>();
                if ( pRig == nullptr || pRig->isRigReady() == false )
                    return false;
                const RigInstance& instance = pRig->getRigInstance();
                float32            largest  = 0.0f;
                for ( uint32 nodeIndex = 0; nodeIndex < instance.getNodeCount(); ++nodeIndex )
                {
                    float32 reachError = 0.0f;
                    if ( instance.computeNodeWeight( nodeIndex ) > 0.0f && instance.getNode( nodeIndex ).getOutputValue( hashed_string( "reach_error" ), reachError ) )
                        largest = MathUtil::max( largest, reachError );
                }
                outValue = static_cast<float64>( largest );
                return true;
            }

            /// 손이 총을 쥐는 자리쯤의 몸 공간 점(발 위 높이 · 몸 앞 거리, m). 몸이 옮겨진 거리와 돈 각을 한 값으로 본다.
            static constexpr float32 kHandProbeHeight = 1.3f;
            static constexpr float32 kHandProbeAhead  = 0.4f;

            /**
             * @brief 첫 몸이 이번 프레임에 리그를 푼 뒤 옮겨진 거리(m)입니다 — 몸 앞의 한 점(`kHandProbeHeight` · `kHandProbeAhead`)을 리그가 받은 월드와 지금 월드로 옮겨 잰다.
             * @details `Shooter.HandReachError` 는 리그 안(모델 공간)의 값이라 0 이어도, 리그를 푼 뒤 몸이 옮겨지면 그려진 손은 월드에 고정한 대상(1인칭 시점 총의 소켓)에서 그만큼 벗어난다.
             *          0 이어야 그려진 손이 총에 닿아 있다. 리그가 묶이지 않았으면 프로브가 없는 것으로 보고한다.
             */
            [[nodiscard]] static bool readBodyPoseDrift( const ShooterViewComponent& avatar, float64& outValue )
            {
                const PoseModifierComponent* pRig      = avatar.getOwner().getComponent<PoseModifierComponent>();
                const SceneComponent*        pScene    = avatar.getOwner().getPrimarySceneComponent();
                const bool                   bRigBound = pRig != nullptr && pRig->isRigReady();
                if ( bRigBound == false || pScene == nullptr )
                    return false;
                const float3 probe{ 0.0f, kHandProbeHeight, kHandProbeAhead };
                const float3 solved = float3::transform( probe, pRig->getPreparedWorldMatrix() );
                const float3 drawn  = float3::transform( probe, pScene->getWorldMatrix() );
                outValue            = static_cast<float64>( float3::getDistance( solved, drawn ) );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_COMPONENT_WATCH( shooterHandReachError, "Shooter.HandReachError",
                                   "Largest reach error of the first shooter body's active two-bone IK hand nodes (m; 0 = every hand reaches its gun grip or support), absent until the rig is bound",
                                   ShooterViewComponent, &ShooterAvatarWatchInternal::readHandReachError, Simulation );
    SW_AUTOMATION_COMPONENT_WATCH( shooterBodyPoseDrift, "Shooter.BodyPoseDrift",
                                   "Distance the first shooter body moved after its rig was solved this frame (m; 0 = the drawn hands sit where the rig put them on the view gun), absent until the rig is bound",
                                   ShooterViewComponent, &ShooterAvatarWatchInternal::readBodyPoseDrift, Simulation );
} // namespace sw
