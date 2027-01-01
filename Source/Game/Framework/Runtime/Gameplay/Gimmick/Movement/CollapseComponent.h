/**
 * @file CollapseComponent.h
 * @brief 붕괴입니다. 받침이 무너지거나 명령을 받으면 앞선이 나아가며 조각을 떨어뜨립니다(무너지는 건물, 뒤에서 무너져 오는 추격 장면).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Time/Duration.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/TagContainer.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;

    /**
     * @class CollapseComponent
     * @brief 조각(`_pieceTags` 의 키네마틱 강체)을 앞선이 닿는 순서대로 동적 바디로 바꿉니다. 앞선은 이 오브젝트에서 `_direction` 으로 `_speed` 만큼 나아갑니다.
     * @details `_speed` 가 0 이면 한 번에 무너집니다(건물). 0 보다 크면 추격 장면입니다: `_runnerTags` 가 앞선에 잡히면 피해를 주고 멈추며, `_escapeDistance` 를 넘으면 빠져나간 것으로
     *          보고 멈춥니다. 달아나는 쪽이 `_maxLead` 보다 앞서면 앞선이 `_catchUpScale` 배로 따라붙습니다(추격 연출의 고무줄). 시작은 `collapse` 명령이거나,
     *          `_supportTags` 를 가진 서 있는 받침이 `_minSupports` 보다 적어질 때입니다(부서진 받침은 몸이 꺼진다).
     */
    REFLECT( Category = "Gimmick", DisplayName = "Collapse", Tooltip = "Drops tagged pieces along an advancing front (falling building, chase sequence)" )
    class SW_GAME_API CollapseComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( CollapseComponent );

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit CollapseComponent( GameObject& owner );
        ~CollapseComponent() override = default;

        void onTick( TickContext& context ) override;

        /** @brief 붕괴를 시작합니다. 이미 시작했으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Gimmick", DevCommand )
        bool collapse();

    private:
        void queueStep() { ++_pendingStepCount; }
        void advance( GameObjectManager& manager );
        void advanceStep( GameObjectManager& manager );
        bool pollLostSupports( GameObjectManager& manager );
        /** @brief 달아나는 쪽이 `_startDistance` 를 지났으면 true 입니다(추격 장면의 계기). */
        bool pollRunnerPassed( GameObjectManager& manager );
        /** @brief 앞선에 든 조각을 떨어뜨리고 아직 서 있는 조각 수를 돌려줍니다. */
        uint32 dropPieces( GameObjectManager& manager, const float3& origin, const float3& direction );
        /** @brief 앞선의 이번 속도입니다. 가장 가까운 도주자가 @p maxLead(0 = 끔)보다 앞서면 @p catchUpScale 배입니다. */
        FUNCTION( TestCallable )
        static float32 computeFrontSpeed( float32 speed, const optional<float32> nearestLead, float32 maxLead, float32 catchUpScale );

    private:
        PROPERTY( Category = "Collapse", DisplayName = "Piece Tags" )
        TagContainer _pieceTags;
        PROPERTY( Category = "Collapse", DisplayName = "Support Tags" )
        TagContainer _supportTags;
        PROPERTY( Category = "Collapse", DisplayName = "Runner Tags" )
        TagContainer _runnerTags;
        PROPERTY( Category = "Collapse", DisplayName = "Direction", Tooltip = "World direction the front advances in", Meta = "Shape=Arrow, ShapeAxes=World" )
        float3 _direction{ 0.0f, 0.0f, 1.0f };
        PROPERTY( Category = "Collapse", DisplayName = "Radius", Min = 0.0, Units = m, Tooltip = "Horizontal search radius for pieces, supports and runners", Meta = "Shape=Circle, ShapeAxes=Ground" )
        float32 _radius{ 30.0f };
        PROPERTY( Category = "Collapse", DisplayName = "Speed", Min = 0.0, Units = "m/s", Tooltip = "0 drops everything at once" )
        float32 _speed{ 0.0f };
        PROPERTY( Category = "Collapse", DisplayName = "Max Lead", Min = 0.0, Units = m, Tooltip = "A runner further ahead than this speeds the front up (0 = off)" )
        float32 _maxLead{ 0.0f };
        PROPERTY( Category = "Collapse", DisplayName = "Catch Up Scale", Min = 1.0 )
        float32 _catchUpScale{ 1.5f };
        PROPERTY( Category = "Collapse", DisplayName = "Escape Distance", Min = 0.0, Units = m, Tooltip = "A runner past this distance has escaped (0 = no escape)" )
        float32 _escapeDistance{ 0.0f };
        PROPERTY( Category = "Collapse", DisplayName = "Catch Damage", Min = 0.0 )
        float32 _catchDamage{ 1000.0f };
        PROPERTY( Category = "Collapse", DisplayName = "Min Supports", Min = 0, Tooltip = "Collapses when fewer supports than this stand (0 = only on command)" )
        int32 _minSupports{ 0 };
        PROPERTY( Category = "Collapse", DisplayName = "Start Distance", Min = 0.0, Units = m, Tooltip = "Collapses when a runner gets this far along the direction (0 = off)" )
        float32 _startDistance{ 0.0f };

        PROPERTY( RuntimeState, Watch = "Collapse.Front", Tooltip = "Distance the front has advanced" )
        float32 _front{ 0.0f };
        PROPERTY( RuntimeState, Watch = "Collapse.Fallen", Tooltip = "Pieces dropped so far" )
        int32 _fallenCount{ 0 };
        PROPERTY( RuntimeState, Watch = "Collapse.Caught", Tooltip = "Runners caught by the front" )
        int32 _caughtCount{ 0 };
        PROPERTY( RuntimeState, Watch = "Collapse.Escaped", Tooltip = "Runners that reached the escape distance" )
        int32 _escapedCount{ 0 };
        PROPERTY( NoSave )
        vector<GameObject*> _listFound;
        PROPERTY( NoSave )
        uint32 _pendingStepCount{ 0 };
        PROPERTY( RuntimeState )
        uint8 _bStarted : 1;
        PROPERTY( RuntimeState )
        uint8 _bFinished : 1;
    };
} // namespace sw
