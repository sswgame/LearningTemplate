/**
 * @file WorldClock.h
 * @brief 게임 시계를 정의합니다.
 * @details 하루 길이, 시간 배율, 멈춤, 시와 분과 날과 계절과 해, 새벽과 낮과 해질녘과 밤, 햇빛 세기, 잠자기(그 시각까지 건너뛰기)를 다룬다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/GameFrameworkExports.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class ValidationContext;
} // namespace sw

namespace sw
{
    /**
     * @brief 시계 설정입니다. 시각은 0..24 시입니다.
     * @details 범위는 필드의 `PROPERTY( Min, Max )` 이고, 벗어난 값은 `WorldClock::initialize` 가 오류로 거절한다(`ConfigRangeUtil`).
     *          예전에는 하루 길이와 계절 날 수를 조용히 1 로 올렸다(폴백 금지 원칙).
     */
    REFLECT()
    struct SW_GAME_API WorldClockRules
    {
        REFLECT_BODY();
        PROPERTY()
        vector<hashed_string> _listSeason{}; ///< 비면 계절 하나("Default")다. 빈 목록은 틀린 값이 아니라 "계절을 쓰지 않는 게임" 이라는 계약이고, 계절 번호와 이름 계산이 늘 항목 하나 이상을 보게 한다
        PROPERTY( Min = 1, Units = s )
        Duration _dayLengthSeconds{ Duration::fromSeconds( 1440 ) }; ///< 하루의 실제 길이. 기본은 24 분이다
        PROPERTY( Min = 0, Max = 23.99 )
        float32 _startHour{ 6.0f };
        PROPERTY( Min = 0, Max = 24 )
        float32 _dawnHour{ 5.0f };
        PROPERTY( Min = 0, Max = 24 )
        float32 _dayHour{ 7.0f };
        PROPERTY( Min = 0, Max = 24 )
        float32 _duskHour{ 18.0f };
        PROPERTY( Min = 0, Max = 24 )
        float32 _nightHour{ 20.0f };
        PROPERTY( Min = 1 )
        int32 _daysPerSeason{ 28 };
    };
} // namespace sw

namespace sw
{
    /** @brief 하루의 때(새벽, 낮, 해질녘, 밤)입니다. */
    ENUM()
    enum class DayPhase : uint8
    {
        Night = 0,
        Dawn,
        Day,
        Dusk
    };

    /** @brief 시계가 넘은 경계입니다. */
    struct WorldClockEvent
    {
        enum class Kind : uint8
        {
            HourChanged = 0, ///< _value = 새 시
            PhaseChanged,    ///< _value = DayPhase
            DayChanged,      ///< _value = 새 날(0 부터 센 전체 날)
            SeasonChanged,   ///< _value = 계절 번호
            YearChanged      ///< _value = 해(1 부터)
        };
        int32 _value{ 0 };
        Kind  _kind{ Kind::HourChanged };
    };
} // namespace sw

namespace sw
{
    /**
     * @class WorldClock
     * @brief 오픈월드, 농장, 생활 장르의 시계입니다. 시간은 `update` 로만 흐르며, 한 번에 많이 흘러도 넘은 시와 날의 경계를 모두 알립니다. 잠과 빨리 감기가 그 경우입니다.
     * @details 설정을 받기 전(`isInitialized` 가 false)에는 달력이 없다 — 시간을 흘리거나 시각을 옮기거나 계절 · 해를 물으면 오류를 남기고 아무것도 하지 않는다. 소유자(컴포넌트)가 값 멤버로 들고 나중에 여는 자리라 기본 생성은 남긴다.
     */
    REFLECT( ReadValidate = validateRead )
    class SW_GAME_API WorldClock
    {
    public:
        REFLECT_BODY();

        static constexpr FormatDesc kStateFormat{ "CLOK" };

        WorldClock();

