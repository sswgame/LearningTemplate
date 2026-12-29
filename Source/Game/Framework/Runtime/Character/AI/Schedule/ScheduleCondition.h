/**
 * @file ScheduleCondition.h
 * @brief 일정 조건입니다. 요일, 계절의 날(범위 가능), 주, 날짜 범위, 계절, 날씨, 하루의 때, 게임 플래그 조건식, 태그(관계, 퀘스트), 호감도 단계, 확률을 봅니다.
 * @details 루틴, 일정 블록, 축제, 약속이 같은 조건을 씁니다. 스타듀 밸리의 요일과 비와 하트 일정, 스카이림 Radiant AI 패키지 조건에 해당합니다.
 *          조건은 절(clause)마다 따로 판정해 어느 절이 막았는지 남깁니다. "왜 여기 있나" 추적이 그것을 보여 줍니다.
 *          절마다 공통 조건 · 동작의 식(`ConditionExpr`)입니다. `weathers="rain"` 같은 속성은 `weather(rain)` 호출을 짓는 줄임말이라(`ConditionExpr::appendCall`) 데이터를 옮기지 않습니다.
 *          이 파일이 등록하는 달력 이름(`weekday` · `season` · `weather` · `phase` · `dayOfSeason` · `week` · `date` · `affinity`)는 스케줄 문맥(`ScheduleConditionSlot`)을 채운 실행기라면 어디서든 씁니다.
 */
#pragma once
#include "Core/Base/EnumUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Gameplay/Behavior/ConditionExpr.h"

