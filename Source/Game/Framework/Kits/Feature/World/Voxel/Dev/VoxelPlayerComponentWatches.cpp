/**
 * @file VoxelPlayerComponentWatches.cpp
 * @brief `VoxelPlayerComponent` 의 자동화 감시 값입니다. `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Dev/Engine/Automation/AutomationComponentWatch.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Feature/World/Voxel/Catalog/VoxelBlockCatalog.h"
#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelGameModeComponent.h"
#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelPlayerComponent.h"
#include "Game/Framework/Runtime/Base/Presentation/GameSound.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Camera/FirstPersonCameraComponent.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    namespace
    {
        // 걸은 거리는 테스트 · 감시 값만 쓰는 계산이라 배포 구성에 두지 않는다. 나머지 셋은 폰이 없으면 값이 없어야 하는데, 반사 감시 값은 "값 없음" 을 낼 길이 없다.
        struct VoxelPlayerComponentWatchesInternal
        {
            [[nodiscard]] static bool tryGetWalkedDistance( const VoxelPlayerComponent& player, float64& outValue )
            {
                const float3 delta = player.getBody().getPosition() - player.getStartPosition()._value;
                outValue           = static_cast<float64>( MathUtil::sqrt( delta._x * delta._x + delta._z * delta._z ) );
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
    SW_AUTOMATION_COMPONENT_WATCH( voxelControlPitch, "Voxel.ControlPitch", "Control pitch of the player pawn (radians, up is +)", VoxelPlayerComponent, &VoxelPlayerComponentWatchesInternal::tryGetControlPitch, Simulation );
    SW_AUTOMATION_COMPONENT_WATCH( voxelControlYaw, "Voxel.ControlYaw", "Control yaw of the player pawn (radians)", VoxelPlayerComponent, &VoxelPlayerComponentWatchesInternal::tryGetControlYaw, Simulation );
    SW_AUTOMATION_COMPONENT_WATCH( voxelControllerKind, "Voxel.ControllerKind", "PawnControllerKind name of who possesses the player pawn (AI is the auto play controller)", VoxelPlayerComponent, &VoxelPlayerComponentWatchesInternal::tryGetControllerKind, Simulation );
} // namespace sw
