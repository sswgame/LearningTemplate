/**
 * @file LifeCareerComponent.h
 * @brief 인생 단계 · 노화와 직업입니다(심즈 4). 날이 지나면 나이가 들어 단계가 바뀌고, 하루 한 번 일해 성과를 쌓아 승진합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LifeSkillComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 인생 단계 하나입니다. 적은 순서로 지나며, 마지막 단계의 날이 다하면 삶이 끝나고 다음 세대가 첫 단계부터 잇습니다. */
    REFLECT()
    struct SW_GAME_API LifeStageDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Stage name" )
        hashed_string _id{};
        PROPERTY( Min = 0, Tooltip = "Days spent in the stage; 0 = stays forever" )
        int32 _days{ 0 };
        PROPERTY( Tooltip = "Whether a job can be held; entering a stage without it retires the worker" )
        bool _bEmployable{ true };
    };

    /** @brief 직급 하나입니다. */
    REFLECT()
    struct SW_GAME_API LifeCareerLevelDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0, Tooltip = "Money per shift" )
        int32 _pay{ 0 };
        PROPERTY( Tooltip = "Life skill needed to be promoted into this level" )
        LifeSkillKind _skill{ LifeSkillKind::Gathering };
        PROPERTY( Min = 1, Tooltip = "Level of that skill needed" )
        int32 _skillLevel{ 1 };
    };

    /** @brief 직업 하나입니다. */
    REFLECT()
    struct SW_GAME_API LifeCareerDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Career name" )
        hashed_string _id{};
        PROPERTY( Name = "levels", Tooltip = "Levels from the entry job upwards" )
        vector<LifeCareerLevelDef> _listLevel{};
    };

    /**
     * @class LifeCareerComponent
     * @brief 조종자 오브젝트에 두어 `LifeSkillComponent`(승진 조건) · `NeedsComponent`(기분) · `WalletComponent`(급여)와 함께 씁니다.
     * @details 근무 한 번의 성과는 `_shiftPerformance * 기분` 이고 기분은 가장 낮은 욕구 비율이다(욕구가 없으면 `getLowestRatio` 계약대로 1).
     *          성과가 100 이고 다음 직급의 기술이 되면 승진하고, 결근한 날마다 `_missedShiftLoss` 를 잃는다. 날은 게임 시계에서 읽는다.
     *          삶이 끝나면 다음 세대가 첫 단계에서 잇는다(심즈의 가계 이어 하기). 직업 · 성과는 물려받지 않고, 지갑 · 생활 기술은 같은 오브젝트의 것이라 남는다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Life Career", Tooltip = "Life stages with aging and a job with daily shifts and promotions" )
    class SW_GAME_API LifeCareerComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( LifeCareerComponent );

        /** @brief 나이와 직업을 코덱 상태로도 싣는다. */
        static constexpr bool  kStateBytesRoot   = true;
        static constexpr int32 kFullPerformance  = 100;
        static constexpr int32 kStartPerformance = 50;
        static constexpr int32 kNoDay            = -1;

        explicit LifeCareerComponent( GameObject& owner );
        ~LifeCareerComponent() override = default;

        void onTick( TickContext& context ) override;
        SW_DECLARE_STATE_IO_OR_REVERT();

        /** @brief 데이터를 더합니다(코드 · 테스트). 장면은 같은 목록에 적습니다. */
        void addStage( const LifeStageDef& stage ) { _listStage.push_back( stage ); }
        void addCareer( const LifeCareerDef& career ) { _listCareer.push_back( career ); }

        /** @brief 게임 시계의 날이 @p day 가 됐습니다. 처음 부른 날은 기준만 잡고, 지난 날만큼 나이가 듭니다. 지난 날 수를 반환합니다. */
        int32 advanceDay( int32 day );
        /** @brief 직업 @p careerID 의 첫 직급에 들어갑니다. 일할 수 없는 단계이거나 모르는 직업이면 false 입니다. */
        bool joinCareer( const hashed_string& careerID );
        /** @brief 오늘 근무를 합니다. 급여를 반환하고, 직업이 없거나 오늘 이미 일했으면 값이 없습니다. @p mood 는 0..1, @p skills 는 승진 조건입니다. */
        optional<int32> takeShift( float32 mood, const LifeSkillComponent* pSkills );

        /** @brief 지금 단계입니다. 단계 목록이 비었으면 nullptr 입니다. */
        const LifeStageDef* findStage() const;
        FUNCTION( Watch = "Career.Stage", Tooltip = "Life stage name, empty without stages" )
        hashed_string getStageName() const;
        FUNCTION( Watch = "Career.Generation", Tooltip = "Generation of the family line, from 1" )
        int32 getGeneration() const { return _generation; }
        FUNCTION( Watch = "Career.AgeDays", Tooltip = "Days lived" )
        int32 getAgeDays() const { return _ageDays; }
        FUNCTION( Watch = "Career.Level", Tooltip = "Job level from 1, 0 without a job" )
        int32 getCareerLevel() const { return _career.empty() ? 0 : _careerLevel + 1; }
        FUNCTION( Watch = "Career.Performance", Tooltip = "Performance towards the next level (0..100)" )
        int32 getPerformance() const { return _performance; }
        FUNCTION( Watch = "Career.Earned", Tooltip = "Money earned by shifts" )
        int32 getEarned() const { return _earned; }
        /** @brief 근무 기분(0..1)입니다. 같은 오브젝트의 `NeedsComponent` 에서 가장 낮은 욕구 비율이고 욕구가 없으면 1 입니다. */
        FUNCTION( Watch = "Career.Mood", Tooltip = "Lowest need ratio of the worker (1 without needs); scales the performance of a shift" )
        float32 getMood() const;
        /** @brief HUD 한 줄의 현지화 메시지입니다(단계 · 세대 · 직업 · 직급 · 성과, 글 위젯이 그릴 때 푼다). 직업이 없으면 `NO JOB` 입니다. */
        string makeSummary() const;
        /** @brief 위 줄을 지금 문화권으로 푼 글입니다 — 감시 값은 화면에 보이는 글을 낸다(메시지 본문에는 구분 문자가 들어 있다). */
        FUNCTION( Watch = "Career.Summary", Tooltip = "Stage, generation and job as one HUD line" )
        string describeSummary() const;

    private:
        const LifeCareerDef* findCareer() const;
        /** @brief 한 세대의 날 수입니다. 끝나지 않는 단계(0 일)가 있으면 0 입니다. */
        int32 computeLifeDays() const;

    private:
        PROPERTY( Category = "Life", DisplayName = "Stages", Tooltip = "Life stages in order" )
        vector<LifeStageDef> _listStage{};
        PROPERTY( Category = "Career", DisplayName = "Careers", Tooltip = "Jobs that can be taken; the join action takes the next one" )
        vector<LifeCareerDef> _listCareer{};
        PROPERTY( Category = "Career", DisplayName = "Shift Performance", Min = 0, Tooltip = "Performance of one shift in full mood" )
        int32 _shiftPerformance{ 30 };
        PROPERTY( Category = "Career", DisplayName = "Missed Shift Loss", Min = 0, Tooltip = "Performance lost per day without a shift" )
        int32 _missedShiftLoss{ 20 };
        PROPERTY( Category = "Career", DisplayName = "Join Action", Tooltip = "Input action that takes the next career" )
        hashed_string _joinAction{};
        PROPERTY( Category = "Career", DisplayName = "Work Action", Tooltip = "Input action that works today's shift" )
        hashed_string _shiftAction{};
        PROPERTY( Category = "Career", DisplayName = "Shift Need Action", Tooltip = "Need action applied to the worker after a shift; empty = work costs nothing" )
        hashed_string _shiftNeedAction{};
        PROPERTY( Category = "Life", DisplayName = "Dawn Need Action", Tooltip = "Need action applied once for every day that passed (sleep and meals)" )
        hashed_string _dawnNeedAction{};

        PROPERTY( RuntimeState )
        int32 _lastDay{ kNoDay };
        PROPERTY( RuntimeState )
        int32 _ageDays{ 0 };
        PROPERTY( RuntimeState )
        hashed_string _career{};
        PROPERTY( RuntimeState )
        int32 _careerLevel{ 0 };
        PROPERTY( RuntimeState )
        int32 _performance{ 0 };
        PROPERTY( RuntimeState )
        int32 _earned{ 0 };
        PROPERTY( RuntimeState )
        int32 _lastShiftDay{ kNoDay };
        PROPERTY( RuntimeState )
        int32 _generation{ 1 };
    };
} // namespace sw
