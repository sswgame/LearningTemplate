/**
 * @file NeedsComponent.h
 * @brief 욕구 수치를 가진 캐릭터(주민 · 손님 · 생존자)의 컴포넌트입니다. 시간 · 환경을 흘리고, 단계의 `AbilityEffect` 를 걸고 풀며, 자율 행동을 고릅니다.
 * @details 정의는 `NeedCatalog`(`*.needs.xml`), 값은 상태 칸 `NeedSet` 이다. 단계 효과는 같은 오브젝트의 `AbilitySystemComponent` 에 걸고, 값에서 바로 다시 맞추므로
 *          세이브를 읽은 뒤에도 겹쳐 걸리지 않는다. 그래서 단계 효과는 지속(Infinite) 이펙트이고 욕구 단계만 쓰는 id 여야 한다.
 *          자율 행동은 사물(`NeedStationComponent`)이 내놓는 행동을 점수와 거리로 골라 그 슬롯(`SmartObjectComponent`)을 차지하고 한다(심즈). 같은 오브젝트에
 *          내비메시 에이전트(`NavMeshAgentComponent`)가 있으면 자리까지 걸어간다. 에이전트를 부리는 다른 조종자(AI)와 함께 두지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/ITimeCatchUp.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Runtime/Character/Movement/IMovementConstraintSource.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedSet.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AbilityCatalog;
    class GameObjectManager;

    /**
     * @class NeedsComponent
     * @brief 욕구 수치를 시간에 따라 흘리는 컴포넌트입니다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Needs", Tooltip = "Survival and life needs (hunger, sleep, hygiene, temperature, sanity...) defined by a .needs.xml catalog; stages apply ability effects" )
    class SW_GAME_API NeedsComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( NeedsComponent );

        explicit NeedsComponent( GameObject& owner );
        ~NeedsComponent() override = default;

        /** @brief 카탈로그를 받고, 값이 없으면 처음 상태를 만듭니다. */
        void onBeginPlay() override;
        void onTick( TickContext& context ) override;
        /** @brief 스트리밍으로 내려가 있던 시간을 한 번에 흘립니다(`_bCatchUp` 일 때). 단계 효과 · 자율 행동은 다음 틱이 맞춘다. */
        void catchUpTime( GameSeconds away );

        /** @brief 코드에서 표를 정합니다(테스트 · 코드로 세우는 캐릭터). 값은 처음 상태가 됩니다. */
        void setCatalog( SharedAssetRef<NeedCatalog> pCatalog );
        /** @brief 환경 값 하나를 둡니다(날씨 · 지형 · 모닥불이 부른다). */
        void setEnvironment( const hashed_string& name, float32 value );
        /** @brief 행동 하나를 합니다(먹기 · 잠 · 목욕). 표가 없거나 없는 행동이면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool applyAction( const hashed_string& actionID, float32 age = 0.0f );

        const NeedSet& getNeeds() const { return _needs; }
        /** @brief 수치 하나의 비율(0..1)입니다. 표가 없거나 표에 없는 수치면 1(멀쩡함)입니다. */
        FUNCTION( Watch = "Needs.Ratio", Tooltip = "Value of the need (key) as a ratio of its maximum on target (0..1); 1 when the table lacks it" )
        float32 getRatio( const hashed_string& needID ) const;
        /** @brief 켜진 단계의 `moveSpeed` 배율을 이동 제약으로 냅니다(이동기가 `IMovementConstraintSource` 포트로 읽는다). */
        [[nodiscard]] MovementConstraint getMovementConstraint() const;

        FUNCTION( Watch = "Needs.LowestRatio", Tooltip = "Lowest need value as a ratio of its maximum (0..1)" )
        float32 getLowestRatio() const;

    private:
        FUNCTION( TestCallable )
        const NeedCatalog* findUsableCatalog() const;
        /** @brief 하던 행동의 남은 시간을 흘리고, 한가하면 틱 뒤에 자율 행동을 고릅니다. */
        void updateAutonomy( const NeedCatalog& catalog, float32 units, TickContext& context );
        /**
         * @brief 후보 (행동, 자리) 가운데 점수(행동 점수 / (1 + 행동의 거리 감쇠 × 거리))가 가장 높은 것을 고르고, 자리의 슬롯을 차지해 시작합니다(게임 스레드, 틱 뒤).
         * @details 자리(`NeedStationComponent`)는 조건이 맞는 공짜 줄만 봅니다. 그 행동을 하는 닿을 수 있는 자리가 없고 행동이 자리를 요구하지 않으면 선 자리에서 합니다
         *          (차 있는 자리만 있으면 선 자리에서 하지 않는다). 걷지 못하는 캐릭터는 `_stationReach` 안의 자리만 닿고, 걸어갔다 닿지 못한 자리(`_listUnreachableStation`)는 닿을 수 없는 자리로 봅니다.
         */
        void chooseAction( GameObjectManager& manager );
        /** @brief 고른 행동의 자리로 걸어가는 동안을 봅니다. 닿으면 행동을 시작하고, 닿을 수 없으면 그 자리를 후보에서 빼고 그만둡니다. */
        void updateWalk( TickContext& context );
        /** @brief 차지한 슬롯(슬롯이 없으면 자리)을 목적지로 겁니다. 자리가 사라졌으면 그만둡니다. */
        void walkToStation( GameObjectManager& manager );
        /** @brief 차지한 슬롯을 비우고 자리의 연출을 되돌립니다(게임 스레드, 틱 뒤). */
        void leaveStation( GameObjectManager& manager );
        /** @brief 지금 켜진 단계의 이펙트만 걸려 있게 맞춥니다. */
        void refreshStageEffects( const NeedCatalog& catalog );
        /** @brief 표의 `<BodyChannel>` 값을 같은 오브젝트의 `CharacterAppearanceComponent` 에 넘깁니다(없으면 아무것도 하지 않는다). */
        FUNCTION( TestCallable )
        void applyBodyChannels( const NeedCatalog& catalog, TickContext* pContext );
        /** @brief 켜진 단계들의 @p name 배율입니다(이동 속도 · 조준 흔들림). 없으면 1 입니다. */
        float32 computeModifier( const hashed_string& name ) const;

    private:
        PROPERTY( Category = "Needs", DisplayName = "Catalog", Tooltip = "Need definitions (*.needs.xml)" )
        AssetRef<NeedCatalog> _catalog{};
        PROPERTY( Category = "Needs", Min = 0.001, Tooltip = "Game seconds in one time unit of the catalog rates" )
        float32 _secondsPerUnit{ 60.0f };
        PROPERTY( Category = "Needs", Min = 0.0, Max = 1.0, Tooltip = "Autonomy acts while the lowest need ratio is below this", Units = ratio )
        float32 _autonomyThreshold{ 0.35f };
        PROPERTY( Category = "Needs", Min = 0.1, Units = m, Tooltip = "How close autonomy has to be to a Need Station to use it; without a navmesh agent only stations this close are used", Meta = "Shape=Circle, ShapeAxes=Ground" )
        float32 _stationReach{ 1.5f };
        PROPERTY( Category = "Needs", Tooltip = "Needs keep flowing while the object is streamed out (applied when it comes back)" )
        uint8 _bCatchUp{ SW_FALSE };
        PROPERTY( Category = "Needs", Min = 0, Max = 1, Tooltip = "Picks and applies the most useful action by itself when a need runs low" )
        uint8 _bAutonomy{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bWalking{ SW_FALSE }; ///< 그 행동을 할 자리로 걸어가는 중(남은 시간은 닿은 뒤에 흐른다)
        PROPERTY( Interface = ITimeCatchUp )
        TimeCatchUpPort<NeedsComponent> _catchUpPort{ *this };
        PROPERTY( Interface = IMovementConstraintSource )
        MovementConstraintPort<NeedsComponent> _movementConstraintPort{ *this };
        PROPERTY( Category = "Needs", Tooltip = "Environment values the stresses read (cold, heat, darkness, campfire...)" )
        vector<NeedInput> _listEnvironment{};
        PROPERTY( RuntimeState )
        NeedSet _needs{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _actionCount{ 0 };
        PROPERTY( RuntimeState )
        hashed_string _busyAction{}; ///< 자율 행동이 하는 중인 행동(비었으면 한가하다)
        PROPERTY( RuntimeState )
        float32 _busyUnits{ 0.0f }; ///< 그 행동이 끝날 때까지 남은 시간 단위
        PROPERTY( RuntimeState )
        GameObjectHandle _busyStation{}; ///< 그 행동을 하려고 고른 자리(없으면 선 자리)
        PROPERTY( RuntimeState )
        hashed_string _busyMontage{}; ///< 그 자리에 닿으면 트는 연출
        PROPERTY( RuntimeState )
        vector<GameObjectHandle> _listUnreachableStation{}; ///< 걸어서 닿지 못한 자리. 자율 행동을 하나 마치거나 고를 것이 없으면 비워 다시 본다(그 사이 길이 열렸을 수 있다)
        PROPERTY( RuntimeState )
        hashed_string _resumeState{}; ///< 연출 전의 애니메이터 상태(연출 중일 때만)

        SharedAssetRef<NeedCatalog> _pCatalog;                   ///< `_catalog` 을 읽은 판
        const AbilityCatalog*       _pCheckedEffects{ nullptr }; ///< 단계 이펙트를 검사한 어빌리티 표
    };
} // namespace sw
