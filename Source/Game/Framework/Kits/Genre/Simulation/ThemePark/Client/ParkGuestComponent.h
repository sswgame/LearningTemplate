/**
 * @file ParkGuestComponent.h
 * @brief 손님 한 명의 모습 — 디렉터 시뮬레이션의 같은 번호 손님을 따라 자리 · 보임 · 기분 색을 맞춥니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Base/GameMode/GameComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectHandle;

    /**
     * @class ParkGuestComponent
     * @brief `TickGroup::PostUpdate` 에서 디렉터를 읽기만 하고 자기 오브젝트의 메시에만 씁니다. 디렉터는 핸들로 들고 매 프레임 풉니다.
     * @details 손님 수가 줄면 남는 칸은 숨깁니다(오브젝트를 만들고 지우지 않는 풀). 탄 손님 · 떠난 손님도 숨깁니다.
     */
    REFLECT( Category = "ThemePark", DisplayName = "Park Guest View", Tooltip = "Follows one guest of the park game mode's simulation" )
    class SW_KIT_CLIENT_API ParkGuestComponent : public GameComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate; ///< 디렉터(PrePhysics)가 이 프레임의 시뮬레이션을 끝낸 뒤에 읽는다.

        explicit ParkGuestComponent( GameObject& owner );
        ~ParkGuestComponent() override = default;

        void onTick( TickContext& context ) override;

        /** @brief 따라갈 디렉터와 손님 번호를 정합니다(공원 뷰가 스폰한 뒤 부른다). */
        void assignGuest( GameObjectHandle gameMode, int32 guestIndex );

    private:
        PROPERTY( Category = "Guest", DisplayName = "Guest Index", Tooltip = "Slot in the simulation's guest list" )
        int32 _guestIndex{ constant::invalid_index::kInt32 };
        PROPERTY( Category = "Guest", DisplayName = "Height Offset", Tooltip = "Lift above the walking point", Units = m )
        float32 _heightOffset{ 0.45f };
        PROPERTY( Transient )
        float3 _lastPosition; ///< 직전 시뮬레이션 자리(바라보는 쪽을 정한다)
        PROPERTY( Transient )
        float32 _yaw;
    };
} // namespace sw