        /** @brief 설정을 받고 시작 시각으로 옮깁니다. 설정이 선언된 범위 밖이면 오류를 남기고 false 를 반환하며, 시계는 그대로입니다. */
        [[nodiscard]] bool initialize( const WorldClockRules& settings );
        /** @brief 설정을 받았는지입니다. `initialize` 만 계절 목록을 하나 이상으로 채운다. */
        bool isInitialized() const { return _settings._listSeason.empty() == false; }
        void update( float32 deltaTime );
        void setPaused( bool bPaused ) { _bPaused = bPaused ? SW_TRUE : SW_FALSE; }
        /** @brief 배속이 음수이면 오류를 남기고 false 입니다(조용히 0 으로 맞추지 않습니다). */
        [[nodiscard]] bool setTimeScale( float32 timeScale );
        /** @brief 그 날 그 시각으로 옮깁니다. 알림은 없으며 로드에 씁니다. */
        /** @details 날이 음수이거나 시각이 [0, 24) 밖이면 오류를 남기고 false 입니다(맞추지 않습니다). */
        [[nodiscard]] bool setTime( int32 day, float32 hour );
        /** @brief 다음 @p hour 시까지 건너뜁니다. 잠에 씁니다. 지나간 경계는 알립니다. */
        void advanceToHour( float32 hour );
        /** @brief 게임 시간 @p gameMinutes 분을 바로 흘립니다(멈춤 · 배율과 무관). 빨리 감기와 자동화 단계 `AdvanceGameTime` 에 씁니다. 지나간 경계는 알립니다. */
        void advanceMinutes( float32 gameMinutes );

        float32       getHour() const;
        int32         getHourInt() const { return static_cast<int32>( getHour() ); }
        int32         getMinute() const;
        int32         getDay() const { return _day; }
        int32         getDayOfSeason() const;
        int32         getSeasonIndex() const;
        hashed_string getSeasonName() const;
        int32         getYear() const;
        DayPhase      getDayPhase() const;
        /** @brief 햇빛 세기를 반환합니다. 0 이 밤이고 1 이 한낮이며, 새벽과 해질녘에 부드럽게 바뀝니다. 조명과 하늘색에 씁니다. */
        float32 computeDaylight() const;
        /** @brief 해의 각도(도)를 반환합니다. 6 시가 0°, 12 시가 90°, 18 시가 180° 입니다. */
        float32                computeSunAngle() const;
        float32                getTimeScale() const { return _timeScale; }
        const WorldClockRules& getSettings() const { return _settings; }
        bool                   isPaused() const { return _bPaused != SW_FALSE; }
        void                   pollEvents( vector<WorldClockEvent>& outListEvent );
        /** @brief 쌓인 알림을 꺼내지 않고 버립니다. 상태를 읽은 뒤 처리기도 부른다. */
        void discardEvents() { _eventBuffer.clear(); }
        /**
         * @brief 날, 하루 안의 초, 배율, 멈춤을 씁니다(리플렉션 상태 칸 — 판 2 손 본문과 같은 순서 · 폭이라 칸 선언 순서를 바꾸지 않는다). 설정(하루 길이와 계절)은 `initialize` 의 것이라 싣지 않습니다.
         *        `writeState` 의 바이트로 상태를 바꿉니다. 알림은 없습니다. 날이 음수이거나 시각이 지금 설정의 하루 밖이면 false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();
        /** @brief 읽기 검사입니다(하루 안의 초는 설정의 하루 길이 미만). 시계를 칸으로 든 형식의 상태 읽기도 이 검사를 탄다. */
        void validateRead( ValidationContext& context ) const;

        /** @brief @p settings 의 시계에서 @p hour 시의 때를 반환합니다. 시계가 그 시각에 있을 때의 `getDayPhase` 와 같으며, 일정이 미래 시각을 판정할 때 씁니다. */
        static DayPhase computePhaseAt( const WorldClockRules& settings, float32 hour );

    private:
        DayPhase computePhase( float32 hour ) const { return computePhaseAt( _settings, hour ); }
        void     advanceGameSeconds( float32 gameSeconds );
        /** @brief 설정을 받았는지 보고, 받지 않았으면 @p pAction 을 거절한 오류를 남깁니다. */
        bool validateInitialized( const utf8* pAction ) const;

    private:
        PROPERTY( Transient )
        WorldClockRules _settings;
        PROPERTY( Transient )
        NotificationBuffer<WorldClockEvent> _eventBuffer;
        PROPERTY( RuntimeState, Min = 0 )
        int32 _day{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        float64 _secondOfDay{ 0.0 }; ///< 0.._dayLengthSeconds. float64 다 — 작은 걸음(1 분 · 프레임)을 하루 내내 더해도 자정에 닿는다(float32 는 하루 5000 초에서 0.1 초 남짓 모자라 날이 넘어가지 않았다, 언리얼 FTimespan 의 정수 틱 자리)
        PROPERTY( RuntimeState, Min = 0 )
        float32 _timeScale{ 1.0f };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bPaused{ SW_FALSE };
    };
} // namespace sw
