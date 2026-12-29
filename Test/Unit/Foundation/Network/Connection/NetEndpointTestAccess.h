#pragma once
#include "Core/Time/Duration.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Time/TimePointFwd.h"

#include "Foundation/Network/Connection/NetEndpoint.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

namespace sw
{
    /** @brief `NetEndpoint` 의 테스트 전용 읽기 창구입니다. 운영 코드는 이 값을 부르지 않아 멤버를 private 로 닫았고, 개발 구성 칸(`PROPERTY( NoSave )`)으로 읽는다. 잠금이 필요한 칸은 여기서 직접 잡는다. */
    struct NetEndpointTestAccess
    {
        static constexpr const utf8* kComputeNextDueTime = "computeNextDueTime";
        static constexpr const utf8* kComputeWait = "computeWait";

        static constexpr const utf8* kMutexField          = "_mutex";
        static constexpr const utf8* kDebugHoldField      = "_bDebugHold";
        static constexpr const utf8* kSlotVisitCountField = "_slotVisitCount";

        /** @brief 지금 디버거 대기를 알리는지입니다(마지막 `update` 기준, Shipping 은 항상 false). */
        static bool isDebugHoldAnnounced( const NetEndpoint& endpoint )
        {
            // `_mutex` 는 mutable 이라 const 엔드포인트도 잠글 수 있다(칸은 const 참조로 나온다).
            scoped_lock<mutex> lock{ const_cast<mutex&>( test::ReflectedFieldRead::readReference<mutex>( endpoint, kMutexField ) ) };
            return test::ReflectedFieldRead::readReference<uint8>( endpoint, kDebugHoldField ) == SW_TRUE;
        }
        /** @brief `update` 가 지금까지 들여다본 슬롯 수의 합입니다(기한이 된 연결만 보는지 확인한다). */
        static uint64 getSlotVisitCount( const NetEndpoint& endpoint )
        {
            return test::ReflectedFieldRead::readReference<DevCounter>( endpoint, kSlotVisitCountField ).get();
        }
        /** @brief 데이터그램(헤더 포함)의 패킷 종류입니다. 체크섬은 보지 않으며, 너무 짧거나 모르는 종류 번호면 비어 있습니다(보낸 패킷을 골라내는 필터가 쓴다). */
        static optional<NetEndpoint::PacketType> peekPacketType( const uint8* pData, int32 size )
        {
            constexpr int32 kPacketHeaderSize = 8; // 헤더 값 4 바이트와 체크섬 4 바이트
            if ( pData == nullptr || size <= kPacketHeaderSize )
                return nullopt;
            BitReader    reader( pData + kPacketHeaderSize, size - kPacketHeaderSize );
            const uint32 type = reader.readBits( 3 );
            if ( type >= static_cast<uint32>( NetEndpoint::PacketType::Count ) )
                return nullopt;
            return static_cast<NetEndpoint::PacketType>( type );
        }
        static MonotonicNanoseconds computeNextDueTime( MonotonicNanoseconds now, const NetEndpointSlot& slot, const NetEndpointDesc& settings, Duration timeout ) { return test::ReflectedMethod<MonotonicNanoseconds( MonotonicNanoseconds, const NetEndpointSlot&, const NetEndpointDesc&, Duration )>::callStatic<NetEndpoint>( kComputeNextDueTime, now, slot, settings, timeout ); }
        static Duration             computeWait( MonotonicNanoseconds now, MonotonicNanoseconds nextUpdateTime, Duration maxWait ) { return test::ReflectedMethod<Duration( MonotonicNanoseconds, MonotonicNanoseconds, Duration )>::callStatic<NetEndpoint>( kComputeWait, now, nextUpdateTime, maxWait ); }
    };
} // namespace sw
