/**
 * @file VoxelPlayerComponentWatches.cpp
 * @brief `VoxelPlayerComponent` 의 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Tools/Automation/Interface/AutomationComponentWatch.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Base/WorldOrigin.h"

#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelPlayerComponent.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kVoxelPlayerWatchesField{};
        template <>
        constexpr PrivateField<&VoxelPlayerComponent::_startPosition> kVoxelPlayerWatchesField<struct StartPosition>{};

        // 걸은 거리는 테스트 · 감시 값만 쓰는 계산이라 배포 구성에 두지 않는다. 다른 감시 값은 컴포넌트의 FUNCTION( Watch ) 다.
        [[nodiscard]] bool tryGetWalkedDistance( const VoxelPlayerComponent& player, float64& outValue )
        {
            const float3 delta = player.getBody().getPosition() - kVoxelPlayerWatchesField<StartPosition>.read( player )._value;
            outValue           = static_cast<float64>( MathUtil::sqrt( delta._x * delta._x + delta._z * delta._z ) );
            return true;
        }
    } // namespace

    SW_AUTOMATION_WATCH( voxelWalkedDistance, "Voxel.WalkedDistance", "Horizontal distance of the player body from where it was first placed",
                         &AutomationComponentWatch::read<&tryGetWalkedDistance>, Simulation );
} // namespace sw
