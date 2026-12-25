/**
 * @file TrafficLaneComponent.h
 * @brief 차로 하나입니다. 같은 오브젝트의 `SplineComponent` 가 진행 방향이고, 다음 차로 목록이 그래프(교차로는 여럿)를 만듭니다. 신호는 차로 끝에 섭니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficRules.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class SplinePath;

    /**
     * @class TrafficLaneComponent
     * @brief 차로 그래프의 한 변입니다. 신호 시계를 흘립니다.
     */
    REFLECT( Category = "Vehicle", DisplayName = "Traffic Lane", Tooltip = "Lane along the spline on this object; next lanes form the graph, the signal stands at its end" )
    class SW_GAME_API TrafficLaneComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( TrafficLaneComponent );

        static constexpr TickGroup kTickGroup = TickGroup::PrePhysics;

        explicit TrafficLaneComponent( GameObject& owner );
        ~TrafficLaneComponent() override = default;

        void onTick( TickContext& context ) override;

        /** @brief 오브젝트 @p pLane 의 차로 곡선(월드)입니다. 스플라인이 없거나 곡선이 비었으면 nullptr 입니다. */
        static const SplinePath* findPath( const GameObject* pLane );

        const vector<GameObjectHandle>& getNextLanes() const { return _listNext; }
        float32                         getSpeedLimit() const { return _speedLimit; }
        /** @brief 지금 신호 색입니다. */
        TrafficLight getLight() const { return _signal.computeLight( _clock ); }
        FUNCTION( Watch = "Traffic.Light", Tooltip = "Signal of the lane on target: 0 green, 1 yellow, 2 red" )
        int32 getLightNumber() const { return static_cast<int32>( getLight() ); }

    private:
        PROPERTY( Category = "Lane", DisplayName = "Next Lanes", Tooltip = "Lanes starting where this one ends (several at an intersection)" )
        vector<GameObjectHandle> _listNext{};
        PROPERTY( Category = "Lane", DisplayName = "Speed Limit", Min = 0.1, Tooltip = "Metres per second" )
        float32 _speedLimit{ 10.0f };
        PROPERTY( Category = "Lane", DisplayName = "Signal" )
        TrafficSignalCycle _signal{};
        PROPERTY( RuntimeState, Min = 0 )
        float32 _clock{ 0.0f };
    };
} // namespace sw
