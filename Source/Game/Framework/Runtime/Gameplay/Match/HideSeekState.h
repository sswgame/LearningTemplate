/**
 * @file HideSeekState.h
 * @brief 숨바꼭질 한 라운드의 규칙입니다(MECCHA CHAMELEON · 프롭 헌트). 잡힌 사람은 술래 편이 되고, 잘못 찍으면 남은 시간이 줄며, 라운드마다 첫 술래가 바뀝니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

namespace sw
{
    /** @brief 한 라운드의 시간과 끝 판정입니다. */
    struct HideSeekState
    {
        static constexpr int32 kSeekerTeam = 0;
        static constexpr int32 kHiderTeam  = 1;

        float32 _elapsed{ 0.0f };
        int32   _wrongPickCount{ 0 };
        int32   _winner{ kNoTeam };

        bool isOver() const { return _winner != kNoTeam; }

        /** @brief 잘못 찍은 한 번입니다. @p penalty 만큼 찾는 시간이 줄어듭니다. */
        void addWrongPick( float32 penalty )
        {
            ++_wrongPickCount;
            _elapsed += penalty;
        }

        /** @brief @p step 만큼 흘립니다. 숨는 사람이 남지 않으면 술래 편, 시간이 다 되면 숨는 편이 이깁니다. */
        void advance( float32 seekTime, bool bAllCaught, StepSeconds step )
        {
            if ( isOver() )
                return;
            _elapsed += step.count();
            if ( bAllCaught )
                _winner = kSeekerTeam;
            else if ( _elapsed >= seekTime )
                _winner = kHiderTeam;
        }

        /** @brief @p roundIndex(0 부터) 라운드의 첫 술래 번호입니다. 참가자 차례로 돌아갑니다. */
        static int32 chooseFirstSeeker( int32 roundIndex, int32 playerCount ) { return playerCount > 0 ? roundIndex % playerCount : 0; }
    };
} // namespace sw
