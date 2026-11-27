/**
 * @file ShooterDevCommands.cpp
 * @brief 슈터 플레이어(`ShooterPlayerComponent`)의 치트(`cheat.ammo` · `cheat.shooter.*`)입니다(감시 값은 ShooterWatches.cpp). `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Math/Ray.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Character/Hit/CharacterHit.h"
#include "Engine/Character/Hit/MeleeHitWindow.h"
#include "Engine/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/Console/DevCommandRegistry.h"
#include "Engine/Object/Component/CameraComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/Prefab/PrefabCache.h"
#include "Engine/Physics/PhysicsSettings.h"
#include "Engine/Physics/Scene/ScenePhysics.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/SceneManager.h"
#include "Engine/Telemetry/TelemetryEvent.h"
#include "Engine/Telemetry/TelemetrySubsystem.h"
#include "Engine/Visual/Component/MeshComponent.h"

#include "GameFramework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "GameFramework/Runtime/Character/Camera/FirstPersonCameraComponent.h"
#include "GameFramework/Runtime/Character/Combat/Killcam/KillcamComponent.h"
#include "GameFramework/Runtime/Character/Combat/Projectile/ProjectileDef.h"
#include "GameFramework/Runtime/Character/Control/Controller/AIControllerComponent.h"
#include "GameFramework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"
#include "GameFramework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "GameFramework/Runtime/Foundation/Condition/GameConditions.h"
#include "GameFramework/Runtime/Foundation/Presentation/GameSound.h"
#include "GameFramework/Runtime/Foundation/Presentation/IHUDViewModelBinder.h"
#include "GameFramework/Runtime/Foundation/Save/StatefulComponentRegistrar.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"
#include "GameFramework/Runtime/Gameplay/Appearance/AppearanceDatabase.h"
#include "GameFramework/Runtime/Gameplay/Appearance/CharacterAppearanceComponent.h"
#include "GameFramework/Runtime/Gameplay/Inventory/ItemCatalog.h"

#include "Games/Playground/Shooter3D/ShooterAvatarComponent.h"
#include "Games/Playground/Shooter3D/ShooterBodyMovementComponent.h"
#include "Games/Playground/Shooter3D/ShooterEnemyComponent.h"
#include "Games/Playground/Shooter3D/ShooterGameModeComponent.h"
#include "Games/Playground/Shooter3D/ShooterHUDViewModel.h"
#include "Games/Playground/Shooter3D/ShooterNetPawnComponent.h"
#include "Games/Playground/Shooter3D/ShooterPlayerComponent.h"

namespace sw
{
    namespace
    {
        struct ShooterDevCommandsInternal
        {
            /** @brief 활성 씬의 슈터 플레이어를 모읍니다. 씬이 없거나 하나도 없으면 그 까닭(문장이 명령 답이다)입니다. */
            [[nodiscard]] static expected<vector<ShooterPlayerComponent*>> collectPlayers()
            {
                SceneManager* const pSceneManager = game::findSubsystem<SceneManager>();
                GameObjectManager*  pManager      = pSceneManager != nullptr ? pSceneManager->findActiveObjectManager() : nullptr;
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
                           VectorUtil::findBy<&ShooterPlayerView::_object>( pGameMode->getPlayerViews(), pPlayer->getOwner()->getHandle() ) == nullptr;
                } );
                if ( listPlayer.empty() )
                    return unexpected( Error{ ErrorKind::NotFound, "cheat: no ShooterPlayerComponent in the active scene" } );
                return listPlayer;
            }

            /** @brief `cheat.ammo` — 탄 보상과 같이 무기마다 탄창 두 개를 예비 탄에 더합니다. */
            static bool runAmmo( const vector<string>& listArgument, string& outReply )
            {
                if ( listArgument.empty() == false )
                    return false;
                expected<vector<ShooterPlayerComponent*>> collected = collectPlayers();
                if ( collected.has_value() == false )
                {
                    outReply = string( collected.error().message() );
                    return true;
                }
                const vector<ShooterPlayerComponent*> listPlayer = std::move( *collected );
                for ( ShooterPlayerComponent* pPlayer : listPlayer )
                {
                    pPlayer->addWaveAmmo();
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "cheat.ammo refilled %# player(s)", listPlayer.size() );
                outReply = string( replyBuilder.view() );
                return true;
            }

            /** @brief `cheat.shooter.heal` — 살아 있는 슈터 플레이어의 체력을 가득 채웁니다(쓰러진 플레이어는 `HealthStateMachine` 가 회복을 받지 않는다). */
            static bool runHeal( const vector<string>& listArgument, string& outReply )
            {
                if ( listArgument.empty() == false )
                    return false;
                expected<vector<ShooterPlayerComponent*>> collected = collectPlayers();
                if ( collected.has_value() == false )
                {
                    outReply = string( collected.error().message() );
                    return true;
                }
                const vector<ShooterPlayerComponent*> listPlayer  = std::move( *collected );
                int32                                 healedCount = 0;
                for ( ShooterPlayerComponent* pPlayer : listPlayer )
                {
                    if ( pPlayer->isAlive() == false )
                        continue;
                    pPlayer->restoreHealth( pPlayer->getMaxHealth() ); // 최대 체력만큼 채우면 가득 찬다(heal 이 최대에서 자른다).
                    ++healedCount;
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "cheat.shooter.heal healed %# of %# player(s)", healedCount, listPlayer.size() );
                outReply = string( replyBuilder.view() );
                return true;
            }

            /**
             * @brief `cheat.shooter.god` — 슈터 플레이어의 피해 면역을 뒤집습니다. 첫 플레이어의 지금 값을 기준으로 모두 같은 값이 됩니다.
             * @details `cheat.god`(어빌리티 시스템 태그)은 `HealthStateMachine` 를 쓰는 슈터 플레이어에 닿지 않아 따로 둔다.
             */
            static bool runGod( const vector<string>& listArgument, string& outReply )
            {
                if ( listArgument.empty() == false )
                    return false;
                expected<vector<ShooterPlayerComponent*>> collected = collectPlayers();
                if ( collected.has_value() == false )
                {
                    outReply = string( collected.error().message() );
                    return true;
                }
                const vector<ShooterPlayerComponent*> listPlayer = std::move( *collected );
                const bool                            bImmune    = listPlayer.front()->isDamageImmune() == false;
                for ( ShooterPlayerComponent* pPlayer : listPlayer )
                {
                    pPlayer->setDamageImmune( bImmune );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "%#%# player(s)", string( bImmune ? "cheat.shooter.god on for " : "cheat.shooter.god off for " ), listPlayer.size() );
                outReply = string( replyBuilder.view() );
                return true;
            }

            /** @brief `cheat.shooter.down` — 살아 있는 슈터 플레이어를 바로 쓰러뜨립니다(면역은 끈다). 쓰러짐 뒤 판 다시 열기 · 매치 끝내기를 적을 기다리지 않고 보는 시나리오의 손입니다. */
            static bool runDown( const vector<string>& listArgument, string& outReply )
            {
                if ( listArgument.empty() == false )
                    return false;
                expected<vector<ShooterPlayerComponent*>> collected = collectPlayers();
                if ( collected.has_value() == false )
                {
                    outReply = string( collected.error().message() );
                    return true;
                }
                const vector<ShooterPlayerComponent*> listPlayer = std::move( *collected );
                int32                                 downCount  = 0;
                for ( ShooterPlayerComponent* pPlayer : listPlayer )
                {
                    pPlayer->setDamageImmune( false );
                    pPlayer->takeDamage( pPlayer->getMaxHealth() );
                    downCount += pPlayer->isAlive() ? 0 : 1;
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "cheat.shooter.down downed %# of %# player(s)", downCount, listPlayer.size() );
                outReply = string( replyBuilder.view() );
                return true;
            }

            /** @brief `cheat.shooter.face` — 가장 가까운 남의 몸 가운데를 바라봅니다(접속한 클라이언트). 두 사람이 서로 쏘는 시나리오의 손입니다. */
            static bool runFace( const vector<string>& listArgument, string& outReply )
            {
                if ( listArgument.empty() == false )
                    return false;
                expected<vector<ShooterPlayerComponent*>> collected = collectPlayers();
                if ( collected.has_value() == false )
                {
                    outReply = string( collected.error().message() );
                    return true;
                }
                for ( ShooterPlayerComponent* pPlayer : *collected )
                {
                    GameObject*                      pOwner   = pPlayer->getOwner();
                    const ShooterNetPawnComponent*   pNetPawn = pOwner->getComponent<ShooterNetPawnComponent>();
                    FirstPersonCameraComponent*      pCamera  = pOwner->getComponent<FirstPersonCameraComponent>();
                    const optional<AbsolutePosition> target   = pNetPawn != nullptr ? pNetPawn->findNearestRemotePawn( pPlayer->getFeetPosition() ) : nullopt;
                    if ( pCamera == nullptr || target.has_value() == false )
                        continue;
                    const float3 eye    = pOwner->getManager()->getWorldOrigin().toAbsolute( pPlayer->getEyePosition() );
                    const float3 toBody = target->_value + float3{ 0.0f, kFaceHeight, 0.0f } - eye;
                    pCamera->setAngles( MathUtil::atan2( toBody._x, toBody._z ), MathUtil::atan2( toBody._y, float3{ toBody._x, 0.0f, toBody._z }.getLength() ) );
                    outReply = "cheat.shooter.face turned to the nearest player";
                    return true;
                }
                outReply = "cheat.shooter.face: no other player in sight";
                return true;
            }

            static constexpr float32 kFaceHeight = 0.9f; ///< 겨누는 높이(몸 가운데, m) — 반동이 위로 튀어도 몸 안에 남는다

            /** @brief `cheat.shooter.projectile [id]` — 슈터 플레이어의 지금 무기에 탄을 장전합니다. id 를 빼면 그 무기의 기본 탄입니다(무기 · 탄 조합 시나리오). */
            static bool runProjectile( const vector<string>& listArgument, string& outReply )
            {
                if ( listArgument.size() > 1 )
                    return false;
                expected<vector<ShooterPlayerComponent*>> collected = collectPlayers();
                if ( collected.has_value() == false )
                {
                    outReply = string( collected.error().message() );
                    return true;
                }
                const vector<ShooterPlayerComponent*> listPlayer   = std::move( *collected );
                const hashed_string                   projectileID = listArgument.empty() ? hashed_string{} : hashed_string( listArgument.front() );
                int32                                 loadedCount  = 0;
                for ( ShooterPlayerComponent* pPlayer : listPlayer )
                {
                    loadedCount += pPlayer->loadProjectile( projectileID ) ? 1 : 0; // 거절한 까닭은 장전이 남겼다
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "cheat.shooter.projectile loaded '%#' for %# of %# player(s)", projectileID.c_str(), loadedCount, listPlayer.size() );
                outReply = string( replyBuilder.view() );
                return true;
            }
        };
    } // namespace

    // 등록 줄은 기능 파일로 옮길 때(165e16647c) 빠졌다 — 함수만 남아 명령이 없었다.
    SW_DEV_COMMAND( CheatAmmo, "cheat.ammo", "cheat.ammo", "Add two magazines of reserve ammo to every weapon of every shooter player", &ShooterDevCommandsInternal::runAmmo );
    SW_DEV_COMMAND( CheatShooterHeal, "cheat.shooter.heal", "cheat.shooter.heal", "Fill the health of every living shooter player", &ShooterDevCommandsInternal::runHeal );
    SW_DEV_COMMAND( CheatShooterGod, "cheat.shooter.god", "cheat.shooter.god", "Toggle damage immunity of every shooter player", &ShooterDevCommandsInternal::runGod );
    SW_DEV_COMMAND( CheatShooterDown, "cheat.shooter.down", "cheat.shooter.down", "Down every living shooter player at once (clears damage immunity)", &ShooterDevCommandsInternal::runDown );
    SW_DEV_COMMAND( CheatShooterFace, "cheat.shooter.face", "cheat.shooter.face", "Turn the connected player toward the nearest other player", &ShooterDevCommandsInternal::runFace );
    SW_DEV_COMMAND( ShooterProjectile, "cheat.shooter.projectile", "cheat.shooter.projectile [projectile id]",
                    "Load a projectile into the current weapon of every shooter player (no id: the weapon's own projectile)", &ShooterDevCommandsInternal::runProjectile );
} // namespace sw
