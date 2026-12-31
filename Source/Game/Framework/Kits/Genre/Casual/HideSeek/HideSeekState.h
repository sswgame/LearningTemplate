/**
 * @file HideSeekState.h
 * @brief 숨바꼭질 한 라운드의 규칙입니다(MECCHA CHAMELEON · 프롭 헌트). 잡힌 사람은 술래 편이 되고, 잘못 찍으면 남은 시간이 줄며, 라운드마다 첫 술래가 바뀝니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 한 라운드의 시간과 끝 판정입니다. */
    REFLECT( DevReflect )
    struct HideSeekState
    {
        REFLECT_BODY( DevReflect );
        static constexpr int32 kSeekerTeam = 0;
        static constexpr int32 kHiderTeam  = 1;
        /** @brief 참가자 하나가 세워 둘 수 있는 복제의 상한입니다. 여러 사람 플레이의 붓칠 레코드 키와 상태 상한이 이 수로 잡혀 있어, 넘으면 도색이 접속한 사람에게 가지 않습니다. */
        static constexpr int32 kMaxClonePerPlayer = 3;

        float32 _elapsed{ 0.0f };
        int32   _wrongPickCount{ 0 };
        int32   _winner{ kNoTeam };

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

        /** @brief 몸 색이 둘레 색에 섞였는지 봅니다. 채널마다 차이가 @p tolerance 안이어야 합니다. */
        static bool isColorMatch( const float3& body, const float3& surface, float32 tolerance )
        {
            return MathUtil::abs( body._x - surface._x ) <= tolerance && MathUtil::abs( body._y - surface._y ) <= tolerance && MathUtil::abs( body._z - surface._z ) <= tolerance;
        }

        /** @brief 휘파람을 한 번 붑니다. @p revealTime 동안 자리가 드러나고 자동 휘파람까지의 시간이 처음으로 돌아갑니다. */
        static void startReveal( Duration revealTime, float32& outQuiet, float32& outRevealLeft )
        {
            outQuiet      = 0.0f;
            outRevealLeft = revealTime.toSecondsFloat32();
        }

        /** @brief 휘파람 한 걸음입니다. @p interval 동안 불지 않으면 저절로 붑니다(0 은 자동 없음). */
        static void advanceWhistle( Duration interval, Duration revealTime, float32 step, float32& inoutQuiet, float32& inoutRevealLeft )
        {
            inoutRevealLeft = MathUtil::max( inoutRevealLeft - step, 0.0f );
            inoutQuiet += step;
            const float32 quietLimit = interval.toSecondsFloat32();
            if ( quietLimit > 0.0f && inoutQuiet >= quietLimit )
                startReveal( revealTime, inoutQuiet, inoutRevealLeft );
        }

    private:
        FUNCTION( TestCallable )
        bool isOver() const { return _winner != kNoTeam; }
    };
} // namespace sw
