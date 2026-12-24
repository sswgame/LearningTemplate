/**
 * @file ParallelShiftComponent.h
 * @brief 문 없이 맞은편 세계의 같은 자리로 옮겨 갑니다(타이탄폴 2 의 시간 전환처럼 두 세계는 한 씬에 `_offset` 만큼 떨어진 두 벌입니다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class ParallelShiftComponent
     * @brief 버튼을 누를 때마다 자기 오브젝트를 `_offset` 만큼 옮기고, 다시 누르면 되돌립니다. 게임 스레드, 틱 밖에서 옮깁니다.
     */
    REFLECT( Category = "Parallel", DisplayName = "Parallel Shift", Tooltip = "Moves its object to the same place in the other world and back" )
    class SW_KIT_API ParallelShiftComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit ParallelShiftComponent( GameObject& owner );
        ~ParallelShiftComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 맞은편 세계로 옮깁니다. */
        FUNCTION( DevCommand = "parallel.shift", Tooltip = "Move to the same place in the other world" )
        void shift();
        FUNCTION( Watch = "Parallel.Shifted", Tooltip = "1 while the target is in the second world" )
        bool isShifted() const { return _bShifted; }

    private:
        PROPERTY( Category = "Parallel", DisplayName = "World Offset", Units = m, Tooltip = "From the first world to the second one" )
        float3 _offset{ 100.0f, 0.0f, 0.0f };
        PROPERTY( Category = "Input", DisplayName = "Shift Button" )
        hashed_string _shiftButton{};
        PROPERTY( RuntimeState, Category = "Parallel", DisplayName = "Shifted", Tooltip = "Runtime" )
        bool _bShifted{ false }; // NOLINT(sw-bool-flag): 리플렉션 칸이라 주소를 쓴다
        PROPERTY( Transient )
        optional<int32> _shiftIndex;
    };
} // namespace sw
