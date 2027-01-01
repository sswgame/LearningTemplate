/**
 * @file PayloadComponent.h
 * @brief 호위 화물입니다. 미는 편이 곁에 있으면 경로를 따라 가고, 막는 편이 있으면 멈추며, 오래 비면 마지막 확보 지점까지 뒤로 흐릅니다(오버워치 호위).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Time/Duration.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/TagContainer.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;

    /**
     * @class PayloadComponent
     * @brief 화물 하나입니다. 경로는 시작 자리에서의 오프셋 점들이고, 간 거리(`_distance`)가 상태의 정본입니다.
     */
    REFLECT( Category = "Match", DisplayName = "Payload", Tooltip = "Escorted cart: moves while pushers are near and no blockers, rolls back to the checkpoint when left alone" )
    class SW_GAME_API PayloadComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit PayloadComponent( GameObject& owner );
        ~PayloadComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

    private:
        void queueStep() { ++_pendingStepCount; }
        /** @brief 곁의 사람을 세고 쌓인 걸음만큼 옮깁니다. 게임 스레드, 틱 밖. */
        void advance( GameObjectManager& manager );
        /** @brief 경로 점(시작 자리에서의 오프셋)을 따라 @p distance 만큼 간 오프셋입니다. 첫 점 앞에는 원점이 있습니다. 길이 밖은 끝값입니다. */
        FUNCTION( TestCallable )
        static float3 samplePath( const vector<float3>& listPoint, float32 distance );
        /** @brief 원점에서 점들을 차례로 지나는 전체 길이입니다. */
        FUNCTION( TestCallable )
        static float32 computePathLength( const vector<float3>& listPoint );

    private:
        PROPERTY( Category = "Payload", DisplayName = "Path Points", Tooltip = "Offsets from the start position the cart passes in order", Units = m, Meta = "Shape=Points, ShapeAxes=World" )
        vector<float3> _listPathPoint{};
        PROPERTY( Category = "Payload", DisplayName = "Checkpoints", Tooltip = "Distances along the path the cart never rolls back past", Units = m )
        vector<float32> _listCheckpoint{};
        PROPERTY( Category = "Payload", DisplayName = "Radius", Min = 0.0, Units = m, Meta = "Shape=Sphere" )
        float32 _radius{ 4.0f };
        PROPERTY( Category = "Payload", DisplayName = "Speed", Min = 0.0, Units = "m/s" )
        float32 _speed{ 1.0f };
        PROPERTY( Category = "Payload", DisplayName = "Rollback Speed", Min = 0.0, Units = "m/s" )
        float32 _rollbackSpeed{ 0.5f };
        PROPERTY( RuntimeState, Category = "Payload", DisplayName = "Distance", Tooltip = "Runtime" )
        float32 _distance{ 0.0f };
        PROPERTY( Category = "Payload", DisplayName = "Pusher Tags" )
        TagContainer _pusherTags{};
        PROPERTY( Category = "Payload", DisplayName = "Blocker Tags" )
        TagContainer _blockerTags{};

        PROPERTY( RuntimeState, Category = "Payload", DisplayName = "Checkpoint Distance", Tooltip = "Runtime" )
        float32 _checkpointDistance{ 0.0f };
        PROPERTY( RuntimeState, Category = "Payload", DisplayName = "Pusher Count", Tooltip = "Runtime" )
        int32 _pusherCount{ 0 };
        PROPERTY( RuntimeState, Category = "Payload", DisplayName = "Blocker Count", Tooltip = "Runtime" )
        int32 _blockerCount{ 0 };
        PROPERTY( RuntimeState, Category = "Payload", DisplayName = "Reached End", Tooltip = "Runtime" )
        uint8 _bReachedEnd : 1;
        PROPERTY( RuntimeState, Units = s )
        Duration _idleTime{};
        PROPERTY( RuntimeState )
        float3 _startPosition{}; ///< 월드 원점 0 기준
        PROPERTY( RuntimeState )
        int32 _pendingStepCount{ 0 };
        PROPERTY( NoSave )
        vector<GameObject*> _listTagged{};
    };
} // namespace sw
