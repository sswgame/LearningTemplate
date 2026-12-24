/**
 * @file LiveProgress.h
 * @brief 시각 주기로 갱신되는 진행입니다 — 일일 · 주간 횟수(피로도 · 인스턴스 던전 입장 · 상담), 임무와 칭호, 출석, 방치 보상.
 * @details 시각은 부르는 쪽이 유닉스 초로 넘깁니다(게임은 벽시계, 온라인은 서버 시각). 날짜 경계는 UTC `_resetHour` 시, 주 경계는 월요일입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 이름마다의 수 하나입니다(진행 상태 칸의 원소). */
    REFLECT()
    struct SW_GAME_API NamedCount
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY()
        int32 _count{ 0 };

        /** @brief @p id 의 수입니다(줄이 없으면 0). */
        static int32 get( const vector<NamedCount>& list, const hashed_string& id );
        /** @brief @p id 의 줄을 찾고 없으면 0 으로 만들어 돌려줍니다. */
        static int32& edit( vector<NamedCount>& list, const hashed_string& id );
    };
} // namespace sw

namespace sw
{
    /** @brief 횟수와 임무가 처음으로 돌아가는 주기입니다. */
    ENUM()
    enum class LivePeriod : uint8
    {
        Once = 0, ///< 돌아가지 않는다(칭호 · 업적)
        Daily,
        Weekly
    };

    /** @brief 주기마다 다시 차는 횟수 하나입니다. */
    REFLECT()
    struct SW_GAME_API AllowanceDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY( Min = 0 )
        int32 _limit{ 1 };
        PROPERTY()
        LivePeriod _period{ LivePeriod::Daily };
        /** @brief 휴식 보너스 상한입니다(로스트아크). 쓰지 않은 횟수와 건너뛴 주기의 횟수가 여기까지 다음 주기에 더해진다. 0 이면 이월하지 않는다. */
        PROPERTY( Min = 0 )
        int32 _restCap{ 0 };
    };
} // namespace sw

namespace sw
{
    /** @brief 임무 하나입니다. `_statID` 가`_goal` 만큼 쌓이면 받을 수 있고, `_title` 이 있으면 받을 때 칭호가 붙습니다. */
    REFLECT()
    struct SW_GAME_API MissionDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY()
        hashed_string _statID{}; ///< `_stat` 은 Windows CRT 매크로다
        PROPERTY()
        hashed_string _title{};
        PROPERTY( Min = 1 )
        int32 _goal{ 1 };
        PROPERTY()
        LivePeriod _period{ LivePeriod::Daily };
    };
} // namespace sw

namespace sw
{
    /** @brief `LiveProgress` 의 데이터입니다. */
    REFLECT()
    struct SW_GAME_API LiveProgressRules
    {
        REFLECT_BODY();

        PROPERTY()
        vector<AllowanceDef> _listAllowance{};
        PROPERTY()
        vector<MissionDef> _listMission{};
        PROPERTY()
        vector<hashed_string> _listAttendanceReward{}; ///< 누적 출석 날짜마다의 보상(끝까지 가면 처음부터)
        PROPERTY( Min = 0, Max = 23 )
        int32 _resetHour{ 0 };
        PROPERTY( Min = 0 )
        int32 _idlePerHour{ 0 }; ///< 방치 보상의 시간당 양
        PROPERTY( Min = 0 )
        int32 _idleCapHours{ 24 };
        PROPERTY( Min = 0, Tooltip = "Days in a season; 0 means no season track" )
        int32 _seasonDays{ 0 };
        PROPERTY( Min = 0, Tooltip = "Day number (see computeDay) of the first season" )
        int64 _seasonFirstDay{ 0 };
        PROPERTY( Min = 1 )
        int32 _seasonPointsPerRank{ 100 };
        PROPERTY( Tooltip = "Reward of each season rank in order; the list length is the last rank" )
        vector<hashed_string> _listSeasonReward{};

        const AllowanceDef* findAllowance( const hashed_string& id ) const;
        const MissionDef*   findMission( const hashed_string& id ) const;
    };
} // namespace sw

