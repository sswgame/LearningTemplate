/**
 * @file BombRoundState.h
 * @brief 설치 · 해체 라운드 규칙입니다(서든어택 · 카운터 스트라이크 폭파 미션). 공격 편이 설치하면 도화선이 돌고 방어 편이 해체합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 라운드의 진행입니다(수는 감시 값으로 읽는다). */
    ENUM()
    enum class BombRoundPhase : uint8
    {
        Waiting = 0, ///< 설치 전
        Planted,     ///< 설치됨 — 도화선이 돈다
        Exploded,    ///< 공격 편 승
        Defused,     ///< 방어 편 승
        TimedOut     ///< 설치하지 못해 방어 편 승
    };

    /** @brief 라운드의 시간들입니다. */
    struct BombRoundTimes
    {
        float32 _round{ 0.0f };  ///< 설치하지 못하면 끝나는 시간
        float32 _plant{ 0.0f };  ///< 설치에 드는 시간
        float32 _fuse{ 0.0f };   ///< 설치한 뒤 터질 때까지
        float32 _defuse{ 0.0f }; ///< 해체에 드는 시간
    };

    /** @brief 여러 라운드의 편 바꿈입니다. 팀 0 은 처음에 공격, 팀 1 은 처음에 방어입니다. */
    struct BombSides
    {
        /** @brief @p roundIndex(0 부터)에서 공수가 바뀌었으면 true 입니다. @p swapAfter 가 0 이하이면 바꾸지 않습니다. */
        static bool isSwapped( int32 roundIndex, int32 swapAfter ) { return swapAfter > 0 && roundIndex >= swapAfter; }
        /** @brief 라운드의 편(0 공격, 1 방어)이 어느 팀인지입니다. `kNoTeam` 은 그대로입니다. */
        static int32 toTeam( int32 side, bool bSwapped )
        {
            if ( side == kNoTeam || bSwapped == false )
                return side;
            return 1 - side;
        }
    };

    /** @brief 라운드 상태입니다. 설치 · 해체는 끊기면 처음부터다. */
    struct BombRoundState
    {
        float32        _elapsed{ 0.0f };
        float32        _plant{ 0.0f };
        float32        _fuse{ 0.0f };
        float32        _defuse{ 0.0f };
        BombRoundPhase _phase{ BombRoundPhase::Waiting };

        bool isOver() const { return _phase == BombRoundPhase::Exploded || _phase == BombRoundPhase::Defused || _phase == BombRoundPhase::TimedOut; }
        /** @brief 이긴 편입니다. 0 이 공격, 1 이 방어, 끝나지 않았으면 -1 입니다. */
        int32 getWinner() const
        {
            if ( _phase == BombRoundPhase::Exploded )
                return 0;
            return isOver() ? 1 : kNoTeam;
        }

        /** @brief @p step 만큼 흘립니다. 설치는 공격 편이, 해체는 방어 편이 자리에 있는 동안 찹니다. */
        void advance( const BombRoundTimes& times, bool bAttackerAtSite, bool bDefenderAtSite, StepSeconds step )
        {
            const float32 delta = step.count();
            if ( _phase == BombRoundPhase::Waiting )
            {
                _elapsed += delta;
                _plant = bAttackerAtSite ? _plant + delta : 0.0f;
                if ( _plant >= times._plant )
                    _phase = BombRoundPhase::Planted;
                else if ( _elapsed >= times._round )
                    _phase = BombRoundPhase::TimedOut;
                return;
            }
            if ( _phase != BombRoundPhase::Planted )
                return;
            _fuse += delta;
            _defuse = bDefenderAtSite ? _defuse + delta : 0.0f;
            if ( _defuse >= times._defuse )
                _phase = BombRoundPhase::Defused;
            else if ( _fuse >= times._fuse )
                _phase = BombRoundPhase::Exploded;
        }
    };
} // namespace sw
