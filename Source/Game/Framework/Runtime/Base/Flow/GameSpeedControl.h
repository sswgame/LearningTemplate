/**
 * @file GameSpeedControl.h
 * @brief 디렉터가 쥐는 배속 · 일시정지 하나입니다. 시뮬레이션(도시 · RTS 판 · 공유 시계)은 이 값을 받아 걸음 수로 돈다(`FixedStepTimer::consumeScaled`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct GameSpeedRange
     * @brief 배속의 범위와 한 단계입니다. 값은 데이터(디렉터의 PROPERTY)에 있고 코드에는 기본 범위가 없다 — 입력 · 빨리 감기 · 저장한 배속의 검사가 같은 값을 쓴다.
     */
    REFLECT()
    struct SW_GAME_API GameSpeedRange
    {
        REFLECT_BODY();
        PROPERTY( Min = 0.0, Tooltip = "Slowest time scale (above 0, at most 1)" )
        float32 _minTimeScale{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Fastest time scale (at least 1)" )
        float32 _maxTimeScale{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Factor of one faster / slower step (above 1)" )
        float32 _stepFactor{ 0.0f };

        /** @brief 세 값이 모두 적혔고 보통 배속(1)이 범위 안이면 true 입니다. */
        bool isValid() const { return 0.0f < _minTimeScale && _minTimeScale <= 1.0f && 1.0f <= _maxTimeScale && 1.0f < _stepFactor; }
        /** @brief 배속이 범위 안인지입니다. NaN 은 밖이다. */
        bool contains( float32 timeScale ) const { return _minTimeScale <= timeScale && timeScale <= _maxTimeScale; }
    };

    class ValidationContext;

    /** @brief 배속 입력 하나입니다. 입력 컴포넌트가 눌린 액션마다 하나씩 넘긴다(언리얼 `SetGlobalTimeDilation` · 유니티 `Time.timeScale` 을 바꾸는 명령 자리). */
    ENUM()
    enum class GameSpeedCommand : uint8
    {
        TogglePause = 0,
        Faster,
        Slower,
    };

    /**
     * @struct GameSpeedActions
     * @brief 배속 입력 셋의 입력 맵 액션 이름입니다 — 입력 뷰가 씬 칸 하나로 들고 `GameModeInput::submitSpeedActions` 에 넘긴다. 비운 이름은 이 판에 없는 입력이다.
     */
    REFLECT()
    struct SW_GAME_API GameSpeedActions
    {
        REFLECT_BODY();
        PROPERTY( Tooltip = "InputMap action that toggles pause" )
        hashed_string _pause{};
        PROPERTY( Tooltip = "InputMap action that speeds the game up one step" )
        hashed_string _faster{};
        PROPERTY( Tooltip = "InputMap action that slows the game down one step" )
        hashed_string _slower{};
    };

    /**
     * @class GameSpeedControl
     * @brief 배속(범위 · 단계는 `GameSpeedRange` 데이터)과 일시정지입니다. 게임마다 따로 들던 배속 · 일시정지 코드(Nile · Skirmish 의 같은 코드, 개척 마을의 시계 배율)를 하나로 모은다(감사 K-10).
     * @details 유니티 `Time.timeScale` · 언리얼 `SetGlobalTimeDilation` 과 같은 자리지만 엔진 전역이 아니라 디렉터 하나가 쥔다 — 시뮬레이션만 느려지고 UI · 카메라는 그대로다.
     *          범위 밖 배율은 자르지 않고 거절한다(폴백 금지). 배속 · 일시정지는 리플렉션 상태 칸이라 디렉터가 `PROPERTY( RuntimeState )` 칸으로 싣는다.
     *          범위는 `initialize` 가 넣는 설정이라 싣지 않고, 읽은 배속이 범위 안인지는 읽기 검사(`validateRead`)가 본다.
     */
    REFLECT( ReadValidate = validateRead )
    class SW_GAME_API GameSpeedControl
    {
    public:
        REFLECT_BODY();

        GameSpeedControl();

        /** @brief 배속 범위를 정합니다(판을 열 때). 빠졌거나 뒤집힌 범위면 오류를 남기고 false 이며 앞 범위 그대로다. 지금 배속이 새 범위 밖이면 1 로 둔다. */
        [[nodiscard]] bool initialize( const GameSpeedRange& range );

        /** @brief 지금 배속입니다(일시정지와 따로 둔다 — 풀면 같은 배속으로 돈다). */
        float32 getTimeScale() const { return _timeScale; }
        bool    isPaused() const { return _bPaused != SW_FALSE; }

        /** @brief 배속 입력 하나를 처리합니다. 일시정지는 뒤집고, 빠르게 · 느리게는 한 단계씩(범위 끝에서 멈춘다). 바뀌면 정보 로그를 남긴다. */
        void applyCommand( GameSpeedCommand command );
        /** @brief 디렉터의 시간 입력 명령 하나입니다. @p bAccepting(디렉터의 판이 열렸는지)이 아니면 아무것도 바꾸지 않고 false, 아니면 `applyCommand` 하고 true 입니다. */
        [[nodiscard]] bool submitCommand( bool bAccepting, GameSpeedCommand command );
        /** @brief 배속을 바로 둡니다(누르는 동안 빨리 감기). 범위 밖이면 오류를 남기고 false 이며 지금 값을 그대로 둔다. */
        [[nodiscard]] bool setTimeScale( float32 timeScale );
        /** @brief 저장한 값으로 되돌립니다. 배속이 범위 밖이면 false 이고 아무것도 바꾸지 않는다(신뢰 경계 — 세이브 바이트). */
        [[nodiscard]] bool restore( float32 timeScale, bool bPaused );
        /**
         * @brief 읽기 검사입니다. 배속은 0 보다 크고, 범위가 정해졌으면 그 안이어야 한다. 배속을 칸으로 든 형식의 상태 읽기도 이 검사를 탄다.
         * @details 범위가 없으면(판을 열기 전, 편집 중 오브젝트 상태) 범위는 보지 않는다. 그 뒤의 `initialize` 가 범위 밖 배속을 1 로 둔다.
         */
        void validateRead( ValidationContext& context ) const;

    private:
        PROPERTY( Transient )
        GameSpeedRange _range;
        PROPERTY( RuntimeState )
        float32 _timeScale{ 1.0f };
        PROPERTY( RuntimeState )
        uint8                  _bPaused  : 1;
        [[maybe_unused]] uint8 _reserved : 7;
    };
} // namespace sw
