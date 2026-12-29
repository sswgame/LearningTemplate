/**
 * @file ObjectiveUtil.h
 * @brief 두 편이 다투는 목표(점령 거점 · 티켓 · 호위 화물)의 규칙입니다. 씬을 모르는 값 셈이라 단위 테스트가 바로 부릅니다.
 * @details 점령은 배틀필드 컨퀘스트(사람이 많을수록 빠르고 양쪽이 있으면 멈춘다), 티켓은 거점이 적은 편이 새고, 화물은 오버워치 호위(미는 편만 있으면 가고, 막는 편이
 *          있으면 멈추고, 아무도 없이 `kRollbackDelay` 가 지나면 마지막 확보 지점까지 뒤로 흐른다)를 따른다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/Time/Duration.h"

#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @struct ObjectiveUtil */
    REFLECT( DevReflect )
    struct ObjectiveUtil
    {
        REFLECT_BODY( DevReflect );
        /** @brief 거점 하나의 점령 상태입니다. */
        struct CaptureProgress
        {
            int32   _owner{ kNoTeam };     ///< 가진 편(0 · 1). 처음에는 없다
            int32   _capturing{ kNoTeam }; ///< 게이지를 채우고 있는 편
            float32 _progress{ 0.0f };     ///< 0..1
        };

        static constexpr int32    kMaxPusherCount   = 3;     ///< 이 수를 넘는 사람은 더 빠르게 하지 않는다
        static constexpr float32  kExtraPusherSpeed = 0.25f; ///< 두 번째부터 한 사람이 더하는 배율
        static constexpr Duration kRollbackDelay    = Duration::fromSeconds( 10 );

        /**
         * @brief 점령 게이지를 @p deltaSeconds 만큼 흘립니다. 거점이 새 편에게 넘어갔으면 true 입니다.
         * @details 다른 편이 채우던 게이지는 먼저 0 까지 깎은 뒤 내 것을 채운다. 가진 편만 있거나 아무도 없으면 게이지가 준다. 양쪽이 있으면 멈춘다.
         */
        static bool advanceCapture( CaptureProgress& inoutState, int32 firstCount, int32 secondCount, float32 deltaSeconds, Duration captureTime )
        {
            const bool bBothPresent = firstCount > 0 && secondCount > 0;
            if ( bBothPresent || captureTime <= Duration::zero() )
                return false;
            const int32   presentTeam = firstCount > 0 ? 0 : ( secondCount > 0 ? 1 : kNoTeam );
            const int32   count       = presentTeam == 0 ? firstCount : secondCount;
            const bool    bAttacking  = presentTeam != kNoTeam && presentTeam != inoutState._owner;
            const float32 rate        = bAttacking ? computeCrowdScale( count ) : 1.0f;
            const float32 step        = deltaSeconds * rate / captureTime.toSecondsFloat32();
            const bool    bGain       = bAttacking && ( inoutState._capturing == presentTeam || inoutState._progress <= 0.0f );
            if ( bGain == false )
            {
                inoutState._progress = MathUtil::max( 0.0f, inoutState._progress - step );
                if ( inoutState._progress <= 0.0f )
                    inoutState._capturing = kNoTeam;
                return false;
            }
            inoutState._capturing = presentTeam;
            inoutState._progress  = MathUtil::min( 1.0f, inoutState._progress + step );
            if ( inoutState._progress < 1.0f )
                return false;
            inoutState._owner     = presentTeam;
            inoutState._capturing = kNoTeam;
            inoutState._progress  = 0.0f;
            return true;
        }

        /** @brief 거점을 @p owned 개 가진 편이 상대(@p other 개)에게 밀리는 거점 차이입니다. 티켓은 초당 이 배수로 샌다. */
        static int32 computeTicketGap( int32 owned, int32 other ) { return MathUtil::max( 0, other - owned ); }

        /**
         * @brief 화물이 이번에 갈 거리입니다(뒤로 흐르면 음수).
         * @param inoutIdleTime 아무도 없던 시간입니다. 누가 있으면 0 으로 돌아간다.
         */
        static float32 computePayloadStep( int32 pusherCount, int32 blockerCount, Duration& inoutIdleTime, float32 deltaSeconds, float32 speed, float32 rollbackSpeed )
        {
            const bool bOccupied = pusherCount > 0 || blockerCount > 0;
            inoutIdleTime        = bOccupied ? Duration::zero() : inoutIdleTime + Duration::fromSeconds( deltaSeconds );
            if ( pusherCount > 0 && blockerCount == 0 )
                return speed * computeCrowdScale( pusherCount ) * deltaSeconds;
            if ( inoutIdleTime > kRollbackDelay )
                return -rollbackSpeed * deltaSeconds;
            return 0.0f;
        }

    private:
        /** @brief 사람 수 @p count 의 속도 배율입니다(0 명이면 0). */
        FUNCTION( TestCallable )
        static float32 computeCrowdScale( int32 count )
        {
            if ( count <= 0 )
                return 0.0f;
            return 1.0f + kExtraPusherSpeed * static_cast<float32>( MathUtil::min( count, kMaxPusherCount ) - 1 );
        }
    };
} // namespace sw
