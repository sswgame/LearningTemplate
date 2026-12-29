/**
 * @file TrafficVehicleComponent.h
 * @brief 차로를 따라 다니는 통행 차입니다. 카메라에 가까우면 `KinematicVehicleComponent` 를 몰고, 멀면 차로 위 거리만 진행합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/SlotHandle.h"
#include "Core/Math/DeterministicRandom32.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class TrafficLaneComponent;
    class SplinePath;
    struct TrafficLaneSpot;

    /**
     * @class TrafficVehicleComponent
     * @brief 통행 AI 입니다. 같은 차로 · 다음 차로의 앞차, 합류하는 차, 차로 끝 신호를 보고 속도를 정하고, 교차로에서는 다음 차로를 씨앗 난수로 고릅니다.
     * @details 가까운 차는 `KinematicVehicleComponent` 에 운전 입력을 넣는다(차 튜닝 · 손상이 그대로 먹는다). 먼 차는 그 컴포넌트를 끄고 루트를 차로 위에 놓는다
     *          (Mass Traffic 의 LOD 자리). 가까움의 경계에는 여유(`_nearHysteresis`)를 둬 경계에서 번갈아 바뀌지 않는다. 다른 차 · 차로를 읽어 틱 뒤에 움직인다.
     *          운전석(`VehicleSeatComponent`)에 누가 앉으면 차로를 떠나 그 사람의 차가 되고, 내린 뒤에도 그 자리에 선다(GTA 의 빼앗긴 차). `placeOnLane` 이 다시 통행에 넣는다.
     *          떠난 차가 차로에 걸쳐 있으면 뒤차는 그 뒤에 선다(자리를 차로에 내려 두 차의 폭 `_width` 로 가린다).
     */
    REFLECT( Category = "Vehicle", DisplayName = "Traffic Vehicle", Tooltip = "Drives along traffic lanes: full vehicle near the camera, position only far away" )
    class SW_GAME_API TrafficVehicleComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( TrafficVehicleComponent );

        static constexpr TickGroup kTickGroup = TickGroup::PrePhysics;

        explicit TrafficVehicleComponent( GameObject& owner );
        ~TrafficVehicleComponent() override = default;

        void onRegister( GameObjectManager& manager ) override;
        void onPostLoad() override;
        void onUnregister( GameObjectManager& manager ) override;
        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

        FUNCTION( Watch = "Traffic.Far", Tooltip = "The traffic car on target only advances along its lane" )
        bool isFar() const { return _bFar == SW_TRUE; }

        /**
         * @brief 차를 @p spot 에 세우고(거리는 차로 길이로 자른다) @p seed(1 이상)로 갈림길 난수를 다시 시작합니다. 실행 중에 만든 차를 도로에 올릴 때 부릅니다(틱 밖).
         * @return 그 차로에 곡선이 없거나 차에 장면 루트가 없으면 아무것도 바꾸지 않고 false 입니다.
         */
        [[nodiscard]] bool placeOnLane( const TrafficLaneSpot& spot, uint32 seed );
        /** @brief 켜면 그 자리에 서서 뒤차를 막습니다(봉쇄). 끄면 다시 달립니다. */
        void setStopped( bool bStopped ) { _bStopped = bStopped ? SW_TRUE : SW_FALSE; }

    private:
        friend struct TrafficVehicleComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 차로 · 앞차 · 신호를 읽고 한 프레임 움직입니다(틱 뒤). */
        void drive( GameObjectManager& manager, float32 deltaSeconds );
        /** @brief 차로 · 통행 입력을 놓아 운전석의 의도로 움직이게 합니다. 멀리서 꺼 둔 차체는 지금 자리에서 다시 켭니다. */
        void leaveLane();
        /** @brief 같은 차로(@p path) · 다음 차로의 앞차와, 같은 다음 차로로 먼저 들어갈 옆 차로 차까지의 빈 거리(간격을 뺀 값)입니다. @p desiredSpeed 에서 설 거리 밖의 차는 보지 않습니다. */
        float32 computeLeaderDistance( const GameObjectManager& manager, const SplinePath& path, float32 desiredSpeed ) const;
        /** @brief 차로를 떠난 @p other 의 자리를 곡선 @p path 에 내린 거리입니다. 두 차의 폭이 겹치지 않으면 `TrafficRules::kNoLimit` 입니다. */
        float32 computeLaneDistanceTo( const TrafficVehicleComponent& other, const SplinePath& path ) const;
        /** @brief 다음 차로가 같은 @p other 가 나보다 먼저 합류하면 true 입니다. 틱이 시작될 때 차로 끝에 가까운 차가 먼저고, 자기 신호에 서는 차는 비켜 준 것으로 봅니다. */
        bool shouldWaitForMerge( const GameObjectManager& manager, const TrafficVehicleComponent& other, float32 laneLength ) const;
        /** @brief 카메라 거리로 가까움 · 멂을 바꾸고, 바뀔 때 모터를 잇거나 끕니다. */
        void updateDetail( GameObjectManager& manager, const SplinePath& path );
        /** @brief 다음 차로를 고릅니다(없으면 빈 핸들). */
        void pickNextLane( const TrafficLaneComponent& lane );
        /** @brief 누가 운전석에 앉아 통행을 떠난 차인지 돌려줍니다. */
        bool isTaken() const { return _bTaken == SW_TRUE; }

    private:
        PROPERTY( Category = "Traffic", DisplayName = "Lane", Tooltip = "Object with the traffic lane the car starts on" )
        GameObjectHandle _lane{};
        PROPERTY( Category = "Traffic", DisplayName = "Start Distance", Min = 0.0, Units = m )
        float32 _distance{ 0.0f };
        PROPERTY( Category = "Traffic", DisplayName = "Desired Speed", Min = 0.1, Tooltip = "Metres per second; the lane limit caps it" )
        float32 _desiredSpeed{ 10.0f };
        PROPERTY( Category = "Traffic", DisplayName = "Length", Min = 0.1, Units = m )
        float32 _length{ 4.0f };
        PROPERTY( Category = "Traffic", DisplayName = "Width", Min = 0.1, Units = m, Tooltip = "Cars that left traffic block a lane they overlap by this width" )
        float32 _width{ 2.0f };
        PROPERTY( Category = "Traffic", DisplayName = "Near Distance", Min = 0.0, Units = m )
        float32 _nearDistance{ 60.0f };
        PROPERTY( Category = "Traffic", DisplayName = "Near Hysteresis", Min = 0.0, Units = m )
        float32 _nearHysteresis{ 10.0f };
        PROPERTY( Category = "Traffic", DisplayName = "Seed", Min = 1, Tooltip = "Seed of the turn choice at intersections" )
        uint32 _seed{ DeterministicRandom32::kDefaultSeed };

        PROPERTY( RuntimeState )
        GameObjectHandle _nextLane{};
        PROPERTY( RuntimeState, Min = 0, Watch = "Traffic.Speed", Tooltip = "Speed (m/s) of the traffic car on target" )
        float32 _speed{ 0.0f };
        PROPERTY( RuntimeState, Min = 0, Watch = "Traffic.LaneCount", Tooltip = "Lanes the traffic car on target has finished" )
        int32 _finishedLaneCount{ 0 };
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{ DeterministicRandom32::kDefaultSeed };
        PROPERTY( NoSave )
        float32 _frameSeconds{ 0.0f }; ///< 이번 틱의 시간(틱 뒤 `drive` 가 읽는다)
        PROPERTY( NoSave )
        float32 _tickDistance{ 0.0f }; ///< 이번 틱이 시작될 때의 `_distance`. 합류 차례를 정한다
        PROPERTY( NoSave )
        SlotHandle _spatialEntry{}; ///< 씬 공간 색인의 항목(반 크기는 차 길이의 절반)
        PROPERTY( RuntimeState )
        uint8 _bFar : 1;
        PROPERTY( RuntimeState )
        uint8 _bStopped : 1;
        PROPERTY( RuntimeState )
        uint8                  _bTaken   : 1;
        [[maybe_unused]] uint8 _reserved : 5;
    };
} // namespace sw
