/**
 * @file HeistTargetComponent.h
 * @brief 강도 계획의 목표입니다(GTA 5 의 접근 방식 · 사전 작업). 접근 방식과 사전 작업은 플래그이고, 그 점수로 결과가 정해집니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Gameplay/Behavior/FlagName.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"

#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameFlags;

    /** @brief 접근 방식 하나입니다. */
    REFLECT()
    struct SW_GAME_API HeistApproach
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Flag that says this approach was chosen" )
        FlagName _flag{};
        PROPERTY( Min = 0, Tooltip = "Preparation score the approach needs" )
        int32 _difficulty{ 1 };
        PROPERTY( Tooltip = "Game actions run when the heist works, separated by ';'" )
        string _successActions{};
        PROPERTY( Tooltip = "Game actions run when it fails, separated by ';'" )
        string _failActions{};
    };

    /** @brief 사전 작업 하나입니다. */
    REFLECT()
    struct SW_GAME_API HeistPreparation
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Flag that says the preparation is done" )
        FlagName _flag{};
        PROPERTY( Tooltip = "Approach it helps (its flag); empty helps every approach" )
        FlagName _approach{};
        PROPERTY( Min = 0 )
        int32 _score{ 1 };
    };

    /**
     * @class HeistTargetComponent
     * @brief 활성자가 들어오면 고른 접근 방식의 사전 작업 점수를 견줘 성공 · 실패 동작을 부릅니다.
     * @details 고른 것이 없으면 아무것도 하지 않습니다. 실패하면 접근 방식 플래그를 지워 다시 계획하게 합니다. 성공해야 `_bOnce` 를 씁니다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Heist Target", Tooltip = "Resolves a planned heist from the chosen approach and finished preparations" )
    class SW_GAME_API HeistTargetComponent : public TriggerComponent
    {
    public:
        REFLECT_BODY();

        explicit HeistTargetComponent( GameObject& owner );
        ~HeistTargetComponent() override = default;

        /** @brief @p approach 에 통하는 끝난 사전 작업의 점수 합입니다. */
        static int32 computeScore( const GameFlags& flags, const vector<HeistPreparation>& listPreparation, const FlagName& approach );

        FUNCTION( Watch = "Heist.Attempts", Tooltip = "Heists tried on this target" )
        int32 getAttemptCount() const { return _attemptCount; }

    protected:
        [[nodiscard]] bool onVolumeActivated( const GameObject& activator ) override;

    private:
        PROPERTY( Category = "Heist", DisplayName = "Approaches" )
        vector<HeistApproach> _listApproach{};
        PROPERTY( Category = "Heist", DisplayName = "Preparations" )
        vector<HeistPreparation> _listPreparation{};

        PROPERTY( RuntimeState, Min = 0 )
        int32 _attemptCount{ 0 };
    };
} // namespace sw
