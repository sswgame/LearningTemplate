/**
 * @file SeatMaskUtil.h
 * @brief 판의 자리마다 사람이 잡았는지를 든 비트 표의 셈입니다 — 잡지 않은 자리는 컴퓨터가 몬다.
 * @details 사람이 자리를 잡는 길은 둘이다: 이 화면의 다른 사람(둘째 패드 — 입력을 내면 잡고 패드가 끊기면 놓는다)과 접속한 사람(세션이 프레임마다 통째로 정한다,
 *          `SeatSessionServer::getRemoteMask`). 두 표의 역할이 달라(앞은 판 상태로 싣고 뒤는 연결에 딸려 싣지 않는다) 주인이 칸을 따로 들고 셈만 여기 한 곳에 둔다.
 *          키트마다 `1u << 자리` 와 "접속한 사람의 자리는 놓지 않는다" 를 다시 적던 자리다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

namespace sw
{
    /** @struct SeatMaskUtil @brief 자리 번호 ↔ 비트, 잡기 · 놓기 · 원격 자리 갈아 끼우기입니다. 표는 `uint32` 하나라 자리는 `kMaxSeats` 까지다. */
    struct SeatMaskUtil
    {
        static constexpr int32 kMaxSeats = 32;

        /** @brief 표 @p mask 에 자리 @p seat 가 들었으면 true 입니다. */
        static constexpr bool has( uint32 mask, int32 seat ) { return ( mask & makeBit( seat ) ) != 0; }
        /** @brief 자리 @p seat 를 표에 넣습니다(사람이 잡았다). */
        static constexpr void claim( uint32& inoutMask, int32 seat ) { inoutMask |= makeBit( seat ); }
        /** @brief 자리 @p seat 를 표에서 뺍니다(컴퓨터가 이어받는다). */
        static constexpr void release( uint32& inoutMask, int32 seat ) { inoutMask &= ~makeBit( seat ); }
        /**
         * @brief 이 화면의 사람이 자리 @p seat 를 놓습니다. 접속한 사람이 잡은 자리(@p remoteMask)면 그대로 두고 false 입니다.
         * @details false 면 부르는 쪽은 그 자리의 받아 둔 명령도 지우지 않는다 — 접속한 사람의 것이다.
         */
        [[nodiscard]] static constexpr bool releaseLocal( uint32& inoutLocalMask, uint32 remoteMask, int32 seat )
        {
            if ( has( remoteMask, seat ) )
                return false;
            release( inoutLocalMask, seat );
            return true;
        }
        /** @brief 접속한 사람의 자리를 @p mask 로 갈아 끼웁니다. 나간 사람의 자리는 이 화면 표에서도 빠져 컴퓨터가 이어받는다. */
        static constexpr void setRemote( uint32& inoutLocalMask, uint32& inoutRemoteMask, uint32 mask )
        {
            inoutLocalMask &= ~( inoutRemoteMask & ~mask );
            inoutRemoteMask = mask;
        }

    private:
        /** @brief 자리 @p seat 의 비트입니다. 범위 밖이면 0 이라 어느 표에도 들지 않는다. */
        static constexpr uint32 makeBit( int32 seat ) { return 0 <= seat && seat < kMaxSeats ? 1u << static_cast<uint32>( seat ) : 0u; }
    };
} // namespace sw
