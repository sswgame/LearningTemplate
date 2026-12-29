/**
 * @file HeistTargetComponent.h
 * @brief 강도 계획의 목표입니다(GTA 5 의 접근 방식 · 사전 작업 · 동료). 접근 방식 · 사전 작업 · 고용은 플래그이고, 그 점수로 결과가 정해집니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Gameplay/Behavior/FlagName.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"

#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameFlags;
    class Wallet;

    /** @brief 접근 방식 하나입니다. */
    REFLECT()
    struct SW_GAME_API HeistApproach
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Flag that says this approach was chosen" )
        FlagName _flag{};
        PROPERTY( Min = 0, Tooltip = "Preparation and crew score the approach needs" )
        int32 _difficulty{ 1 };
        PROPERTY( Tooltip = "Game actions run when the heist works, separated by ';'", Meta = "GameActionList" )
        string _successActions{};
        PROPERTY( Tooltip = "Game actions run when it fails, separated by ';'", Meta = "GameActionList" )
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

    /** @brief 고용할 수 있는 동료 하나입니다. 비용 · 몫 · 점수는 여기 한 곳에만 적습니다(고용 볼륨은 `_flag` 만 가리킨다). */
    REFLECT()
    struct SW_GAME_API HeistCrewMember
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Flag that says this member is hired; also the member's id" )
        FlagName _flag{};
        PROPERTY( Tooltip = "Role; only one member per role can be hired" )
        hashed_string _role{};
        PROPERTY( Tooltip = "Approach the member helps (its flag); empty helps every approach" )
        FlagName _approach{};
        PROPERTY( Min = 0 )
        int32 _score{ 1 };
        PROPERTY( Min = 0, Tooltip = "Paid when hired" )
        int32 _cost{ 0 };
        PROPERTY( Min = 0, Max = 100, Tooltip = "Percent of the take the member keeps" )
        int32 _sharePercent{ 0 };
    };

    /** @brief 고용 한 번의 결과입니다. `Hired` 가 아니면 플래그 · 지갑을 바꾸지 않았습니다. */
    ENUM()
    enum class HeistHireResult : uint8
    {
        Hired          ENUMERATOR( DisplayName = "Hired." ),
        UnknownMember  ENUMERATOR( DisplayName = "That member is not part of this job." ),
        AlreadyHired   ENUMERATOR( DisplayName = "Already hired." ),
        RoleTaken      ENUMERATOR( DisplayName = "That role is already filled." ),
        ShareOverLimit ENUMERATOR( DisplayName = "The crew's shares would exceed the limit." ),
        NotEnoughMoney ENUMERATOR( DisplayName = "Not enough money to hire." ),
    };

    /**
     * @class HeistTargetComponent
     * @brief 활성자가 들어오면 고른 접근 방식의 사전 작업 · 동료 점수를 견줘 성공 · 실패 동작을 부르고, 성공하면 동료 몫을 뺀 돈을 줍니다.
     * @details 고른 것이 없으면 아무것도 하지 않습니다. 실패하면 접근 방식 플래그를 지워 다시 계획하게 합니다(고용한 동료는 남는다). 성공해야 `_bOnce` 를 씁니다.
     *          돈을 주는 목표는 `_progressFlag` 를 두십시오. 지갑과 같은 월드 상태에 "이미 털었다" 가 남아 불러온 뒤 두 번 받지 않습니다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Heist Target", Tooltip = "Resolves a planned heist from the chosen approach, finished preparations and hired crew" )
    class SW_GAME_API HeistTargetComponent : public TriggerComponent
    {
    public:
        REFLECT_BODY();

        explicit HeistTargetComponent( GameObject& owner );
        ~HeistTargetComponent() override = default;

        /** @brief 이 목표의 동료를 고용합니다(`hireMember`). */
        [[nodiscard]] HeistHireResult hire( GameFlags& flags, Wallet& wallet, const FlagName& member ) const
        {
            return hireMember( flags, wallet, _currency, _listCrew, member, _maxCrewSharePercent );
        }

        FUNCTION( Watch = "Heist.Attempts", Tooltip = "Heists tried on this target" )
        int32 getAttemptCount() const { return _attemptCount; }

    protected:
        [[nodiscard]] bool onVolumeActivated( const GameObject& activator ) override;

    private:
        /** @brief @p approach 에 통하는 끝난 사전 작업의 점수 합입니다. */
        FUNCTION( TestCallable )
        static int32 computeScore( const GameFlags& flags, const vector<HeistPreparation>& listPreparation, const FlagName& approach );
        /** @brief @p approach 에 통하는 고용한 동료의 점수 합입니다. */
        FUNCTION( TestCallable )
        static int32 computeCrewScore( const GameFlags& flags, const vector<HeistCrewMember>& listCrew, const FlagName& approach );
        /** @brief @p take 에서 고용한 동료마다 내림한 몫을 뺀 플레이어 몫입니다(나머지는 플레이어). 0 아래로 내려가지 않습니다. */
        FUNCTION( TestCallable )
        static int64 computePlayerTake( const GameFlags& flags, const vector<HeistCrewMember>& listCrew, int64 take );

        /** @brief @p member 플래그의 동료를 고용합니다. 검사를 모두 지나고 비용을 낸 뒤에만 플래그를 세웁니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static HeistHireResult hireMember( GameFlags& flags, Wallet& wallet, const hashed_string& currency, const vector<HeistCrewMember>& listCrew,
                                           const FlagName& member, int32 maxSharePercent );

    private:
        PROPERTY( Category = "Heist", DisplayName = "Approaches" )
        vector<HeistApproach> _listApproach{};
        PROPERTY( Category = "Heist", DisplayName = "Preparations" )
        vector<HeistPreparation> _listPreparation{};
        PROPERTY( Category = "Heist", DisplayName = "Crew" )
        vector<HeistCrewMember> _listCrew{};
        PROPERTY( Category = "Heist", DisplayName = "Currency", Tooltip = "Currency of the take and the hire costs" )
        hashed_string _currency{};
        PROPERTY( Category = "Heist", DisplayName = "Take", Min = 0, Tooltip = "Money paid when the heist works, before the crew shares" )
        int32 _take{ 0 };
        PROPERTY( Category = "Heist", DisplayName = "Max Crew Share", Min = 0, Max = 100, Tooltip = "Hiring is refused when the shares would add up to more (percent)" )
        int32 _maxCrewSharePercent{ 60 };

        PROPERTY( RuntimeState, Min = 0 )
        int32 _attemptCount{ 0 };
    };
} // namespace sw