#include "Game/Framework/Runtime/World/Environment/WorldClock.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameFlags;
    class GameplayContext;
    class TagContainer;
    class ValidationContext;
    class XMLNode;

    /** @brief 조건의 절입니다. 비트로 결과를 담습니다. 글(`EnumNameCache::getEnumText`)은 그 절을 적는 XML 속성 이름이다. */
    ENUM()
    enum class ScheduleConditionClause : uint8
    {
        Weekday     ENUMERATOR( Text = "days" ) = 0,
        DayOfSeason ENUMERATOR( Text = "daysOfSeason" ),
        Season      ENUMERATOR( Text = "seasons" ),
        Weather     ENUMERATOR( Text = "weathers" ),
        Phase       ENUMERATOR( Text = "phases" ),
        Flags       ENUMERATOR( Text = "flags" ),
        Tags        ENUMERATOR( Text = "tags" ),
        Chance      ENUMERATOR( Text = "chance" ),
        Week        ENUMERATOR( Text = "weeks" ),                   ///< 계절의 몇째 주인지. 1 부터 세며 1 ~ 7 일이 첫째 주다
        DateRange   ENUMERATOR( Text = "fromSeason/toSeason" ),     ///< 계절을 넘나드는 날짜 범위(`fromSeason` · `fromDay`, `toSeason` · `toDay`)
        Affinity    ENUMERATOR( Text = "minAffinity/maxAffinity" ), ///< NPC 의 호감도(관계 단계) 범위
        Count,
    };

    /** @brief 조건을 판정할 때의 세계 상태입니다. 빈 필드(널 포인터나 빈 이름)는 "모름" 이고, 그 절을 요구하는 조건은 거짓입니다. */
    struct SW_GAME_API ScheduleConditionContext
    {
        const GameFlags*             _pFlags{ nullptr };
        const TagContainer*          _pNPCTags{ nullptr };   ///< NPC 자신의 태그(관계, 퀘스트 진행)
        const TagContainer*          _pWorldTags{ nullptr }; ///< 세계 태그(축제 중, 경보)
        hashed_string                _weekday{};
        hashed_string                _season{};
        hashed_string                _weather{};
        int32                        _day{ 0 };                ///< 0 부터 센 전체 날. 확률 굴림의 키로 쓴다
        const vector<hashed_string>* _pSeasonOrder{ nullptr }; ///< 한 해의 계절 순서(날짜 범위가 비교한다). 없으면 날짜 범위 절은 거짓이다.
        int32                        _dayOfSeason{ 0 };        ///< 1 부터
        int32                        _affinity{ 0 };           ///< NPC 의 호감도(관계 단계). 게임이 `ScheduleSimulation::setNPCAffinity` 로 넣는다.
        uint32                       _chanceKey{ 0 };          ///< 확률 굴림의 키. 시드, NPC, 루틴을 섞은 값이다
        DayPhase                     _phase{ DayPhase::Day };

        /** @brief 시계에서 날, 계절의 날, 계절과 그 순서, 하루의 때를 채웁니다. 계절 순서는 @p clock 의 설정을 가리킵니다. 요일과 날씨는 게임의 달력이 채웁니다. */
        void fillFromClock( const WorldClock& clock );
        /** @brief 규칙 @p rules 의 달력에서 @p day (0 부터 센 전체 날)의 날, 계절의 날, 계절과 그 순서를 채웁니다. 계절 순서는 @p rules 를 가리킵니다. 계절 목록이 비었으면 계절은 빈 이름입니다. */
        void fillFromDay( const WorldClockRules& rules, int32 day );
        /** @brief 이 문맥을 게임플레이 문맥의 칸으로 옮깁니다(플래그 · 태그 · 달력 · 날과 키의 씨앗). 이 객체보다 오래 쓰지 않습니다. 행동 트리 · 대화도 이것으로 달력 이름를 씁니다. */
        void fillGameplayContext( GameplayContext& outContext ) const;
    };

    /** @brief 달력 이름가 읽는 칸입니다. */
    struct ScheduleConditionSlot
    {
        using Type                      = const ScheduleConditionContext;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "SCHD" );
    };

    /** @brief 판정 결과입니다. 본 절과 막은 절을 비트로 담습니다. */
    struct ScheduleConditionResult
    {
        uint16 _checkedMask{ 0 };
        uint16 _failedMask{ 0 };

        bool isPassed() const { return _failedMask == 0; }
        bool hasChecked( ScheduleConditionClause clause ) const { return ( _checkedMask & EnumUtil::bit<uint32>( clause ) ) != 0; }
        bool hasFailed( ScheduleConditionClause clause ) const { return ( _failedMask & EnumUtil::bit<uint32>( clause ) ) != 0; }
    };

    /**
     * @brief 조건이 쓰는 이름의 목록입니다(`<Calendar days="…" seasons="…" weathers="…"/>`). 목록이 비면 그 종류의 이름은 검사하지 않고 경고도 없습니다.
     * @details 플래그는 여기 적지 않는다. `flags` 식은 팩의 플래그 표에 선언된 플래그만 읽고 없으면 읽기 오류다(`GameFlags::makeNameResolver`).
     */
    REFLECT()
    struct ScheduleConditionSchema
    {
        REFLECT_BODY();

        PROPERTY( Name = "days" )
        vector<hashed_string> _listWeekday{};
        PROPERTY( Name = "seasons" )
        vector<hashed_string> _listSeason{};
        PROPERTY( Name = "weathers" )
        vector<hashed_string> _listWeather{};
    };

    /** @brief 날 · 주 목록의 한 구간입니다(`12` 는 하루, `5:9` 는 5 부터 9 까지). */
    REFLECT()
    struct ScheduleDayRange
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 1 )
        int32 _first{ 0 };
        PROPERTY( Min = 0 )
        int32 _last{ 0 }; ///< 적지 않으면(0) `_first` 하나다
    };

    /**
     * @brief 조건 속성의 칸입니다(`ScheduleCondition::load`). 조건을 든 원소의 칸 구조체를 읽는 쪽은 이 이름들을 `&XMLFields::isFieldName<ScheduleConditionParams>` 로 넘깁니다.
     * @details `flags` 만 식(`ConditionExpr`)이라 글로 받아 `load` 가 번역합니다.
     */
    REFLECT()
    struct SW_GAME_API ScheduleConditionParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "days" )
        vector<hashed_string> _listDay{};
        PROPERTY( Name = "seasons" )
        vector<hashed_string> _listSeason{};
        PROPERTY( Name = "weathers" )
        vector<hashed_string> _listWeather{};
        PROPERTY( Name = "daysOfSeason" )
        vector<ScheduleDayRange> _listDayOfSeason{};
        PROPERTY( Name = "weeks" )
        vector<ScheduleDayRange> _listWeek{};
        PROPERTY()
        hashed_string _fromSeason{}; ///< 날짜 범위의 시작이다. 계절과 날은 함께 적는다
        PROPERTY( Min = 0 )
        int32 _fromDay{ 0 };
        PROPERTY()
        hashed_string _toSeason{};
        PROPERTY( Min = 0 )
        int32 _toDay{ 0 };
        PROPERTY( Name = "phases" )
        vector<DayPhase> _listPhase{};
        PROPERTY()
        string _flags{};
        PROPERTY( Name = "tags" )
        vector<string> _listTag{};
        PROPERTY( Name = "notTags" )
        vector<string> _listNotTag{};
        PROPERTY()
        optional<int32> _minAffinity{};
        PROPERTY()
        optional<int32> _maxAffinity{};
        PROPERTY( Min = 0, Max = 1 )
        float32 _chance{ 1.0f }; ///< 적지 않으면 늘 맞는다
    };

    /** @brief 때 목록을 받는 조건의 칸입니다(`phase(Dawn, Day)`). */
    REFLECT()
    struct SW_GAME_API ScheduleDayPhaseParams
    {
        REFLECT_BODY();

        PROPERTY()
        vector<DayPhase> _listPhase{};
    };

    /** @brief 수 목록을 받는 조건의 칸입니다(`dayOfSeason(1, 2, 5)`, `week(1, 3)`). */
    REFLECT()
    struct SW_GAME_API ScheduleNumberListParams
    {
        REFLECT_BODY();

        PROPERTY()
        vector<int32> _listValue{};
    };

    /** @brief 계절을 넘나드는 날짜 범위의 칸입니다(`date(fromSeason=Spring, fromDay=20, toSeason=Summer, toDay=5)`). 날이 0 이면 그쪽 한계가 없습니다. */
    REFLECT()
    struct SW_GAME_API ScheduleDateParams
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _fromSeason{};
        PROPERTY( Min = 0 )
        int32 _fromDay{ 0 };
        PROPERTY()
        hashed_string _toSeason{};
        PROPERTY( Min = 0 )
        int32 _toDay{ 0 };
    };

    /** @brief 조건의 절 하나입니다. */
    struct ScheduleConditionClauseExpr
    {
        ConditionExpr           _expr{};
        ScheduleConditionClause _clause{ ScheduleConditionClause::Weekday };
    };

    /**
     * @struct ScheduleCondition
     * @brief 일정 조건 하나입니다. 모든 절이 참이어야 참이고, 적지 않은 절은 늘 참입니다.
     * @code
     *     <Routine id="rainy" priority="10" weathers="rain,storm" days="Sat,Sun" seasons="Spring" daysOfSeason="1,2,5:9" weeks="1,3"
     *              fromSeason="Spring" fromDay="20" toSeason="Summer" toDay="5" phases="Day" flags="bridgeFixed && !festival" tags="Relationship.Player.Friend" notTags="Quest.Missing"
     *              minAffinity="4" maxAffinity="7" chance="0.5"/>
     * @endcode
     * @details 확률은 날과 키의 해시로 굴립니다. 그래서 시드가 같으면 같은 날 같은 답이 나오고, 저장, 재생, 화면 밖 시뮬레이션이 같은 결과를 냅니다.
     */
    struct SW_GAME_API ScheduleCondition
    {
        vector<ScheduleConditionClauseExpr> _listClause{}; ///< 적은 절만 든다. 비면 늘 참이다

        /**
         * @brief 조건 속성(`ScheduleConditionParams`)을 모두 읽습니다. 다른 속성은 원소의 칸 구조체를 읽는 쪽이 검사한다. 이름 표에 없는 이름은 경고합니다(데이터 검사가 잡는다).
         * @return 깨진 숫자 · 날 목록 · 날짜 · 모르는 때 이름 · 범위 밖 확률 · 뒤집힌 호감도 범위 · 틀린 식이 있으면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool load( const XMLNode& node, const ScheduleConditionSchema& conditionSchema, ValidationContext& context, string_view ownerName );

        bool                    isEmpty() const { return _listClause.empty(); }
        ScheduleConditionResult evaluate( const ScheduleConditionContext& context ) const;
        bool                    matches( const ScheduleConditionContext& context ) const { return evaluate( context ).isPassed(); }
    };

} // namespace sw
