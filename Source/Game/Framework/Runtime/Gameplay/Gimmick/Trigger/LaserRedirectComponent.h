/**
 * @file LaserRedirectComponent.h
 * @brief 빛 굴절 큐브입니다(포탈 2). 레이저가 이 오브젝트에 맞으면 오브젝트의 앞(+Z)으로 다시 나갑니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class IRaycastQuery;

    /**
     * @class LaserRedirectComponent
     * @brief 표식입니다. 레이저 트리거(`GimmickComponent` 의 `Laser`)는 이것을 가진 물체에 맞으면 그 자리에서 앞으로 남은 거리를 잇습니다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Laser Redirect", Tooltip = "Sends a gimmick laser on along this object's forward axis" )
    class SW_GAME_API LaserRedirectComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr uint32 kMaxBounce = 8; ///< 마주 보는 큐브의 고리를 끊는다

        explicit LaserRedirectComponent( GameObject& owner );
        ~LaserRedirectComponent() override = default;

        /**
         * @brief @p origin 에서 @p direction 으로 @p range 까지 쏜 레이저가 막는 물체에 닿으면 true 입니다. 굴절 큐브는 막는 것으로 치지 않고 방향만 바꿉니다.
         * @details 굴절 횟수가 `kMaxBounce` 를 넘으면 닿지 않은 것으로 칩니다.
         */
        [[nodiscard]] static bool traceBlocked( const IRaycastQuery& query, const GameObjectManager& manager, const float3& origin, const float3& direction, float32 range,
                                                uint64 ignoreObjectID );
    };
} // namespace sw
