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
        struct NetEmulationInternal
        {
            static constexpr float32 kPercent     = 0.01f;
            static constexpr uint8   kCorruptMask = 0x5A; ///< 깨짐 — 고른 바이트에 XOR 한다

            /** @brief 0 이상의 유한한 숫자를 읽습니다. `inf` 는 0 이상이라 거르지 않으면 정수 칸으로 바꿀 때 정의되지 않은 동작이다. */
            [[nodiscard]] static bool parseNonNegative( string_view text, float32& outValue )
            {
                return StringUtil::parseFloat( text, outValue ) && std::isfinite( outValue ) && outValue >= 0.0f;
            }

            /** @brief 덮어쓰기 글 · 보고 줄의 실수 반올림 단위(0.01)의 역수입니다. */
            static constexpr float64 kHundredths = 100.0;

            /** @brief ` key=value` 를 덧붙입니다. 실수는 0.01 단위로 반올림해 가장 짧게 쓴다(초 → ms 처럼 단위를 바꾼 값의 끝자리 오차를 지운다). */
            static void appendValue( string& inoutText, string_view key, float64 value )
            {
                utf8 arrBuffer[constant::buffer::kMax32];
                (void)StringUtil::formatNumber( arrBuffer, constant::buffer::kMax32, static_cast<float32>( MathUtil::round( value * kHundredths ) / kHundredths ) );
                if ( inoutText.empty() == false )
                    inoutText += ' ';
                inoutText += key;
                inoutText += '=';
                inoutText += arrBuffer;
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
                conditions.*TMember = MathUtil::min( value, 100.0f ) * kPercent;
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

            /**
             * @struct ReportField
             * @brief 보고 줄의 칸 하나 — 키와 그 칸을 쓰는 함수 · 읽는 함수입니다. `NetEmulationReport::makeLine` 과 `tryParseLine` 이 이 표 하나를 돈다.
             */
            struct ReportField
            {
                string_view _key;
                void ( *_pAppend )( string& inoutText, string_view key, const NetEmulationReport& report );
                bool ( *_pParse )( string_view text, NetEmulationReport& outReport );
            };

            static void appendReportValue( string& inoutText, string_view key, int32 value ) { appendInteger( inoutText, key, value ); }
            static void appendReportValue( string& inoutText, string_view key, uint64 value ) { appendInteger( inoutText, key, value ); }
            static void appendReportValue( string& inoutText, string_view key, float32 value ) { appendValue( inoutText, key, static_cast<float64>( value ) ); }

            template <typename TInteger>
            static void appendInteger( string& inoutText, string_view key, TInteger value )
            {
                inoutText += ' ';
                inoutText += key;
                inoutText += '=';
                StringUtil::appendNumber( inoutText, value );
            }

            [[nodiscard]] static bool parseReportValue( string_view text, int32& outValue ) { return StringUtil::parseInt( text, outValue ); }
            [[nodiscard]] static bool parseReportValue( string_view text, uint64& outValue ) { return StringUtil::parseUint64( text, outValue ); }
            [[nodiscard]] static bool parseReportValue( string_view text, float32& outValue ) { return StringUtil::parseFloat( text, outValue ); }

            template <auto TMember>
            static void appendReportMember( string& inoutText, string_view key, const NetEmulationReport& report )
            {
                appendReportValue( inoutText, key, report.*TMember );
            }
            template <auto TMember>
            [[nodiscard]] static bool parseReportMember( string_view text, NetEmulationReport& outReport )
            {
                return parseReportValue( text, outReport.*TMember );
            }

            static const ConditionField* findConditionField( string_view key );
            static const ReportField*    findReportField( string_view key );
        };

        /** @brief 덮어쓰기 글의 칸 표입니다. `makeOverrideText` 가 이 차례로 쓴다. */
        constexpr NetEmulationInternal::ConditionField kArrConditionField[] = {
            {         "latency", &NetEmulationInternal::readDurationField<&NetEmulationConditions::_latency>, &NetEmulationInternal::writeDurationField<&NetEmulationConditions::_latency>},
            {          "jitter",  &NetEmulationInternal::readDurationField<&NetEmulationConditions::_jitter>,  &NetEmulationInternal::writeDurationField<&NetEmulationConditions::_jitter>},
            {     "lossPercent",      &NetEmulationInternal::readPercent<&NetEmulationConditions::_lossRate>,      &NetEmulationInternal::writePercent<&NetEmulationConditions::_lossRate>},
            {"duplicatePercent", &NetEmulationInternal::readPercent<&NetEmulationConditions::_duplicateRate>, &NetEmulationInternal::writePercent<&NetEmulationConditions::_duplicateRate>},
            {  "reorderPercent",   &NetEmulationInternal::readPercent<&NetEmulationConditions::_reorderRate>,   &NetEmulationInternal::writePercent<&NetEmulationConditions::_reorderRate>},
            {   "bandwidthKBps",                               &NetEmulationInternal::readKilobytesPerSecond,                               &NetEmulationInternal::writeKilobytesPerSecond},
        };

        /** @brief 보고 줄의 칸 표입니다. `makeLine` 이 이 차례로 쓴다. */
        constexpr NetEmulationInternal::ReportField kArrReportField[] = {
            {"connections",     &NetEmulationInternal::appendReportMember<&NetEmulationReport::_connectionCount>,     &NetEmulationInternal::parseReportMember<&NetEmulationReport::_connectionCount>},
            {       "sent",     &NetEmulationInternal::appendReportMember<&NetEmulationReport::_sentPacketCount>,     &NetEmulationInternal::parseReportMember<&NetEmulationReport::_sentPacketCount>},
            {    "dropped",  &NetEmulationInternal::appendReportMember<&NetEmulationReport::_droppedPacketCount>,  &NetEmulationInternal::parseReportMember<&NetEmulationReport::_droppedPacketCount>},
            {     "resent",  &NetEmulationInternal::appendReportMember<&NetEmulationReport::_resentMessageCount>,  &NetEmulationInternal::parseReportMember<&NetEmulationReport::_resentMessageCount>},
            {"lossPercent", &NetEmulationInternal::appendReportMember<&NetEmulationReport::_measuredLossPercent>, &NetEmulationInternal::parseReportMember<&NetEmulationReport::_measuredLossPercent>},
            {      "rttMs",     &NetEmulationInternal::appendReportMember<&NetEmulationReport::_rttMilliseconds>,     &NetEmulationInternal::parseReportMember<&NetEmulationReport::_rttMilliseconds>},
        };

        const NetEmulationInternal::ConditionField* NetEmulationInternal::findConditionField( string_view key )
        {
            for ( const ConditionField& field : kArrConditionField )
            {
                if ( field._key == key )
                    return &field;
            }
            return nullptr;
        }

        const NetEmulationInternal::ReportField* NetEmulationInternal::findReportField( string_view key )
        {
            for ( const ReportField& field : kArrReportField )
            {
                if ( field._key == key )
                    return &field;
            }
            return nullptr;
        }
    } // namespace
} // namespace sw

