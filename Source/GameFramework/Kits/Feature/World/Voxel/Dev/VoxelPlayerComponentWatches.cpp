/**
 * @file VoxelPlayerComponentWatches.cpp
 * @brief `VoxelPlayerComponent` 의 자동화 감시 값입니다. `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Automation/Watch/AutomationComponentWatch.h"
#include "Engine/Foundation/WorldOrigin.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Serialization/Format/FormatDesc.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "GameFramework/Kits/Feature/World/Voxel/Catalog/VoxelBlockCatalog.h"
#include "GameFramework/Kits/Feature/World/Voxel/Component/VoxelGameModeComponent.h"
#include "GameFramework/Kits/Feature/World/Voxel/Component/VoxelPlayerComponent.h"
#include "GameFramework/Runtime/Character/Camera/FirstPersonCameraComponent.h"
#include "GameFramework/Runtime/Character/Control/ControlSystem.h"
#include "GameFramework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "GameFramework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "GameFramework/Runtime/Foundation/Presentation/GameSound.h"
#include "GameFramework/Runtime/Foundation/Save/StatefulComponentRegistrar.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct VoxelPlayerComponentWatchesInternal
        {
            [[nodiscard]] static bool tryGetWalkedDistance( const VoxelPlayerComponent& player, float64& outValue )
            {
                const float3 delta = player.getBody().getPosition() - player.getStartPosition()._value;
                outValue           = static_cast<float64>( MathUtil::sqrt( delta._x * delta._x + delta._z * delta._z ) );
                return true;
            }

            [[nodiscard]] static bool tryGetHotbarSlot( const VoxelPlayerComponent& player, float64& outValue )
            {
                outValue = player.getHotbar().getSelectedIndex();
                return true;
            }

            [[nodiscard]] static bool tryGetControlYaw( const VoxelPlayerComponent& player, float64& outValue )
            {
                const GameObject*    pOwner = player.getOwner();
                const PawnComponent* pPawn  = pOwner != nullptr ? pOwner->getComponent<PawnComponent>() : nullptr;
                if ( pPawn == nullptr )
                    return false;
                outValue = static_cast<float64>( pPawn->getIntent()._controlYaw );
                return true;
            }

            [[nodiscard]] static bool tryGetControlPitch( const VoxelPlayerComponent& player, float64& outValue )
            {
                const GameObject*    pOwner = player.getOwner();
                const PawnComponent* pPawn  = pOwner != nullptr ? pOwner->getComponent<PawnComponent>() : nullptr;
                if ( pPawn == nullptr )
                    return false;
                outValue = static_cast<float64>( pPawn->getIntent()._controlPitch );
                return true;
            }

            /** @brief 몸이 땅에 놓였고 땅을 딛고 있으면 1 입니다(첫 놓기 뒤 떨어져 자리를 잡았다). */
            [[nodiscard]] static bool tryGetOnGround( const VoxelPlayerComponent& player, float64& outValue )
            {
                outValue = player.getBody().isOnGround() ? 1.0 : 0.0;
                return true;
            }

            /** @brief 플레이어 폰을 누가 조종하는지 반환합니다. 0은 플레이어 조종자, 1은 자동 플레이 AI, −1은 아무도 조종하지 않는 경우입니다. */
            [[nodiscard]] static bool tryGetControllerKind( const VoxelPlayerComponent& player, AutomationWatchValue& outValue )
            {
                const GameObject*        pOwner   = player.getOwner();
                const GameObjectManager* pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
                const PawnComponent*     pPawn    = pOwner != nullptr ? pOwner->getComponent<PawnComponent>() : nullptr;
                if ( pPawn == nullptr || pManager == nullptr )
                    return false;
                outValue.setEnum( ControlSystem::findControllerKind( *pManager, *pPawn ) );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_COMPONENT_WATCH( voxelWalkedDistance, "Voxel.WalkedDistance", "Horizontal distance of the player body from where it was first placed", VoxelPlayerComponent, &VoxelPlayerComponentWatchesInternal::tryGetWalkedDistance, Simulation );
    SW_AUTOMATION_COMPONENT_WATCH( voxelHotbarSlot, "Voxel.HotbarSlot", "Selected hotbar slot (0-based)", VoxelPlayerComponent, &VoxelPlayerComponentWatchesInternal::tryGetHotbarSlot, Simulation );
    SW_AUTOMATION_GETTER_WATCH( voxelBrokenCount, "Voxel.BrokenCount", "Blocks the player has broken", VoxelPlayerComponent, &VoxelPlayerComponent::getBrokenCount, Simulation );
    SW_AUTOMATION_COMPONENT_WATCH( voxelControlPitch, "Voxel.ControlPitch", "Control pitch of the player pawn (radians, up is +)", VoxelPlayerComponent, &VoxelPlayerComponentWatchesInternal::tryGetControlPitch, Simulation );
    SW_AUTOMATION_COMPONENT_WATCH( voxelOnGround, "Voxel.OnGround", "1 while the player body stands on ground (it has landed after being placed)", VoxelPlayerComponent, &VoxelPlayerComponentWatchesInternal::tryGetOnGround, Simulation );
    SW_AUTOMATION_COMPONENT_WATCH( voxelControlYaw, "Voxel.ControlYaw", "Control yaw of the player pawn (radians)", VoxelPlayerComponent, &VoxelPlayerComponentWatchesInternal::tryGetControlYaw, Simulation );
    SW_AUTOMATION_COMPONENT_WATCH( voxelControllerKind, "Voxel.ControllerKind", "PawnControllerKind name of who possesses the player pawn (AI is the auto play controller)", VoxelPlayerComponent, &VoxelPlayerComponentWatchesInternal::tryGetControllerKind, Simulation );
} // namespace sw
