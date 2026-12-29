#include "pch.h"

#include "Engine/Network/HTTP/HTTP2Connection.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/Network/HTTP/HTTP1MessageHead.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        /** @brief HTTP/2 오류 코드입니다(RFC 9113 7절). */
        struct HTTP2ErrorCode
        {
            static constexpr uint32 kNoError          = 0;
            static constexpr uint32 kProtocolError    = 1;
            static constexpr uint32 kFlowControlError = 3;
            static constexpr uint32 kFrameSizeError   = 6;
            static constexpr uint32 kCancel           = 8;
            static constexpr uint32 kCompressionError = 9;
        };

        struct HTTP2ConnectionInternal
        {
            static constexpr uint32 kWindowMask               = 0x7FFFFFFFu; ///< WINDOW_UPDATE 증가량의 예약 비트를 뺀 마스크
            static constexpr size_t kPaddingLengthSize        = 1;
            static constexpr size_t kPrioritySize             = 5;
            static constexpr size_t kRstStreamBodySize        = 4;
            static constexpr int32  kStatusInformationalBegin = 100; ///< 1xx 는 최종 응답이 아니다
            static constexpr int32  kStatusInformationalEnd   = 200;

            /** @brief HTTP/2 가 연결 단위 머리라 요청에 실을 수 없는 이름입니다(소문자). */
            static bool isConnectionSpecificHeader( string_view lowerName )
            {
                return lowerName == "host" || lowerName == "connection" || lowerName == "content-length" || lowerName == "transfer-encoding" || lowerName == "keep-alive" ||
                       lowerName == "upgrade" || lowerName == "proxy-connection";
            }

            /** @brief `:method` · `:scheme` · `:authority` · `:path` 다음에 소문자 머리, 본문이 있으면 `content-length` 를 놓습니다. */
            static vector<HTTPHeader> makeRequestHeaders( const HTTPClientRequest& request, const HTTPAddress& url )
            {
                vector<HTTPHeader> listHeader;
                listHeader.push_back( HTTPHeader{ ":method", HTTPClientRequest::toString( request._method ) } );
                listHeader.push_back( HTTPHeader{ ":scheme", "https" } );
                listHeader.push_back( HTTPHeader{ ":authority", url.makeAuthority() } );
                listHeader.push_back( HTTPHeader{ ":path", url._target } );
                for ( const HTTPHeader& header : request._listHeader )
                {
                    string name = StringUtil::toLower( header._name.c_str() );
                    if ( isConnectionSpecificHeader( name ) )
                        continue;
                    listHeader.push_back( HTTPHeader{ std::move( name ), header._value } );
                }
                if ( request._bodyBytes.empty() == false || request._method == HTTPMethod::Post )
                    listHeader.push_back( HTTPHeader{ "content-length", to_string( static_cast<uint64>( request._bodyBytes.size() ) ) } );
                return listHeader;
            }
        };
    } // namespace

    HTTP2Connection::HTTP2Connection( const HTTP2ConnectionDesc& settings )
        : _decoder{ HPACKDecoder::kDefaultTableSize, settings._maxHeaderListBytes }
        , _settings{ settings }
        , _mapStream{}
        , _listQueued{}
        , _responseBuffer{}
        , _inBytes{}
        , _listHeaderBlock{}
        , _headerStreamID{ 0 }
        , _connectionSendWindow{ kDefaultWindowSize }
        , _peerInitialWindow{ kDefaultWindowSize }
        , _peerMaxFrameSize{ HTTP2FrameHeader::kDefaultMaxFrameSize }
        , _peerMaxConcurrentStreams{ kUnlimitedStreams }
        , _nextStreamID{ 1 }
        , _continuationStreamID{ 0 }
        , _controlWindowStart{}
        , _controlReplyCount{ 0 }
        , _bHeaderEndStream{ SW_FALSE }
        , _bStarted{ SW_FALSE }
        , _bGoAway{ SW_FALSE }
        , _bFailed{ SW_FALSE }
    {
    }

    bool HTTP2Connection::isUsable() const
    {
        return _bStarted == SW_TRUE && _bGoAway == SW_FALSE && _bFailed == SW_FALSE && _nextStreamID <= HTTP2FrameHeader::kMaxStreamID;
    }

    bool HTTP2Connection::encodeRequest( const HTTPClientRequest& request, const HTTPAddress& url, HTTP2EncodedRequest& outRequest )
    {
        outRequest._listHeaderBlock.secureZero();
        outRequest._bodyBytes.assign( request._bodyBytes.data(), request._bodyBytes.size() );
        // 이름을 소문자로 바꾸느라 만든 머리 사본은 `HTTPHeader` 가 사라질 때 지운다
        return HPACKEncoder::encode( HTTP2ConnectionInternal::makeRequestHeaders( request, url ), outRequest._listHeaderBlock );
    }

    void HTTP2Connection::start( SecretBuffer& outBytes )
    {
        if ( _bStarted == SW_TRUE )
            return;
        _bStarted = SW_TRUE;
        outBytes.append( HTTP2FrameHeader::kConnectionPreface );
        vector<HTTP2FrameHeader::Setting> listSetting;
        listSetting.push_back( HTTP2FrameHeader::Setting{ HTTP2FrameHeader::kSettingsEnablePush, 0 } ); // 푸시를 받지 않는다
        listSetting.push_back( HTTP2FrameHeader::Setting{ HTTP2FrameHeader::kSettingsMaxHeaderListSize, _settings._maxHeaderListBytes } );
        (void)HTTP2FrameHeader::writeSettings( listSetting, false, outBytes ); // 항목이 둘이라 범위 안이다
    }

    void HTTP2Connection::submit( uint64 requestID, HTTP2EncodedRequest&& request, SecretBuffer& outBytes )
    {
        if ( isUsable() == false )
        {
            pushFailure( requestID, _bGoAway == SW_TRUE ? "server is going away" : "HTTP/2 connection is not usable" );
            return;
        }
        if ( request._listHeaderBlock.size() > _peerMaxFrameSize )
        {
            pushFailure( requestID, "request headers exceed the HTTP/2 frame size" );
            return;
        }
        Queued queued;
        queued._requestID = requestID;
        queued._request   = std::move( request );
        _listQueued.push_back( std::move( queued ) );
        promoteQueued( outBytes );
    }

    void HTTP2Connection::promoteQueued( SecretBuffer& outBytes )
    {
        while ( _listQueued.empty() == false && _mapStream.size() < _peerMaxConcurrentStreams )
        {
            Queued queued = std::move( _listQueued.front() );
            _listQueued.pop_front();
            if ( isUsable() == false )
            {
                pushFailure( queued._requestID, "HTTP/2 connection is not usable" );
                continue;
            }
            openStream( std::move( queued ), outBytes );
        }
        flushData( outBytes );
    }

    void HTTP2Connection::openStream( Queued&& queued, SecretBuffer& outBytes )
    {
        const uint32 streamID = _nextStreamID;
        const bool   bNoBody  = queued._request._bodyBytes.empty();
        if ( HTTP2FrameHeader::writeHeaders( streamID, queued._request._listHeaderBlock, bNoBody, _peerMaxFrameSize, outBytes ) == false )
        {
            pushFailure( queued._requestID, "request headers exceed the HTTP/2 frame size" );
            return;
        }
        _nextStreamID += 2;
        Stream& stream        = _mapStream[streamID];
        stream._requestID     = queued._requestID;
        stream._sendBytes     = std::move( queued._request._bodyBytes );
        stream._sendWindow    = _peerInitialWindow;
        stream._bRequestEnded = bNoBody ? SW_TRUE : SW_FALSE;
    }

    void HTTP2Connection::flushData( SecretBuffer& outBytes )
    {
        for ( auto& [streamID, stream] : _mapStream )
        {
            while ( stream._bRequestEnded == SW_FALSE )
            {
                const size_t remaining = stream._sendBytes.size() - stream._sendOffset;
                const int64  allowed   = MathUtil::min( MathUtil::min( static_cast<int64>( remaining ), stream._sendWindow ), MathUtil::min( _connectionSendWindow, static_cast<int64>( _peerMaxFrameSize ) ) );
                if ( allowed <= 0 )
                    break; // 창이 찰 때까지 기다린다(WINDOW_UPDATE)
                const bool bLast = static_cast<size_t>( allowed ) == remaining;
                if ( HTTP2FrameHeader::writeData( streamID, stream._sendBytes.data() + stream._sendOffset, static_cast<size_t>( allowed ), bLast, _peerMaxFrameSize, outBytes ) == false )
                    break; // 범위는 위에서 맞췄다 — 닿지 않는다
                stream._sendOffset += static_cast<size_t>( allowed );
                stream._sendWindow -= allowed;
                _connectionSendWindow -= allowed;
                if ( bLast )
                {
                    stream._bRequestEnded = SW_TRUE;
                    stream._sendBytes.secureZero();
                }
            }
        }
    }

    expected<void> HTTP2Connection::feed( const uint8* pData, size_t size, MonotonicMilliseconds now, SecretBuffer& outBytes )
    {
        if ( _bFailed == SW_TRUE )
            return unexpected( Error{ Error::Type::InvalidArgument, "HTTP/2 connection already failed" } );
        _inBytes.append( pData, size );
        size_t offset = 0;
        for ( ;; )
        {
            HTTP2FrameHeader header;
            if ( HTTP2FrameHeader::readHeader( _inBytes.data() + offset, _inBytes.size() - offset, header ) == false )
                break;
            if ( header._length > HTTP2FrameHeader::kDefaultMaxFrameSize )
                return failConnection( "frame is larger than the advertised maximum" ); // 우리는 MAX_FRAME_SIZE 를 올리지 않았다
            if ( _inBytes.size() - offset < HTTP2FrameHeader::kHeaderSize + header._length )
                break;
            const uint8*   pBody   = _inBytes.data() + offset + HTTP2FrameHeader::kHeaderSize;
            expected<void> handled = handleFrame( header, pBody, now, outBytes );
            if ( handled.has_value() == false )
                return handled;
            offset += HTTP2FrameHeader::kHeaderSize + header._length;
        }
        _inBytes.consumeFront( offset );
        promoteQueued( outBytes ); // 스트림이 끝나 줄 선 요청이 열릴 수 있고, 창이 늘어 본문을 더 보낼 수 있다
        return {};
    }

    expected<void> HTTP2Connection::handleFrame( const HTTP2FrameHeader& header, const uint8* pBody, MonotonicMilliseconds now, SecretBuffer& outBytes )
    {
        const bool bContinuesHeaders = header._type == static_cast<uint8>( HTTP2FrameType::Continuation ) && header._streamID == _continuationStreamID;
        if ( _continuationStreamID != 0 && bContinuesHeaders == false )
            return failConnection( "expected CONTINUATION" );
        switch ( static_cast<HTTP2FrameType>( header._type ) )
        {
            case HTTP2FrameType::Settings:
            {
                return handleSettings( header, pBody, now, outBytes );
            }
            case HTTP2FrameType::WindowUpdate:
            {
                return handleWindowUpdate( header, pBody );
            }
            case HTTP2FrameType::Headers:
            {
                return handleHeaders( header, pBody, outBytes );
            }
            case HTTP2FrameType::Continuation:
            {
                return handleContinuation( header, pBody, outBytes );
            }
            case HTTP2FrameType::Data:
            {
                return handleData( header, pBody, outBytes );
            }
            case HTTP2FrameType::Ping:
            {
                if ( header._streamID != 0 || header._length != kPingOpaqueSize )
                    return failConnection( "malformed PING" );
                if ( ( header._flags & HTTP2FrameHeader::kFlagAck ) != 0 )
                    return {};
                expected<void> counted = recordControlReply( now );
                if ( counted.has_value() == false )
                    return counted;
                uint8 arrOpaque[kPingOpaqueSize];
                for ( size_t index = 0; index < kPingOpaqueSize; ++index )
                {
                    arrOpaque[index] = pBody[index];
                }
                (void)HTTP2FrameHeader::writePing( arrOpaque, true, outBytes ); // 길이가 고정이라 범위 안이다
                return {};
            }
            case HTTP2FrameType::RstStream:
            {
                if ( header._streamID == 0 || header._length != HTTP2ConnectionInternal::kRstStreamBodySize )
                    return failConnection( "malformed RST_STREAM" );
                const uint32                            errorCode = ByteReader( pBody, sizeof( uint32 ) ).readUint32<ByteOrder::Big>();
                fixed_string<constant::buffer::kMax256> text;
                formatstring( text, "stream was reset by the server (error %#)", errorCode );
                failStream( header._streamID, text.c_str(), false, 0, outBytes );
                return {};
            }
            case HTTP2FrameType::GoAway:
            {
                HTTP2GoAway goAway;
                if ( HTTP2FrameHeader::readGoAway( pBody, header._length, goAway ) == false )
                    return failConnection( "malformed GOAWAY" );
                handleGoAway( goAway );
                return {};
            }
            case HTTP2FrameType::PushPromise:
            {
                return failConnection( "server push was not enabled" );
            }
            case HTTP2FrameType::Priority:
            {
                return {}; // 우선순위는 쓰지 않는다
            }
        }
        return {}; // 모르는 종류는 무시한다(RFC 9113 4.1)
    }

    expected<void> HTTP2Connection::recordControlReply( MonotonicMilliseconds now )
    {
        // 답을 끌어내는 프레임은 상대가 공짜로 보내고 쓰기 비용은 우리가 치른다(nghttp2 · Go net/http2 도 답 프레임 수를 묶는다). 우리는 1 초 창으로 센다.
        if ( now - _controlWindowStart >= Duration::fromSeconds( 1 ) )
        {
            _controlWindowStart = now;
            _controlReplyCount  = 0;
        }
        ++_controlReplyCount;
        if ( _controlReplyCount > _settings._maxControlRepliesPerSecond )
            return failConnection( "too many PING or SETTINGS frames" );
        return {};
    }

    expected<void> HTTP2Connection::handleSettings( const HTTP2FrameHeader& header, const uint8* pBody, MonotonicMilliseconds now, SecretBuffer& outBytes )
    {
        if ( header._streamID != 0 )
            return failConnection( "SETTINGS on a stream" );
        if ( ( header._flags & HTTP2FrameHeader::kFlagAck ) != 0 )
            return header._length == 0 ? expected<void>{} : failConnection( "SETTINGS acknowledgement has a body" );
        expected<void> counted = recordControlReply( now );
        if ( counted.has_value() == false )
            return counted;
        vector<HTTP2FrameHeader::Setting> listSetting;
        if ( HTTP2FrameHeader::readSettings( pBody, header._length, listSetting ) == false )
            return failConnection( "malformed SETTINGS" );
        for ( const HTTP2FrameHeader::Setting& setting : listSetting )
        {
            if ( setting._id == HTTP2FrameHeader::kSettingsInitialWindowSize )
            {
                if ( setting._value > HTTP2ConnectionInternal::kWindowMask )
                    return failConnection( "initial window size is out of range" );
                const int64 delta  = static_cast<int64>( setting._value ) - _peerInitialWindow;
                _peerInitialWindow = setting._value;
                for ( [[maybe_unused]] auto& [streamID, stream] : _mapStream )
                {
                    stream._sendWindow += delta;
                    if ( stream._sendWindow > kMaxWindowSize )
                        return failConnection( "stream window overflowed" );
                }
            }
            else if ( setting._id == HTTP2FrameHeader::kSettingsMaxFrameSize )
            {
                if ( setting._value < kMinMaxFrameSize || setting._value > kMaxMaxFrameSize )
                    return failConnection( "max frame size is out of range" );
                _peerMaxFrameSize = setting._value;
            }
            else if ( setting._id == HTTP2FrameHeader::kSettingsMaxConcurrentStreams )
            {
                _peerMaxConcurrentStreams = setting._value;
            }
            // HEADER_TABLE_SIZE 는 부호기가 동적 표를 쓰지 않아 상관없고, ENABLE_PUSH 와 모르는 항목은 무시한다
        }
        (void)HTTP2FrameHeader::writeSettings( {}, true, outBytes ); // 확인
        return {};
    }

    expected<void> HTTP2Connection::handleWindowUpdate( const HTTP2FrameHeader& header, const uint8* pBody )
    {
        if ( header._length != sizeof( uint32 ) )
            return failConnection( "malformed WINDOW_UPDATE" );
        const uint32 increment = ByteReader( pBody, sizeof( uint32 ) ).readUint32<ByteOrder::Big>() & HTTP2ConnectionInternal::kWindowMask;
        if ( increment == 0 )
            return failConnection( "WINDOW_UPDATE with a zero increment" );
        if ( header._streamID == 0 )
        {
            _connectionSendWindow += increment;
            return _connectionSendWindow <= kMaxWindowSize ? expected<void>{} : failConnection( "connection window overflowed" );
        }
        const auto streamIt = _mapStream.find( header._streamID );
        if ( streamIt == _mapStream.end() )
            return {}; // 끝난 스트림
        streamIt->second._sendWindow += increment;
        if ( streamIt->second._sendWindow > kMaxWindowSize )
            return failConnection( "stream window overflowed" );
        return {};
    }

    expected<void> HTTP2Connection::handleHeaders( const HTTP2FrameHeader& header, const uint8* pBody, SecretBuffer& outBytes )
    {
        using Internal              = HTTP2ConnectionInternal;
        const bool bNotClientStream = header._streamID == 0 || ( header._streamID & 1u ) == 0; // 요청 스트림은 홀수다
        if ( bNotClientStream || header._streamID >= _nextStreamID )
            return failConnection( "HEADERS on an invalid stream" );
        size_t offset  = 0;
        size_t padding = 0;
        if ( ( header._flags & HTTP2FrameHeader::kFlagPadded ) != 0 )
        {
            if ( header._length < Internal::kPaddingLengthSize )
                return failConnection( "malformed HEADERS padding" );
            padding = pBody[0];
            offset += Internal::kPaddingLengthSize;
        }
        if ( ( header._flags & HTTP2FrameHeader::kFlagPriority ) != 0 )
            offset += Internal::kPrioritySize;
        if ( header._length < offset + padding )
            return failConnection( "malformed HEADERS" );
        _listHeaderBlock.assign( pBody + offset, header._length - padding - offset );
        _headerStreamID   = header._streamID;
        _bHeaderEndStream = ( header._flags & HTTP2FrameHeader::kFlagEndStream ) != 0 ? SW_TRUE : SW_FALSE;
        if ( static_cast<int32>( _listHeaderBlock.size() ) > _settings._maxHeaderBlockBytes )
            return failConnection( "header block is too large" );
        if ( ( header._flags & HTTP2FrameHeader::kFlagEndHeaders ) != 0 )
            return finishHeaderBlock( outBytes );
        _continuationStreamID = header._streamID;
        return {};
    }

    expected<void> HTTP2Connection::handleContinuation( const HTTP2FrameHeader& header, const uint8* pBody, SecretBuffer& outBytes )
    {
        if ( _continuationStreamID == 0 )
            return failConnection( "CONTINUATION without HEADERS" );
        // 빈 CONTINUATION 은 블록을 키우지 않아 바이트 상한에 걸리지 않는다. 끝이 아닌 빈 조각을 거절해 조각 수도 `_maxHeaderBlockBytes` 로 묶는다(CVE-2024-27316 꼴).
        if ( header._length == 0 && ( header._flags & HTTP2FrameHeader::kFlagEndHeaders ) == 0 )
            return failConnection( "empty CONTINUATION" );
        _listHeaderBlock.append( pBody, header._length );
        if ( static_cast<int32>( _listHeaderBlock.size() ) > _settings._maxHeaderBlockBytes )
            return failConnection( "header block is too large" );
        if ( ( header._flags & HTTP2FrameHeader::kFlagEndHeaders ) == 0 )
            return {};
        _continuationStreamID = 0;
        return finishHeaderBlock( outBytes );
    }

    expected<void> HTTP2Connection::finishHeaderBlock( SecretBuffer& outBytes )
    {
        vector<HTTPHeader>   listHeader;
        const expected<void> decoded = _decoder.decode( _listHeaderBlock.data(), _listHeaderBlock.size(), listHeader ); // 동적 표가 바뀐다 — 스트림을 알든 모르든 읽어야 한다
        _listHeaderBlock.secureZero();
        if ( decoded.has_value() == false )
            return failConnection( decoded.error() );
        const auto streamIt = _mapStream.find( _headerStreamID );
        if ( streamIt == _mapStream.end() )
            return {}; // 끝난 스트림
        Stream& stream = streamIt->second;
        if ( stream._bHeadDone == SW_TRUE )
        {
            // 트레일러 — 읽어서 표 상태만 맞추고 버린다
            if ( _bHeaderEndStream == SW_TRUE )
                completeStream( _headerStreamID, outBytes );
            return {};
        }
        bool   bStatusValid = false;
        int32  statusCount  = 0;
        int32  status       = 0;
        size_t regularCount = 0; // 일반 머리를 앞으로 모은다(둘째 목록을 만들지 않는다)
        for ( HTTPHeader& entry : listHeader )
        {
            if ( entry._name == ":status" )
            {
                ++statusCount;
                bStatusValid = HTTP1MessageHead::parseStatusCode( entry._value, status );
            }
            else if ( entry._name.empty() == false && entry._name[0] != ':' )
            {
                if ( &listHeader[regularCount] != &entry )
                    listHeader[regularCount] = std::move( entry );
                ++regularCount;
            }
        }
        listHeader.resize( regularCount );
        // 세 자리 100 ~ 599 만 받는다(RFC 9113 8.3.2) — "0" 이면 응답이 전송 실패(`HTTPClientResponse::getType`)로 읽히고, 음수 · 큰 수는 갈래를 속인다
        if ( statusCount != 1 || bStatusValid == false )
        {
            failStream( _headerStreamID, "response :status is missing, repeated or not a three-digit code", true, HTTP2ErrorCode::kProtocolError, outBytes );
            return {};
        }
        if ( HTTP2ConnectionInternal::kStatusInformationalBegin <= status && status < HTTP2ConnectionInternal::kStatusInformationalEnd )
            return {}; // 1xx — 최종 응답이 아니다
        stream._statusCode = status;
        stream._listHeader = std::move( listHeader );
        stream._bHeadDone  = SW_TRUE;
        if ( _bHeaderEndStream == SW_TRUE )
            completeStream( _headerStreamID, outBytes );
        return {};
    }

    expected<void> HTTP2Connection::handleData( const HTTP2FrameHeader& header, const uint8* pBody, SecretBuffer& outBytes )
    {
        using Internal = HTTP2ConnectionInternal;
        if ( header._streamID == 0 )
            return failConnection( "DATA on the connection" );
        size_t offset  = 0;
        size_t padding = 0;
        if ( ( header._flags & HTTP2FrameHeader::kFlagPadded ) != 0 )
        {
            if ( header._length < Internal::kPaddingLengthSize )
                return failConnection( "malformed DATA padding" );
            padding = pBody[0];
            offset  = Internal::kPaddingLengthSize;
        }
        if ( header._length < offset + padding )
            return failConnection( "malformed DATA" );
        const size_t dataSize = header._length - offset - padding;
        if ( header._length > 0 )
            (void)HTTP2FrameHeader::writeWindowUpdate( 0, header._length, outBytes ); // 채움을 포함한 길이가 창을 쓴다 — 바로 돌려준다
        const auto streamIt = _mapStream.find( header._streamID );
        if ( streamIt == _mapStream.end() )
            return {}; // 끝난 스트림 — 연결 창만 돌려주었다
        Stream& stream = streamIt->second;
        if ( stream._bHeadDone == SW_FALSE )
        {
            failStream( header._streamID, "DATA before the response headers", true, HTTP2ErrorCode::kProtocolError, outBytes );
            return {};
        }
        if ( stream._responseBytes.size() + dataSize > static_cast<size_t>( _settings._maxResponseBodyBytes ) )
        {
            failStream( header._streamID, "response body is too large", true, HTTP2ErrorCode::kCancel, outBytes );
            return {};
        }
        stream._responseBytes.append( pBody + offset, dataSize );
        if ( ( header._flags & HTTP2FrameHeader::kFlagEndStream ) != 0 )
            completeStream( header._streamID, outBytes );
        else if ( header._length > 0 )
            (void)HTTP2FrameHeader::writeWindowUpdate( header._streamID, header._length, outBytes ); // 길이가 0 보다 크고 프레임 상한 이하라 범위 안이다
        return {};
    }

    void HTTP2Connection::handleGoAway( const HTTP2GoAway& goAway )
    {
        _bGoAway = SW_TRUE;
        vector<uint32> listRefused;
        for ( [[maybe_unused]] const auto& [streamID, stream] : _mapStream )
        {
            if ( streamID > goAway._lastStreamID )
                listRefused.push_back( streamID );
        }
        SecretBuffer listUnused; // 상대가 이 스트림을 처리하지 않았다 — 취소를 알릴 필요가 없다
        for ( const uint32 streamID : listRefused )
        {
            failStream( streamID, "server is going away", false, 0, listUnused );
        }
        for ( const Queued& queued : _listQueued )
        {
            pushFailure( queued._requestID, "server is going away" );
        }
        _listQueued.clear();
    }

    void HTTP2Connection::completeStream( uint32 streamID, SecretBuffer& outBytes )
    {
        const auto streamIt = _mapStream.find( streamID );
        if ( streamIt == _mapStream.end() )
            return;
        Stream& stream = streamIt->second;
        _responseBuffer.push( HTTPClientResponse{} );
        HTTPClientResponse& response = _responseBuffer.getLast();
        response._requestID          = stream._requestID;
        response.setStatusCode( stream._statusCode );
        response._listHeader = std::move( stream._listHeader );
        response._bodyBytes  = std::move( stream._responseBytes );
        if ( stream._bRequestEnded == SW_FALSE )
            (void)HTTP2FrameHeader::writeRstStream( streamID, HTTP2ErrorCode::kNoError, outBytes ); // 응답이 먼저 끝났다 — 남은 본문은 보내지 않는다(RFC 9113 8.1)
        _mapStream.erase( streamIt );
    }

    void HTTP2Connection::failStream( uint32 streamID, const utf8* pFailure, bool bResetPeer, uint32 errorCode, SecretBuffer& outBytes )
    {
        const auto streamIt = _mapStream.find( streamID );
        if ( streamIt == _mapStream.end() )
            return;
        pushFailure( streamIt->second._requestID, pFailure );
        if ( bResetPeer )
            (void)HTTP2FrameHeader::writeRstStream( streamID, errorCode, outBytes ); // 스트림 번호가 0 이 아니라 범위 안이다
        _mapStream.erase( streamIt );
    }

    void HTTP2Connection::pushFailure( uint64 requestID, const utf8* pFailure )
    {
        _responseBuffer.push( HTTPClientResponse::makeTransportFailed( requestID, pFailure ) );
    }

    expected<void> HTTP2Connection::failConnection( const utf8* pReason )
    {
        return failConnection( Error{ Error::Type::InvalidArgument, pReason } );
    }

    expected<void> HTTP2Connection::failConnection( const Error& error )
    {
        failAll( error.messageText() );
        return unexpected( error );
    }

    void HTTP2Connection::cancel( uint64 requestID, const utf8* pFailure, SecretBuffer& outBytes )
    {
        for ( const auto& [streamID, stream] : _mapStream )
        {
            if ( stream._requestID != requestID )
                continue;
            failStream( streamID, pFailure, true, HTTP2ErrorCode::kCancel, outBytes );
            return; // 지운 뒤라 순회를 바로 끝낸다
        }
        if ( VectorUtil::removeSingleBy<&Queued::_requestID>( _listQueued, requestID ) != 0 )
            pushFailure( requestID, pFailure );
    }

    void HTTP2Connection::failAll( const utf8* pFailure )
    {
        _bFailed = SW_TRUE;
        for ( const auto& [streamID, stream] : _mapStream )
        {
            pushFailure( stream._requestID, pFailure );
        }
        _mapStream.clear();
        for ( const Queued& queued : _listQueued )
        {
            pushFailure( queued._requestID, pFailure );
        }
        _listQueued.clear();
    }

    int32 HTTP2Connection::takeResponses( vector<HTTPClientResponse>& outListResponse )
    {
        return static_cast<int32>( _responseBuffer.takeAll( outListResponse ) );
    }
} // namespace sw