namespace sw
{
    bool NetEmulationConditions::isActive() const
    {
        return _latency > Duration::zero() || _jitter > Duration::zero() || _lossRate > 0.0f || _duplicateRate > 0.0f || _reorderRate > 0.0f || _corruptRate > 0.0f ||
               _bandwidthBytesPerSecond > 0;
    }

    expected<NetEmulationConditions> NetEmulationConditions::parseOverrides( string_view text, const NetEmulationConditions& base )
    {
        using Internal                = NetEmulationInternal;
        NetEmulationConditions parsed = base;
        optional<Error>        failure;
        StringUtil::forEachToken( text, " 	", [&parsed, &failure]( string_view token ) -> bool
        {
            string_view key;
            string_view valueText;
            float32     value = 0.0f;
            if ( StringUtil::trySplitKeyValue( token, key, valueText ) == false || Internal::parseNonNegative( valueText, value ) == false )
            {
                failure.emplace( ErrorKind::InvalidArgument, "expected <key>=<non-negative number>", token );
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
                failure.emplace( ErrorKind::InvalidArgument, "unknown key", detail.view() );
                return false;
            }
            if ( pField->_pWrite( parsed, value ) == false )
            {
                failure.emplace( ErrorKind::InvalidArgument, "value out of range", token );
                return false;
            }
            return true;
        } );
        if ( failure.has_value() )
            return unexpected( std::move( *failure ) );
        return parsed;
    }

    string NetEmulationConditions::makeOverrideText() const
    {
        string text;
        for ( const NetEmulationInternal::ConditionField& field : kArrConditionField )
        {
            NetEmulationInternal::appendValue( text, field._key, field._pRead( *this ) );
        }
        return text;
    }

    string NetEmulationReport::makeLine() const
    {
        string text{ kLinePrefix };
        for ( const NetEmulationInternal::ReportField& field : kArrReportField )
        {
            field._pAppend( text, field._key, *this );
        }
        return DebugReplyLine::makeFixed( std::move( text ) );
    }

