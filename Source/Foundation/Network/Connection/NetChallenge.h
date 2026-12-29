/**
 * @file NetChallenge.h
 * @brief 연결 핸드셰이크의 상태 없는 챌린지 값과 솔트를 만듭니다.
 * @details 서버는 연결 요청에 슬롯을 잡지 않고 챌린지 값만 돌려준다. 값은 비밀 키, 주소, 클라이언트 솔트, 시간 윈도우를 섞어 만들고,
 *          그 값을 되돌려 주는 응답이 값을 만든 윈도우나 그다음 윈도우 안(`kTimeStep` 의 1~2배)에 와야 유효하다.
 *          값은 128 비트 키의 SipHash-2-4(키 있는 PRF, `SecureUtil::sipHash24`)이고, 솔트도 다른 키의 SipHash 이고, 두 키 모두 운영체제 난수에서 뽑는다(솔트는 선에 실린다).
 *          위조한 주소로 슬롯을 채우는 공격을 막는다. 64 비트 값이라 긴 메시지 인증에는 쓰지 않는다.
 *
 *          스레드: 잠금이 없다. `NetEndpoint` 의 값 멤버로 그 잠금 안에서만 쓴다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Hash/SecureUtil.h"
#include "Core/Time/TimePoint.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct NetAddress;

    /**
     * @class NetChallenge
     * @brief 챌린지 값의 비밀 키와 솔트 수열을 쥡니다. 서버는 챌린지 값을, 클라이언트는 자기 솔트를 여기서 받습니다.
     */
    REFLECT( DevReflect )
    class SW_API NetChallenge
    {
    public:
        REFLECT_BODY( DevReflect );
        static constexpr Duration kTimeStep = Duration::fromSeconds( 5 ); ///< 챌린지 값의 시간 윈도우. 값을 만든 윈도우와 그다음 윈도우 동안 유효하다.

        NetChallenge();

        /**
         * @brief 솔트 수열을 시드하고 챌린지 키를 정합니다. @p saltSeed 가 0이면 둘 다 운영체제 난수입니다(위조 연결을 막는다). 0 이 아니면 키도 시드에서 만든다(테스트 · 결정적 시뮬레이션).
         * @return 고정 시드인데 @p bAllowFixedSeed 가 거짓이면(배포 구성) 키를 바꾸지 않고 false 입니다. 시드를 아는 사람은 챌린지 값과 솔트를 맞힌다.
         */
        [[nodiscard]] bool initialize( uint64 saltSeed, bool bAllowFixedSeed );

        /** @brief 다음 솔트입니다 — 솔트 키의 SipHash(순번). 0 이 되지 않고, 앞 솔트들에서 맞힐 수 없다. */
        uint64 nextSalt();
        /** @brief @p now 가 속한 윈도우의 챌린지 값입니다. 0 이 되지 않습니다. */
        uint64 makeToken( const NetAddress& address, uint64 clientSalt, MonotonicNanoseconds now ) const;
        /** @brief @p token 이 이번 윈도우나 바로 앞 윈도우에서 만든 값인지 봅니다. */
        [[nodiscard]] bool isTokenValid( const NetAddress& address, uint64 clientSalt, uint64 token, MonotonicNanoseconds now ) const;

    private:
        uint64 makeTokenForTimeStep( const NetAddress& address, uint64 clientSalt, int64 timeStep ) const;
        /** @brief @p now 가 속한 윈도우 번호입니다(`kTimeStep` 로 내림 나눗셈). */
        FUNCTION( TestCallable )
        static int64 computeTimeStep( MonotonicNanoseconds now );

    private:
        SipHashKey _saltKey;   ///< 솔트 PRF 의 비밀 키. 솔트는 (키, 순번) 의 SipHash 라 받은 솔트에서 다음 솔트를 맞힐 수 없다
        SipHashKey _key;       ///< 서버 전용. 챌린지 값의 비밀 키(솔트 키와 따로 뽑는다).
        uint64     _saltCount; ///< 지금까지 낸 솔트 수(PRF 입력)
    };
} // namespace sw
