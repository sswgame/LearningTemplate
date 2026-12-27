#include "pch.h"

#include "Foundation/Network/Transport/NetEmulationTransport.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Duration.h"
#include "Core/Log/DebugReplyLine.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace sw
{
    namespace
    {
        struct NetEmulationTransportInternal
        {
            static constexpr float32 kMaxPercent = 100.0f;

            static constexpr float32 kPercent     = 0.01f;
            static constexpr uint8   kCorruptMask = 0x5A; ///< 깨짐 — 고른 바이트에 XOR 한다

            /** @brief 받는 줄의 힙 순서입니다. `std::*_heap` 은 가장 큰 것을 앞에 두므로 "늦은 것이 작다" 로 견줘 가장 이른 것(같으면 도착 순서)이 앞에 온다. */
            template <typename TDelayed>
            [[nodiscard]] static bool isDeliveredLater( const TDelayed& lhs, const TDelayed& rhs )
            {
                // NOLINTNEXTLINE(readability-suspicious-call-argument): 위 주석 — 힙 순서라 일부러 뒤집어 견준다
                return Ascending<&TDelayed::_deliverTime, &TDelayed::_order>{}( rhs, lhs );
            }

            /** @brief 0 이상의 유한한 숫자를 읽습니다. `inf` 는 0 이상이라 거르지 않으면 정수 칸으로 바꿀 때 정의되지 않은 동작이다. */
            [[nodiscard]] static bool parseNonNegative( string_view text, float32& outValue )
            {
                return StringUtil::parseFloat( text, outValue ) && MathUtil::isFinite( outValue ) && outValue >= 0.0f;
            }

            /** @brief 덮어쓰기 글 · 보고 줄의 실수 반올림 단위(0.01)의 역수입니다. */
            static constexpr float64 kHundredths = 100.0;

            /** @brief 실수를 0.01 단위로 반올림해 가장 짧게 덧붙입니다(초 → ms 처럼 단위를 바꾼 값의 끝자리 오차를 지운다). */
            static void appendRounded( string& inoutText, float64 value )
            {
                utf8 arrBuffer[constant::buffer::kMax32];
                (void)StringUtil::formatNumber( arrBuffer, constant::buffer::kMax32, static_cast<float32>( MathUtil::round( value * kHundredths ) / kHundredths ) );
                inoutText += arrBuffer;
            }

            /** @brief 덮어쓰기 글에 `key=value` 를 덧붙입니다(앞에 칸이 있으면 공백으로 가른다). */
            static void appendValue( string& inoutText, string_view key, float64 value )
            {
                if ( inoutText.empty() == false )
                    inoutText += ' ';
                inoutText += key;
                inoutText += '=';
                appendRounded( inoutText, value );
            }

            /**
             * @struct ConditionField
             * @brief 덮어쓰기 글(`latency=40 lossPercent=2`)의 칸 하나 — 키와 사람 단위(ms · % · KB/s) 값을 조건 칸과 오가는 함수입니다.
             *        `parseOverrides` 와 `makeOverrideText` 가 이 표 하나를 돈다(두 쪽이 키 글 · 단위 바꾸기를 따로 적지 않는다).
             */
            struct ConditionField
            {
                string_view _key;
                float64 ( *_pRead )( const NetEmulationConditions& conditions );
                bool ( *_pWrite )( NetEmulationConditions& conditions, float32 value ); ///< 칸의 범위를 넘으면 false(조건은 그대로)
            };

            template <Duration NetEmulationConditions::* TMember>
            static float64 readDurationField( const NetEmulationConditions& conditions )
            {
                return ( conditions.*TMember ).toSeconds() * constant::time::kMillisecondsPerSecond;
            }
            template <Duration NetEmulationConditions::* TMember>
            [[nodiscard]] static bool writeDurationField( NetEmulationConditions& conditions, float32 value )
            {
                return Duration::fromKeyUnit( static_cast<float64>( value ), constant::time::kNanosecondsPerMillisecond, conditions.*TMember ); // 바깥 글의 수 — 나노초 int64 를 넘으면 거절
            }
            template <float32 NetEmulationConditions::* TMember>
            static float64 readPercent( const NetEmulationConditions& conditions )
            {
                return static_cast<float64>( conditions.*TMember / kPercent );
            }
            template <float32 NetEmulationConditions::* TMember>
            [[nodiscard]] static bool writePercent( NetEmulationConditions& conditions, float32 value )
            {
                conditions.*TMember = MathUtil::min( value, kMaxPercent ) * kPercent;
                return true;
            }
            static float64 readKilobytesPerSecond( const NetEmulationConditions& conditions )
            {
                return static_cast<float64>( conditions._bandwidthBytesPerSecond ) / static_cast<float64>( constant::memory::kBytesPerKilobyte );
            }
            [[nodiscard]] static bool writeKilobytesPerSecond( NetEmulationConditions& conditions, float32 value )
            {
                // 바깥 글의 수 — int32 바이트를 넘는 회선 속도는 거절한다(곱을 int32 로 바꾸면 정의되지 않은 동작이다)
                const float64 bytesPerSecond = static_cast<float64>( value ) * static_cast<float64>( constant::memory::kBytesPerKilobyte );
                if ( bytesPerSecond > static_cast<float64>( std::numeric_limits<int32>::max() ) )
                    return false;
                conditions._bandwidthBytesPerSecond = static_cast<int32>( bytesPerSecond );
                return true;
            }

            using ReportField = DebugReplyLine::Field<NetEmulationReport>;

            static const ConditionField* findConditionField( string_view key );
        };

        /** @brief 덮어쓰기 글의 칸 표입니다. `makeOverrideText` 가 이 차례로 쓴다. */
        constexpr NetEmulationTransportInternal::ConditionField kArrConditionField[] = {
            {         "latency", &NetEmulationTransportInternal::readDurationField<&NetEmulationConditions::_latency>, &NetEmulationTransportInternal::writeDurationField<&NetEmulationConditions::_latency>},
            {          "jitter",  &NetEmulationTransportInternal::readDurationField<&NetEmulationConditions::_jitter>,  &NetEmulationTransportInternal::writeDurationField<&NetEmulationConditions::_jitter>},
            {     "lossPercent",      &NetEmulationTransportInternal::readPercent<&NetEmulationConditions::_lossRate>,      &NetEmulationTransportInternal::writePercent<&NetEmulationConditions::_lossRate>},
            {"duplicatePercent", &NetEmulationTransportInternal::readPercent<&NetEmulationConditions::_duplicateRate>, &NetEmulationTransportInternal::writePercent<&NetEmulationConditions::_duplicateRate>},
            {  "reorderPercent",   &NetEmulationTransportInternal::readPercent<&NetEmulationConditions::_reorderRate>,   &NetEmulationTransportInternal::writePercent<&NetEmulationConditions::_reorderRate>},
            {   "bandwidthKBps",                               &NetEmulationTransportInternal::readKilobytesPerSecond,                               &NetEmulationTransportInternal::writeKilobytesPerSecond},
        };

        /** @brief 보고 줄의 칸 표입니다. `makeLine` 이 이 차례로 쓴다. */
        constexpr NetEmulationTransportInternal::ReportField kArrReportField[] = {
            {"connections",     &DebugReplyLine::appendNumberField<&NetEmulationReport::_connectionCount>,     &DebugReplyLine::parseNumberField<&NetEmulationReport::_connectionCount>},
            {       "sent",     &DebugReplyLine::appendNumberField<&NetEmulationReport::_sentPacketCount>,     &DebugReplyLine::parseNumberField<&NetEmulationReport::_sentPacketCount>},
            {    "dropped",  &DebugReplyLine::appendNumberField<&NetEmulationReport::_droppedPacketCount>,  &DebugReplyLine::parseNumberField<&NetEmulationReport::_droppedPacketCount>},
            {     "resent",  &DebugReplyLine::appendNumberField<&NetEmulationReport::_resentMessageCount>,  &DebugReplyLine::parseNumberField<&NetEmulationReport::_resentMessageCount>},
            {"lossPercent", &DebugReplyLine::appendNumberField<&NetEmulationReport::_measuredLossPercent>, &DebugReplyLine::parseNumberField<&NetEmulationReport::_measuredLossPercent>},
            {      "rttMs",     &DebugReplyLine::appendNumberField<&NetEmulationReport::_rttMilliseconds>,     &DebugReplyLine::parseNumberField<&NetEmulationReport::_rttMilliseconds>},
        };

        const NetEmulationTransportInternal::ConditionField* NetEmulationTransportInternal::findConditionField( string_view key )
        {
            return VectorUtil::findBy<&ConditionField::_key>( kArrConditionField, key );
        }
    } // namespace

    bool NetEmulationConditions::isActive() const
    {
        return _latency > Duration::zero() || _jitter > Duration::zero() || _lossRate > 0.0f || _duplicateRate > 0.0f || _reorderRate > 0.0f || _corruptRate > 0.0f ||
               _bandwidthBytesPerSecond > 0;
    }

    expected<NetEmulationConditions> NetEmulationConditions::parseOverrides( string_view text, const NetEmulationConditions& base )
    {
        using Internal                = NetEmulationTransportInternal;
        NetEmulationConditions parsed = base;
        optional<Error>        failure;
        StringUtil::forEachToken( text, " \t", [&parsed, &failure]( string_view token ) -> bool
        {
            string_view key;
            string_view valueText;
            float32     value = 0.0f;
            // NOLINTNEXTLINE(readability-suspicious-call-argument): 오탐 — `token` 을 열쇠와 값 글로 나누는 차례가 맞다(낱말 `Text` 가 인자 이름과 겹칠 뿐이다)
            if ( StringUtil::trySplitKeyValue( token, key, valueText ) == false || Internal::parseNonNegative( valueText, value ) == false )
            {
                failure.emplace( ErrorType::InvalidArgument, "expected <key>=<non-negative number>", token );
                return false;
            }
            const Internal::ConditionField* pField = Internal::findConditionField( key );
            if ( pField == nullptr )
            {
                // 받는 키는 표의 것이다 — 고칠 사람이 볼 수 있게 대상에 함께 적는다.
                StringBuilder<constant::buffer::kMax256> detail;
                detail.appendFormat( "%# (", key );
                for ( const Internal::ConditionField& field : kArrConditionField )
                {
                    detail.appendFormat( &field == &kArrConditionField[0] ? "%#" : ", %#", field._key );
                }
                detail.append( ")" );
                failure.emplace( ErrorType::InvalidArgument, "unknown key", detail.view() );
                return false;
            }
            if ( pField->_pWrite( parsed, value ) == false )
            {
                failure.emplace( ErrorType::InvalidArgument, "value out of range", token );
                return false;
            }
            return true;
        } );
        if ( failure.has_value() )
            return unexpected( *failure );
        return parsed;
    }

    string NetEmulationConditions::makeOverrideText() const
    {
        string text;
        for ( const NetEmulationTransportInternal::ConditionField& field : kArrConditionField )
        {
            NetEmulationTransportInternal::appendValue( text, field._key, field._pRead( *this ) );
        }
        return text;
    }

    string NetEmulationReport::makeLine() const
    {
        string text{ kLinePrefix };
        DebugReplyLine::appendKeyValues( text, kArrReportField, *this );
        return DebugReplyLine::makeFixed( std::move( text ) );
    }

    bool NetEmulationReport::tryParseLine( string_view line, NetEmulationReport& outReport )
    {
        return DebugReplyLine::tryParseKeyValues( line, kLinePrefix, kArrReportField, outReport );
    }

    NetEmulationTransport::NetEmulationTransport( INetTransport* pInner, uint32 seed )
        : _mutex{}
        , _pInner{ pInner }
        , _listPending{}
        , _listIncoming{}
        , _receivedBytes{}
        , _mapLink{}
        , _defaultConditions{}
        , _incomingConditions{}
        , _stats{}
        , _time{}
        , _outageUntil{ MonotonicNanoseconds::min() }
        , _order{ 0 }
        , _random{ seed }
    {
    }

    void NetEmulationTransport::setIncomingConditions( const NetEmulationConditions& conditions )
    {
        ScopedLock<mutex> lock{ _mutex };
        _incomingConditions = conditions;
    }

    NetEmulationConditions NetEmulationTransport::getIncomingConditions() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _incomingConditions;
    }

    void NetEmulationTransport::startOutage( Duration duration )
    {
        ScopedLock<mutex> lock{ _mutex };
        _outageUntil = duration > Duration::zero() ? _time + duration : MonotonicNanoseconds::min();
    }

    bool NetEmulationTransport::isInOutage() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _time < _outageUntil;
    }

    void NetEmulationTransport::setDefaultConditions( const NetEmulationConditions& conditions )
    {
        ScopedLock<mutex> lock{ _mutex };
        _defaultConditions = conditions;
        for ( auto& [to, link] : _mapLink )
        {
            if ( link._bOverride == SW_FALSE )
                link._conditions = conditions;
        }
    }

    NetEmulationConditions NetEmulationTransport::getDefaultConditions() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _defaultConditions;
    }

    void NetEmulationTransport::setConditions( const NetAddress& to, const NetEmulationConditions& conditions )
    {
        ScopedLock<mutex> lock{ _mutex };
        LinkState&        link = getOrCreateLink( to );
        link._conditions       = conditions;
        link._bOverride        = SW_TRUE;
    }

    void NetEmulationTransport::clearConditions( const NetAddress& to )
    {
        ScopedLock<mutex> lock{ _mutex };
        LinkState* const  pLink = findLink( to );
        if ( pLink == nullptr )
            return; // 덮어쓴 적이 없다 — 이미 기본 조건이다
        pLink->_conditions = _defaultConditions;
        pLink->_bOverride  = SW_FALSE;
        removeIdleLinkLocked( to );
    }

    NetEmulationConditions NetEmulationTransport::findConditions( const NetAddress& to ) const
    {
        ScopedLock<mutex>      lock{ _mutex };
        const LinkState* const pLink = findLink( to );
        return pLink != nullptr ? pLink->_conditions : _defaultConditions;
    }

    bool NetEmulationTransport::send( const NetAddress& to, const uint8* pData, int32 size )
    {
        const bool bCannotSend = _pInner == nullptr || pData == nullptr || size <= 0;
        if ( bCannotSend )
            return false;
        ScopedLock<mutex> lock{ _mutex };
        if ( _time < _outageUntil )
        {
            // 끊김 — 보내는 쪽은 모른다(손실과 같다).
            ++_stats._droppedCount;
            ++_stats._outageDroppedCount;
            return true;
        }
        // 회선 상태는 줄을 세울 때에만 만든다 — 그대로 넘기거나 버리는 패킷은 목적지마다 칸을 남기지 않는다. 조건은 값으로 잡는다(아래에서 칸을 만들면 표가 다시 짜인다).
        const LinkState* const       pKnownLink = findLink( to );
        const NetEmulationConditions conditions = pKnownLink != nullptr ? pKnownLink->_conditions : _defaultConditions;
        if ( conditions._pDropFilter != nullptr && conditions._pDropFilter( to, pData, size, conditions._pDropFilterContext ) )
        {
            ++_stats._droppedCount;
            ++_stats._filteredCount;
            return true;
        }
        // 나쁘게 할 것이 없고 줄도 비었으면 그대로 넘긴다(순서를 지킨다).
        const bool bQueueEmpty = pKnownLink == nullptr || pKnownLink->_queuedBytes == 0;
        if ( conditions.isActive() == false && bQueueEmpty )
        {
            ++_stats._sentCount;
            return _pInner->send( to, pData, size );
        }
        if ( _random.nextFloat() < conditions._lossRate )
        {
            ++_stats._droppedCount;
            return true; // 손실은 보내는 쪽이 모른다
        }
        LinkState&  link       = getOrCreateLink( to );
        const bool  bDuplicate = _random.nextFloat() < conditions._duplicateRate;
        const int32 copyCount  = bDuplicate ? 2 : 1;
        _stats._duplicatedCount += bDuplicate ? 1u : 0u;
        for ( int32 copy = 0; copy < copyCount; ++copy )
        {
            if ( conditions._maxQueuedBytes > 0 && link._queuedBytes + static_cast<uint64>( size ) > static_cast<uint64>( conditions._maxQueuedBytes ) )
            {
                ++_stats._droppedCount;
                ++_stats._queueDropCount;
                continue;
            }
            bool           bReordered = false;
            const Duration delay      = drawDelayLocked( conditions, bReordered );
            _stats._reorderedCount += bReordered ? 1u : 0u;
            MonotonicNanoseconds departTime = _time;
            if ( conditions._bandwidthBytesPerSecond > 0 )
            {
                // 회선이 비어야 나간다 — 이 패킷이 회선을 차지하는 시간만큼 뒤 패킷이 밀린다.
                departTime      = MathUtil::max( _time, link._busyUntil );
                link._busyUntil = departTime + Duration::fromSeconds( size ) / conditions._bandwidthBytesPerSecond;
                departTime      = link._busyUntil;
            }
            Delayed pending;
            pending._buffer.assign( pData, static_cast<size_t>( size ) );
            if ( conditions._corruptRate > 0.0f && _random.nextFloat() < conditions._corruptRate )
            {
                // 한 바이트를 뒤집는다 — 받는 쪽 체크섬이 걸러야 한다. 깨짐 난수는 켰을 때만 뽑아 다른 조건의 수열을 바꾸지 않는다.
                const int32 index = MathUtil::min( size - 1, static_cast<int32>( _random.nextFloat() * static_cast<float32>( size ) ) );
                pending._buffer.data()[index] ^= NetEmulationTransportInternal::kCorruptMask;
                ++_stats._corruptedCount;
            }
            pending._address     = to;
            pending._deliverTime = departTime + MathUtil::max( Duration::zero(), delay );
            pending._order       = _order++;
            link._queuedBytes += static_cast<uint64>( size );
            _listPending.push_back( std::move( pending ) );
        }
        removeIdleLinkLocked( to ); // 큐 상한이 사본을 모두 버렸으면 줄 선 것이 없는 칸이 남는다
        return true;
    }

    bool NetEmulationTransport::receive( NetAddress& outFrom, SecretBuffer& outBuffer )
    {
        if ( _pInner == nullptr )
            return false;
        ScopedLock<mutex> lock{ _mutex };
        // 받는 쪽 조건도 끊김도 없고 늦춘 것도 없으면 그대로 받는다(순서와 할당이 그대로다).
        const bool bPassThrough = _incomingConditions.isActive() == false && _time >= _outageUntil && _listIncoming.empty();
        if ( bPassThrough )
            return _pInner->receive( outFrom, outBuffer );
        pullIncomingLocked();
        // 때가 된 것 가운데 가장 이른 것(같으면 도착 순서)을 넘긴다. 힙의 맨 앞이 때가 아니면 때가 된 것이 없다.
        if ( _listIncoming.empty() || _listIncoming.front()._deliverTime > _time )
            return false;
        std::pop_heap( _listIncoming.begin(), _listIncoming.end(), &NetEmulationTransportInternal::isDeliveredLater<Delayed> );
        Delayed& due = _listIncoming.back();
        outFrom      = due._address;
        outBuffer.swap( due._buffer );
        _listIncoming.pop_back();
        return true;
    }

    void NetEmulationTransport::pullIncomingLocked()
    {
        const NetEmulationConditions& conditions = _incomingConditions;
        NetAddress                    from;
        while ( _pInner->receive( from, _receivedBytes ) )
        {
            const bool bOutage = _time < _outageUntil;
            if ( bOutage || _random.nextFloat() < conditions._lossRate )
            {
                ++( bOutage ? _stats._outageDroppedCount : _stats._incomingDroppedCount );
                _receivedBytes.secureZero(); // 버린 데이터그램을 다음 받기까지 들고 있지 않는다
                continue;
            }
            bool           bReordered = false; // 받는 쪽 뒤바꿈은 `_incomingDelayedCount` 로만 센다
            const Duration delay      = drawDelayLocked( conditions, bReordered );
            Delayed&       incoming   = _listIncoming.emplace_back();
            incoming._buffer          = std::move( _receivedBytes );
            incoming._address         = from;
            incoming._deliverTime     = _time + MathUtil::max( Duration::zero(), delay );
            incoming._order           = _order++;
            std::push_heap( _listIncoming.begin(), _listIncoming.end(), &NetEmulationTransportInternal::isDeliveredLater<Delayed> );
            _stats._incomingDelayedCount += delay > Duration::zero() ? 1u : 0u;
        }
    }

    NetAddress NetEmulationTransport::getLocalAddress() const
    {
        return _pInner != nullptr ? _pInner->getLocalAddress() : NetAddress{};
    }

    void NetEmulationTransport::update( MonotonicNanoseconds now )
    {
        vector<Delayed> listDue;
        {
            ScopedLock<mutex> lock{ _mutex };
            _time = MathUtil::max( _time, now );
            // 때가 된 것을 전할 때 · 보낸 순서로 넘긴다.
            const auto dueEnd = std::partition( _listPending.begin(), _listPending.end(), [this]( const Delayed& pending ) SW_REQUIRES_LOCK( _mutex )
            { return pending._deliverTime <= _time; } );
            listDue.assign( std::make_move_iterator( _listPending.begin() ), std::make_move_iterator( dueEnd ) );
            _listPending.erase( _listPending.begin(), dueEnd );
            VectorUtil::sort( listDue, Ascending<&Delayed::_deliverTime, &Delayed::_order>{} );
            for ( const Delayed& pending : listDue )
            {
                ++_stats._sentCount;
                LinkState* const pLink = findLink( pending._address );
                if ( pLink == nullptr )
                    continue;
                pLink->_queuedBytes = pLink->_queuedBytes >= pending._buffer.size() ? pLink->_queuedBytes - pending._buffer.size() : 0;
                removeIdleLinkLocked( pending._address );
            }
        }
        if ( _pInner == nullptr )
            return;
        for ( const Delayed& pending : listDue )
        {
            (void)_pInner->send( pending._address, pending._buffer.data(), static_cast<int32>( pending._buffer.size() ) ); // 안쪽 실패는 손실과 같다
        }
        _pInner->update( now );
    }

    bool NetEmulationTransport::waitForReceive( Duration timeout )
    {
        Duration wait = timeout;
        {
            ScopedLock<mutex> lock{ _mutex };
            // 엔드포인트 스레드는 자기 기한까지만 잔다 — 늦춘 패킷의 때를 넘겨 자면 흉내 낸 지연에 잠든 시간이 더해진다. 시각은 마지막 `update` 기준이다.
            for ( const Delayed& pending : _listPending )
            {
                wait = MathUtil::min( wait, pending._deliverTime - _time );
            }
            if ( _listIncoming.empty() == false )
                wait = MathUtil::min( wait, _listIncoming.front()._deliverTime - _time );
        }
        return _pInner != nullptr && _pInner->waitForReceive( MathUtil::max( Duration::zero(), wait ) );
    }

    void NetEmulationTransport::wake()
    {
        if ( _pInner != nullptr )
            _pInner->wake();
    }

    void NetEmulationTransport::markHandshakeComplete( const NetAddress& remote )
    {
        if ( _pInner != nullptr )
            _pInner->markHandshakeComplete( remote ); // 늦추지 않는다(회선을 지나는 패킷이 아니라 접속을 받았다는 알림)
    }

    NetEmulationStats NetEmulationTransport::getStats() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _stats;
    }

    size_t NetEmulationTransport::getQueuedCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _listPending.size();
    }

    NetEmulationTransport::LinkState* NetEmulationTransport::findLink( const NetAddress& to )
    {
        const auto iter = _mapLink.find( to );
        return iter != _mapLink.end() ? &iter->second : nullptr;
    }

    const NetEmulationTransport::LinkState* NetEmulationTransport::findLink( const NetAddress& to ) const
    {
        const auto iter = _mapLink.find( to );
        return iter != _mapLink.end() ? &iter->second : nullptr;
    }

    NetEmulationTransport::LinkState& NetEmulationTransport::getOrCreateLink( const NetAddress& to )
    {
        const auto [iter, bInserted] = _mapLink.try_emplace( to );
        if ( bInserted )
            iter->second._conditions = _defaultConditions;
        return iter->second;
    }

    void NetEmulationTransport::removeIdleLinkLocked( const NetAddress& to )
    {
        const auto iter = _mapLink.find( to );
        if ( iter == _mapLink.end() )
            return;
        const LinkState& link  = iter->second;
        const bool       bIdle = link._bOverride == SW_FALSE && link._queuedBytes == 0 && link._busyUntil <= _time;
        if ( bIdle )
            _mapLink.erase( iter );
    }

    Duration NetEmulationTransport::drawDelayLocked( const NetEmulationConditions& conditions, bool& outbReordered )
    {
        Duration delay = conditions._latency + conditions._jitter.scaledBy( static_cast<float64>( _random.nextFloat() * 2.0f - 1.0f ) );
        outbReordered  = _random.nextFloat() < conditions._reorderRate;
        if ( outbReordered )
            delay += conditions._reorderDelay;
        return delay;
    }
} // namespace sw
