/**
 * @file StealthObserverComponent.h
 * @brief 잠입의 관찰자(경비 · 감시 카메라)입니다. 감각으로 들킴 단계를 올리고, 순찰 · 수색 · 경보 · 은신처 뒤지기 · 시체 발견을 합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Character/AI/AIPerception.h"
#include "Game/Framework/Runtime/Character/AI/AwarenessState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    class SceneComponent;

    /**
     * @class StealthObserverComponent
     * @brief 눈은 오브젝트 자리와 앞(+Z)입니다. `_moveSpeed` 가 0 이면 제자리의 감시 카메라이고 `_sweepHalfAngle` 만큼 좌우로 돕니다.
     * @details 자극 원천(`AIStimulusSourceComponent`) 가운데 `_team` 이 아닌 것을 감지하고, 빛(`LightExposure`)이 어두울수록 늦게 알아챕니다. 벽은 물리 광선으로 봅니다.
     *          발각하면 `_alarmRadius` 안의 같은 팀을 부르고, 수색 중에는 `_revealRange` 안의 은신처를 뒤집니다. 쓰러진(`State.Dead`) 관찰자와 꺼진(해킹한) 관찰자는 아무것도 하지 않습니다.
     *          감각 기억은 싣지 않고 단계 · 마지막 자리만 싣습니다(불러온 뒤 다음 감지가 다시 채운다).
     */
    REFLECT( Category = "Stealth", DisplayName = "Stealth Observer", Tooltip = "A guard or camera that grows suspicious, searches and raises the alarm" )
    class SW_GAME_API StealthObserverComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( StealthObserverComponent );

        static constexpr TickGroup kTickGroup = TickGroup::PostPhysics; ///< 이번 프레임에 움직인 자리를 본다

        explicit StealthObserverComponent( GameObject& owner );
        ~StealthObserverComponent() override = default;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;
        /** @brief 순찰 시작점과 마지막으로 감지한 자리를 원점 이동만큼 옮깁니다(감각 기억은 `AIPerception::sense` 가 옮긴다). */
        void onWorldOriginShifted( const float3& delta ) override;

        const AwarenessState& getAwareness() const { return _awareness; }
        /** @brief 꺼진 눈입니다. 범죄의 목격자(`LawWitnessComponent`)도 되지 못합니다. */
        bool isDisabled() const { return _bDisabled != SW_FALSE; }
        /**
         * @brief 추적 세력이 쫓을 자리를 알립니다. 수색 · 발각 중이 아니면 수색을 시작합니다.
         * @details 수색 중에는 자리만 새로 적습니다(매 프레임 불려도 의심도가 되돌아가지 않아 직접 보면 발각까지 오릅니다).
         */
        void chase( const float3& position );

        /** @brief 순찰 시작점 · 마지막 감지 자리를 절대 자리로 싣습니다(저장한 때와 불러온 때의 월드 원점이 다를 수 있다). */
        SW_DECLARE_STATE_IO( StateReadMode::InPlace );

    private:
        /** @brief 한 걸음입니다(틱 뒤 — 남의 오브젝트를 읽고 고친다). */
        FUNCTION( TestCallable )
        void observe( GameObjectManager& manager );
        /** @brief 감지한 것 가운데 이번 걸음의 입력을 고릅니다. 벽 너머와 변장에 속은 것은 보지 못한 것입니다. */
        AwarenessInput collectInput( const GameObjectManager& manager, const float3& eye );
        /** @brief 쓰러진 몸을 찾고, 수색 중이면 가까운 은신처를 뒤집니다. */
        void searchNearby( GameObjectManager& manager, const float3& eye, const float3& forward );
        /** @brief 같은 팀의 가까운 관찰자를 마지막 자리로 부릅니다. */
        FUNCTION( TestCallable )
        void raiseAlarm( GameObjectManager& manager, const float3& eye ) const;
        void move( SceneComponent& scene, float32 deltaTime );
        /** @brief 단계가 바뀌었으면 몸의 외곽선을 바꿉니다(의심 · 수색은 노랑, 발각은 빨강 — 잠입 상태 표시). */
        void showStage();
        /** @brief 같은 오브젝트의 상호작용(해킹 · 차단기)이 끝났습니다. */
        void handleUsed( const GameObject& user );
        /** @brief 끕니다(카메라 해킹 · 차단기 · 제압). 끄면 감각 기억과 단계를 잊습니다. */
        FUNCTION( TestCallable )
        void disable();

    private:
        PROPERTY( Category = "Stealth", DisplayName = "Senses" )
        AIPerceptionSettings _senses{};
        PROPERTY( Category = "Stealth", DisplayName = "Awareness" )
        AwarenessSettings _awarenessSettings{};
        PROPERTY( Category = "Stealth", DisplayName = "Team", Min = 0, Max = 3, Tooltip = "Stimulus sources of this team are ignored" )
        int32 _team{ 1 };
        // shortcut: 순찰은 처음 자리와 그 옆 한 점을 오가는 직선이다(수색 이동도 직선), 경비 AI 를 `NavMeshAgentComponent` 로 몰 때 올린다
        PROPERTY( Category = "Patrol", DisplayName = "Patrol Offset", Units = m, Tooltip = "Walks between the start position and start plus this while unaware; zero stands still", Meta = "Shape=Point, ShapeAxes=World" )
        float3 _patrolOffset{};
        PROPERTY( Category = "Patrol", DisplayName = "Move Speed", Min = 0.0, Tooltip = "0 for a camera" )
        float32 _moveSpeed{ 2.0f };
        PROPERTY( Category = "Patrol", DisplayName = "Sweep Half Angle", Min = 0.0, Max = 180.0, Tooltip = "Looks left and right while unaware and standing", Meta = "Shape=None" )
        Radians _sweepHalfAngle{ Radians::fromDegrees( 0.0f ) };
        PROPERTY( Category = "Patrol", DisplayName = "Sweep Period", Min = 0.1, Units = s )
        Duration _sweepPeriod{ Duration::fromSeconds( 6 ) };
        PROPERTY( Category = "Search", DisplayName = "Search Radius", Min = 0.0, Units = m, Meta = "Shape=Sphere" )
        float32 _searchRadius{ 3.0f };
        PROPERTY( Category = "Search", DisplayName = "Reveal Range", Min = 0.0, Units = m, Tooltip = "Hiding spots this close are opened while searching; 0 never opens them", Meta = "Shape=Circle, ShapeAxes=Ground" )
        float32 _revealRange{ 1.5f };
        PROPERTY( Category = "Search", DisplayName = "Alarm Radius", Min = 0.0, Units = m, Meta = "Shape=Sphere" )
        float32 _alarmRadius{ 15.0f };

        PROPERTY( CustomSave )
        AwarenessState _awareness{}; ///< 마지막 자리가 있어 손으로 절대 자리를 싣는다(`serializeState`)
        PROPERTY( RuntimeState, DefaultName )
        hashed_string _stageName{ "Unaware" }; ///< 감시 · 시나리오가 읽는 단계 이름
        PROPERTY( RuntimeState )
        hashed_string _targetName{}; ///< 지금 보는 대상(없으면 빈 이름)
        PROPERTY( CustomSave, Meta = "Shape=None" )
        float3 _homePosition{}; ///< 순찰의 시작점(처음 감지한 자리)
        PROPERTY( RuntimeState, Min = 0 )
        int32 _patrolIndex{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _searchIndex{ 0 };
        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _sweepTime{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _baseYaw{ 0.0f }; ///< 둘러보기의 가운데(처음 본 방향)
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bHomeRead{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1, Category = "Stealth", DisplayName = "Disabled" )
        uint8 _bDisabled{ SW_FALSE };

        PROPERTY( NoSave )
        AIPerception _perception;
        PROPERTY( NoSave )
        float32 _frameTime{ 0.0f };
        PROPERTY( NoSave )
        AwarenessLevel _shownStage{ AwarenessLevel::Unaware }; ///< 외곽선에 마지막으로 옮긴 단계
        Subscription   _usedSubscription{};
    };
} // namespace sw
