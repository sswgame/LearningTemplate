#include "pch.h"

#include "Core/Hash/RandomMix.h"
#include "Core/Hash/SecureUtil.h"
#include "Core/Math/SecureRandom.h"
#include "Core/Serialization/ByteOrderCodec.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/NetAddress.h"

#include <cstring>

namespace sw
{
    NetChallenge::NetChallenge()
        : _saltKey{}
        , _key{}
        , _saltCount{ 0 }
    {
    }

    bool NetChallenge::initialize( uint64 saltSeed, bool bAllowFixedSeed )
    {
        if ( saltSeed != 0 && bAllowFixedSeed == false )
            return false;
        // 솔트와 챌린지 값은 각자의 키를 쓰는 PRF(SipHash) 다. 솔트는 선에 실리므로 splitmix 같은 되돌릴 수 있는 수열이면 엿본 솔트로 상태를 되찾아
        // 남의 연결 솔트(평문 방식의 연결 토큰)와 키를 맞힌다. 고정 시드는 시드에서 키를 만들어 맞힐 수 있으므로 개발 구성만 받는다.
        _saltKey   = saltSeed != 0 ? SipHashKey{ RandomMix::mix64( saltSeed ), RandomMix::mix64( saltSeed + RandomMix::kGoldenRatio64 ) }
                                   : SipHashKey{ SecureRandom::nextUint64(), SecureRandom::nextUint64() };
        _key       = saltSeed != 0 ? SipHashKey{ RandomMix::mix64( saltSeed ^ RandomMix::kGoldenRatio64 ), RandomMix::mix64( ~saltSeed ) }
                                   : SipHashKey{ SecureRandom::nextUint64(), SecureRandom::nextUint64() };
        _saltCount = 0;
        return true;
    }

    uint64 NetChallenge::nextSalt()
    {
        uint8 arrCounter[8];
        ByteOrderCodec::writeUint64( arrCounter, ++_saltCount );
        const uint64 salt = SecureUtil::sipHash24( _saltKey, arrCounter, sizeof( arrCounter ) );
        return salt != 0 ? salt : 1u; // 0 은 "아직 솔트를 받지 못했다" 는 뜻이다
    }

    int64 NetChallenge::computeWindow( MonotonicNanoseconds now )
    {
        constexpr int64 kWindowNanoseconds = kWindow.toNanoseconds();
        const int64     window             = now.count() / kWindowNanoseconds;
        return now.count() % kWindowNanoseconds < 0 ? window - 1 : window; // 내림 나눗셈(음수 시각도 윈도우 경계가 같다)
    }

    uint64 NetChallenge::makeTokenForWindow( const NetAddress& address, uint64 clientSalt, int64 window ) const
    {
        // 키 있는 PRF(SipHash-2-4) 로 (주소, 클라이언트 솔트, 윈도우) 를 묶는다. 키를 모르면 다른 주소의 값을 만들 수 없다.
        // 주소는 주소군 · 16 바이트 · 포트 전체를 넣는다 — 줄인 키는 IPv6 상대끼리 같은 값을 내 남의 주소로 챌린지를 통과시킨다.
        uint8 arrInput[NetAddress::kByteCount + 4 + 16]{};
        std::memcpy( arrInput, address._arrByte, NetAddress::kByteCount );
        arrInput[NetAddress::kByteCount]     = static_cast<uint8>( address._family );
        arrInput[NetAddress::kByteCount + 1] = 0;
        arrInput[NetAddress::kByteCount + 2] = static_cast<uint8>( address._port & 0xFFu );
        arrInput[NetAddress::kByteCount + 3] = static_cast<uint8>( address._port >> 8 );
        ByteOrderCodec::writeUint64( arrInput + NetAddress::kByteCount + 4, clientSalt );
        ByteOrderCodec::writeUint64( arrInput + NetAddress::kByteCount + 12, static_cast<uint64>( window ) );
        return SecureUtil::sipHash24( _key, arrInput, sizeof( arrInput ) ) | 1u; // 0은 "아직 챌린지를 받지 못했다"는 뜻이라 쓰지 않는다.
    }

    uint64 NetChallenge::makeToken( const NetAddress& address, uint64 clientSalt, MonotonicNanoseconds now ) const
    {
        return makeTokenForWindow( address, clientSalt, computeWindow( now ) );
    }

    bool NetChallenge::isTokenValid( const NetAddress& address, uint64 clientSalt, uint64 token, MonotonicNanoseconds now ) const
    {
        // 두 윈도우 값을 다 만든 뒤 상수 시간으로 견준다. 어느 바이트 · 어느 윈도우에서 갈렸는지가 응답 시간으로 드러나지 않게 한다.
        const int64  window    = computeWindow( now );
        const uint64 current   = makeTokenForWindow( address, clientSalt, window );
        const uint64 previous  = makeTokenForWindow( address, clientSalt, window - 1 );
        const uint8* pToken    = reinterpret_cast<const uint8*>( &token );
        const bool   bCurrent  = SecureUtil::equalsConstantTime( pToken, reinterpret_cast<const uint8*>( &current ), sizeof( uint64 ) );
        const bool   bPrevious = SecureUtil::equalsConstantTime( pToken, reinterpret_cast<const uint8*>( &previous ), sizeof( uint64 ) );
        return bCurrent || bPrevious;
    }
} // namespace sw