    bool NetEmulationReport::tryParseLine( string_view line, NetEmulationReport& outReport )
    {
        const size_t prefixAt = line.find( kLinePrefix );
        if ( prefixAt == string_view::npos )
            return false;
        NetEmulationReport parsed;
        bool               bOk = true;
        StringUtil::forEachToken( line.substr( prefixAt + string_view( kLinePrefix ).size() ), " \t", [&parsed, &bOk]( string_view token ) -> bool
        {
            string_view key;
            string_view value;
            if ( StringUtil::trySplitKeyValue( token, key, value ) == false )
                return true; // 머리 뒤의 다른 글(로그 꼬리)은 건너뛴다
            // 모르는 키는 다른 형식의 줄이다 — 건너뛰지 않고 거절한다
            const NetEmulationInternal::ReportField* pField = NetEmulationInternal::findReportField( key );
            bOk                                             = pField != nullptr && pField->_pParse( value, parsed );
            return bOk;
        } );
        if ( bOk )
            outReport = parsed;
        return bOk;
    }

    NetEmulationTransport::NetEmulationTransport( INetTransport* pInner, uint32 seed )
        : _mutex{}
        , _pInner{ pInner }
        , _listPending{}
        , _listIncoming{}
        , _receivedBytes{}
        , _listLink{}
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
        for ( LinkState& link : _listLink )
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
        LinkState&        link = getOrCreateLink( to );
        link._conditions       = _defaultConditions;
        link._bOverride        = SW_FALSE;
    }

    NetEmulationConditions NetEmulationTransport::findConditions( const NetAddress& to ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        const LinkState*  pLink = VectorUtil::findBy<&LinkState::_to>( _listLink, to );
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
        LinkState&                    link       = getOrCreateLink( to );
        const NetEmulationConditions& conditions = link._conditions;
        if ( conditions._pDropFilter != nullptr && conditions._pDropFilter( to, pData, size, conditions._pDropFilterContext ) )
        {
            ++_stats._droppedCount;
            ++_stats._filteredCount;
            return true;
        }
        // 나쁘게 할 것이 없고 줄도 비었으면 그대로 넘긴다(순서를 지킨다).
        if ( conditions.isActive() == false && link._queuedBytes == 0 )
        {
            ++_stats._sentCount;
            return _pInner->send( to, pData, size );
        }
        if ( nextRandom() < conditions._lossRate )
        {
            ++_stats._droppedCount;
            return true; // 손실은 보내는 쪽이 모른다
        }
        const bool  bDuplicate = nextRandom() < conditions._duplicateRate;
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
            Duration delay = conditions._latency + conditions._jitter.scaledBy( static_cast<float64>( nextRandom() * 2.0f - 1.0f ) );
            if ( nextRandom() < conditions._reorderRate )
            {
                delay += conditions._reorderDelay;
                ++_stats._reorderedCount;
            }
            MonotonicNanoseconds departTime = _time;
            if ( conditions._bandwidthBytesPerSecond > 0 )
            {
                // 회선이 비어야 나간다 — 이 패킷이 회선을 차지하는 시간만큼 뒤 패킷이 밀린다.
                departTime      = MathUtil::max( _time, link._busyUntil );
                link._busyUntil = departTime + Duration::fromSeconds( size ) / conditions._bandwidthBytesPerSecond;
                departTime      = link._busyUntil;
            }
            Pending pending;
            pending._buffer.assign( pData, static_cast<size_t>( size ) );
            if ( conditions._corruptRate > 0.0f && nextRandom() < conditions._corruptRate )
            {
                // 한 바이트를 뒤집는다 — 받는 쪽 체크섬이 걸러야 한다. 깨짐 난수는 켰을 때만 뽑아 다른 조건의 수열을 바꾸지 않는다.
                const int32 index = MathUtil::min( size - 1, static_cast<int32>( nextRandom() * static_cast<float32>( size ) ) );
                pending._buffer.data()[index] ^= NetEmulationInternal::kCorruptMask;
                ++_stats._corruptedCount;
            }
            pending._to          = to;
            pending._deliverTime = departTime + MathUtil::max( Duration::zero(), delay );
            pending._order       = _order++;
            link._queuedBytes += static_cast<uint64>( size );
            _listPending.push_back( std::move( pending ) );
        }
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
        // 때가 된 것 가운데 가장 이른 것(같으면 도착 순서)을 넘긴다.
        size_t dueIndex = _listIncoming.size();
        for ( size_t index = 0; index < _listIncoming.size(); ++index )
        {
            const Incoming& incoming = _listIncoming[index];
            if ( incoming._deliverTime > _time )
                continue;
            const bool bEarlier = dueIndex == _listIncoming.size() || incoming._deliverTime < _listIncoming[dueIndex]._deliverTime ||
                                  ( incoming._deliverTime == _listIncoming[dueIndex]._deliverTime && incoming._order < _listIncoming[dueIndex]._order );
            if ( bEarlier )
                dueIndex = index;
        }
        if ( dueIndex == _listIncoming.size() )
            return false;
        Incoming& due = _listIncoming[dueIndex];
        outFrom       = due._from;
        outBuffer.swap( due._buffer );
        VectorUtil::removeAt( _listIncoming, dueIndex );
        return true;
    }

    void NetEmulationTransport::pullIncomingLocked()
    {
        const NetEmulationConditions& conditions = _incomingConditions;
        NetAddress                    from;
        while ( _pInner->receive( from, _receivedBytes ) )
        {
            const bool bOutage = _time < _outageUntil;
            if ( bOutage || nextRandom() < conditions._lossRate )
            {
                ++( bOutage ? _stats._outageDroppedCount : _stats._incomingDroppedCount );
                _receivedBytes.secureZero(); // 버린 데이터그램을 다음 받기까지 들고 있지 않는다
                continue;
            }
            Duration delay = conditions._latency + conditions._jitter.scaledBy( static_cast<float64>( nextRandom() * 2.0f - 1.0f ) );
            if ( nextRandom() < conditions._reorderRate )
                delay += conditions._reorderDelay;
            Incoming& incoming    = _listIncoming.emplace_back();
            incoming._buffer      = std::move( _receivedBytes );
            incoming._from        = from;
            incoming._deliverTime = _time + MathUtil::max( Duration::zero(), delay );
            incoming._order       = _order++;
            _stats._incomingDelayedCount += delay > Duration::zero() ? 1u : 0u;
        }
    }

    NetAddress NetEmulationTransport::getLocalAddress() const
    {
        return _pInner != nullptr ? _pInner->getLocalAddress() : NetAddress{};
    }

    void NetEmulationTransport::update( MonotonicNanoseconds now )
    {
        vector<Pending> listDue;
        {
            ScopedLock<mutex> lock{ _mutex };
            _time = MathUtil::max( _time, now );
            // 때가 된 것을 전할 때 · 보낸 순서로 넘긴다.
            const auto dueEnd = std::partition( _listPending.begin(), _listPending.end(), [this]( const Pending& pending ) SW_REQUIRES_LOCK( _mutex )
            { return pending._deliverTime <= _time; } );
            listDue.assign( std::make_move_iterator( _listPending.begin() ), std::make_move_iterator( dueEnd ) );
            _listPending.erase( _listPending.begin(), dueEnd );
            VectorUtil::sort( listDue, Ascending<&Pending::_deliverTime, &Pending::_order>{} );
            for ( const Pending& pending : listDue )
            {
                LinkState& link   = getOrCreateLink( pending._to );
                link._queuedBytes = link._queuedBytes >= pending._buffer.size() ? link._queuedBytes - pending._buffer.size() : 0;
                ++_stats._sentCount;
            }
        }
        if ( _pInner == nullptr )
            return;
        for ( const Pending& pending : listDue )
        {
            (void)_pInner->send( pending._to, pending._buffer.data(), static_cast<int32>( pending._buffer.size() ) ); // 안쪽 실패는 손실과 같다
        }
        _pInner->update( now );
    }

    bool NetEmulationTransport::waitForReceive( Duration timeout )
    {
        Duration wait = timeout;
        {
            ScopedLock<mutex> lock{ _mutex };
            // 엔드포인트 스레드는 자기 기한까지만 잔다 — 늦춘 패킷의 때를 넘겨 자면 흉내 낸 지연에 잠든 시간이 더해진다. 시각은 마지막 `update` 기준이다.
            for ( const Pending& pending : _listPending )
            {
                wait = MathUtil::min( wait, pending._deliverTime - _time );
            }
            for ( const Incoming& incoming : _listIncoming )
            {
                wait = MathUtil::min( wait, incoming._deliverTime - _time );
            }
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

    uint64 NetEmulationTransport::getQueuedBytes() const
    {
        ScopedLock<mutex> lock{ _mutex };
        uint64            total = 0;
        for ( const LinkState& link : _listLink )
        {
            total += link._queuedBytes;
        }
        return total;
    }

    NetEmulationTransport::LinkState& NetEmulationTransport::getOrCreateLink( const NetAddress& to )
    {
        if ( LinkState* pFound = VectorUtil::findBy<&LinkState::_to>( _listLink, to ) )
            return *pFound;
        LinkState link{};
        link._to         = to;
        link._conditions = _defaultConditions;
        _listLink.push_back( link );
        return _listLink.back();
    }

    float32 NetEmulationTransport::nextRandom()
    {
        return _random.nextFloat();
    }
} // namespace sw
