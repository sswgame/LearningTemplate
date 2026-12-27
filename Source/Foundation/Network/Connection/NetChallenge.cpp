#include "pch.h"

#include "Foundation/Network/Connection/NetChallenge.h"

#include "Core/Hash/RandomMix.h"
#include "Core/Math/SecureRandom.h"
#include "Core/Serialization/ByteOrderCodec.h"

#include "Foundation/Network/NetAddress.h"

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

    int64 NetChallenge::computeTimeStep( MonotonicNanoseconds now )
    {
        constexpr int64 kTimeStepNanoseconds = kTimeStep.toNanoseconds();
        const int64     timeStep             = now.count() / kTimeStepNanoseconds;
        return now.count() % kTimeStepNanoseconds < 0 ? timeStep - 1 : timeStep; // 내림 나눗셈(음수 시각도 윈도우 경계가 같다)
    }

    uint64 NetChallenge::makeTokenForTimeStep( const NetAddress& address, uint64 clientSalt, int64 timeStep ) const
    {
        // 키 있는 PRF(SipHash-2-4) 로 (주소, 클라이언트 솔트, 윈도우) 를 묶는다. 키를 모르면 다른 주소의 값을 만들 수 없다.
        // 주소는 주소군 · 16 바이트 · 포트 전체를 넣는다 — 줄인 키는 IPv6 상대끼리 같은 값을 내 남의 주소로 챌린지를 통과시킨다.
        uint8 arrInput[NetAddress::kByteCount + 4 + 2 * sizeof( uint64 )]{};
        Memory::copy( arrInput, address._arrByte, NetAddress::kByteCount );
        arrInput[NetAddress::kByteCount]     = static_cast<uint8>( address._family );
        arrInput[NetAddress::kByteCount + 1] = 0;
        ByteOrderCodec::writeUint16( arrInput + NetAddress::kByteCount + 2, address._port ); // 리틀 엔디언 — 손 바이트(낮은 바이트 먼저)와 같아 토큰 값이 그대로다
        ByteOrderCodec::writeUint64( arrInput + NetAddress::kByteCount + 4, clientSalt );
        ByteOrderCodec::writeUint64( arrInput + NetAddress::kByteCount + 4 + sizeof( uint64 ), static_cast<uint64>( timeStep ) );
        return SecureUtil::sipHash24( _key, arrInput, sizeof( arrInput ) ) | 1u; // 0은 "아직 챌린지를 받지 못했다"는 뜻이라 쓰지 않는다.
    }

    uint64 NetChallenge::makeToken( const NetAddress& address, uint64 clientSalt, MonotonicNanoseconds now ) const
    {
        return makeTokenForTimeStep( address, clientSalt, computeTimeStep( now ) );
    }

    bool NetChallenge::isTokenValid( const NetAddress& address, uint64 clientSalt, uint64 token, MonotonicNanoseconds now ) const
    {
        // 두 윈도우 값을 다 만든 뒤 상수 시간으로 견준다. 어느 바이트 · 어느 윈도우에서 갈렸는지가 응답 시간으로 드러나지 않게 한다.
        const int64  timeStep  = computeTimeStep( now );
        const uint64 current   = makeTokenForTimeStep( address, clientSalt, timeStep );
        const uint64 previous  = makeTokenForTimeStep( address, clientSalt, timeStep - 1 );
        const uint8* pToken    = reinterpret_cast<const uint8*>( &token );
        const bool   bCurrent  = SecureUtil::equalsConstantTime( pToken, reinterpret_cast<const uint8*>( &current ), sizeof( uint64 ) );
        const bool   bPrevious = SecureUtil::equalsConstantTime( pToken, reinterpret_cast<const uint8*>( &previous ), sizeof( uint64 ) );
        return bCurrent || bPrevious;
    }
} // namespace sw