namespace sw
{
    /** @brief 한 계정(캐릭터)의 주기 진행 상태입니다. */
    REFLECT()
    class SW_GAME_API LiveProgress
    {
    public:
        REFLECT_BODY();

        static constexpr int32 kSecondsPerHour = 3600;
        static constexpr int64 kSecondsPerDay  = 86400;
        static constexpr int64 kNever          = -1; ///< 아직 없는 날짜 · 시각

        static int64 computeDay( int64 unixSeconds, int32 resetHour );

        /** @brief 날짜가 바뀌었으면 일일(주가 바뀌었으면 주간) 횟수와 임무를 비웁니다. 과거 날짜는 무시합니다(시계를 되돌려 다시 받지 못한다). */
        void advanceDay( const LiveProgressRules& rules, int64 day );

        int32 getRemaining( const LiveProgressRules& rules, const hashed_string& allowanceID ) const;
        /** @brief 남은 횟수가 @p amount 이상일 때만 쓰고 true 입니다. */
        [[nodiscard]] bool trySpend( const LiveProgressRules& rules, const hashed_string& allowanceID, int32 amount );

        void  addStat( const LiveProgressRules& rules, const hashed_string& stat, int32 amount );
        int32 getMissionProgress( const hashed_string& missionID ) const { return NamedCount::get( _listProgress, missionID ); }
        /** @brief 다 채웠고 이번 주기에 받지 않았으면 받고 true 입니다. */
        [[nodiscard]] bool tryClaim( const LiveProgressRules& rules, const hashed_string& missionID );

        /** @brief 그날 첫 출석이면 그 날짜의 보상을 돌려줍니다. */
        [[nodiscard]] optional<hashed_string> tryAttend( const LiveProgressRules& rules );
        /** @brief 지난 수령 뒤 쌓인 방치 보상을 받습니다(상한까지). 처음 부르면 시각만 적고 0 입니다. */
        int32 claimIdle( const LiveProgressRules& rules, int64 unixSeconds );

        /** @brief 지금 시즌에 점수를 더합니다. 시즌이 없는 때(`advanceDay` 전, 첫 시즌 전)면 아무것도 하지 않습니다. */
        void addSeasonPoints( const LiveProgressRules& rules, int32 amount );
        /** @brief 지금 시즌 등급입니다(0 = 아직 없음, 마지막 보상 줄에서 멈춘다). */
        int32 getSeasonRank( const LiveProgressRules& rules ) const;
        /** @brief 시즌 번호(0 부터)입니다. 시즌이 없으면 `kNever` 입니다. */
        int64 getSeason() const { return _season; }
        /** @brief 올랐는데 받지 않은 가장 낮은 등급의 보상을 받습니다. */
        [[nodiscard]] optional<hashed_string> tryClaimSeasonReward( const LiveProgressRules& rules );

        bool  hasTitle( const hashed_string& title ) const;
        int32 getTitleCount() const { return static_cast<int32>( _listTitle.size() ); }
        int32 getAttendanceDays() const { return _attendanceDays; }

    private:
        PROPERTY( RuntimeState )
        vector<NamedCount> _listUsed{}; ///< 횟수 id → 이번 주기에 쓴 양
        PROPERTY( RuntimeState )
        vector<NamedCount> _listRested{}; ///< 횟수 id → 이번 주기에 이월된 양(`AllowanceDef::_restCap`)
        PROPERTY( RuntimeState )
        vector<NamedCount> _listProgress{}; ///< 임무 id → 이번 주기 누적
        PROPERTY( RuntimeState )
        vector<hashed_string> _listClaimed{};
        PROPERTY( RuntimeState )
        vector<hashed_string> _listTitle{};
        PROPERTY( RuntimeState )
        int64 _day{ kNever };
        PROPERTY( RuntimeState )
        int64 _attendedDay{ kNever };
        PROPERTY( RuntimeState )
        int64 _idleClaimedAt{ kNever };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _attendanceDays{ 0 };
        PROPERTY( RuntimeState )
        int64 _season{ kNever };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _seasonPoints{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _seasonClaimedRank{ 0 };
    };
} // namespace sw
