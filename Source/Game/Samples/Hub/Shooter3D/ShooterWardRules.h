/**
 * @file ShooterWardRules.h
 * @brief 병동 무대(`minigames/shooter3d_ward`)의 순수 규칙 — 해킹 퍼즐과 수호자 · 몸 UI 판정입니다. 씬을 모른다.
 * @details 해킹은 눈금판을 돌려 목표에 맞추는 시간 제한 퍼즐이다(바이오쇼크의 배관 해킹 자리). 시간이 다하면 경보가 난다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Duration;

    /** @brief 해킹 퍼즐의 진행 상태입니다. */
    ENUM()
    enum class ShooterHackState : uint8
    {
        Idle = 0,
        Running,
        Solved,
        Failed
    };

    /** @brief 눈금판 해킹 퍼즐입니다. */
    REFLECT()
    struct ShooterHackPuzzle
    {
        REFLECT_BODY();

        /** @brief 눈금판 하나의 자리 수입니다. */
        static constexpr int32 kPositionCount = 4;

        /** @brief 눈금을 모두 0 으로 두고 @p limit 안에 @p listTarget 을 맞추는 판을 엽니다. 목표가 없거나 범위 밖이면 false 이고 상태는 그대로입니다. */
        [[nodiscard]] bool start( const vector<int32>& listTarget, Duration limit );
        /** @brief 고른 눈금판을 한 칸 돌립니다. 다 맞으면 바로 `Solved` 입니다. */
        void rotate();
        /** @brief 다음 눈금판을 고릅니다. */
        void selectNext();
        /** @brief 시간을 흘립니다. 이번에 시간이 다했으면 true 입니다(`Failed`). */
        [[nodiscard]] bool update( GameSeconds frameTime );

        ShooterHackState getState() const { return _state; }
        int32            getSelected() const { return _selected; }
        int32            getDial( int32 index ) const { return _listDial[static_cast<size_t>( index )]; }
        int32            getDialCount() const { return static_cast<int32>( _listDial.size() ); }

    private:
        PROPERTY( RuntimeState )
        vector<int32> _listDial{};
        PROPERTY( RuntimeState )
        vector<int32> _listTarget{};
        PROPERTY( RuntimeState )
        Countdown _timeLeft{};
        PROPERTY( RuntimeState )
        int32 _selected{ 0 };
        PROPERTY( RuntimeState )
        ShooterHackState _state{ ShooterHackState::Idle };
    };
} // namespace sw

namespace sw
{
    /** @brief 병동 판정의 순수 함수입니다. */
    struct ShooterWardRules
    {
        static constexpr float32 kFlashlightAggroScale = 1.5f; ///< 손전등을 켜면 적대 거리가 이만큼 늘어난다

        /** @brief 지키는 대상에게 @p distance 만큼 다가온 것에 수호자가 적대해야 하면 true 입니다. 손전등을 켰으면 거리가 1.5 배로 늘어납니다. */
        static bool shouldTurnHostile( float32 distance, float32 aggroRadius, bool bFlashlight );
        /** @brief 체력 비율 @p ratio 에 켜지는 몸 UI 칸 수(올림)입니다. */
        static int32 computeLitSegments( float32 ratio, int32 segmentCount );
        /** @brief 라디오 잡음 세기(0..1)입니다. 수호자가 @p range 밖이면 0 입니다(사일런트 힐의 라디오). */
        static float32 computeStaticLevel( float32 distance, float32 range );
    };
} // namespace sw
