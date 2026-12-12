#include "pch.h"

#include "Foundation/Network/Transport/ProxyProtocolAcceptTransport.h"

#include "Core/Concurrency/ScopedLock.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"

namespace sw
{
    namespace
    {
        struct ProxyProtocolInternal
        {
            static constexpr string_view kSignature{ "\r\n\r\n\0\r\nQUIT\n", ProxyHeader::kSignatureSize }; ///< 명세 2.2 의 12 B 서명(CR LF CR LF NUL CR LF "QUIT" LF)
            static constexpr uint8       kVersion2         = 0x20;                                          ///< 판/명령 바이트의 위 4 비트
            static constexpr uint8       kCommandLocal     = 0x00;
            static constexpr uint8       kCommandProxy     = 0x01;
            static constexpr uint8       kFamilyStreamIpv4 = 0x11; ///< AF_INET · STREAM
            static constexpr uint8       kHighNibbleMask   = 0xF0;
            static constexpr uint8       kLowNibbleMask    = 0x0F;
            static constexpr int32       kVersionOffset    = 12;
            static constexpr int32       kFamilyOffset     = 13;
            static constexpr int32       kLengthOffset     = 14;
            static constexpr int32       kSourcePortStart  = 8; ///< 주소 안에서 출처 포트의 자리
        };
    } // namespace
} // namespace sw

namespace sw
{
    ProxyHeaderResult ProxyHeader::parse( const uint8* pData, int32 size, ProxyHeader& outHeader )
    {
        using Internal = ProxyProtocolInternal;
        outHeader      = ProxyHeader{};
        if ( pData == nullptr || size < 0 )
            return ProxyHeaderResult::Invalid;
        // 서명은 받은 만큼만 먼저 본다 — 머리가 아닌 스트림을 끝까지 기다리지 않고 바로 거절한다
        const int32 signatureSeen = MathUtil::min<int32>( size, kSignatureSize );
        for ( int32 index = 0; index < signatureSeen; ++index )
        {
            if ( pData[index] != static_cast<uint8>( Internal::kSignature[static_cast<size_t>( index )] ) )
                return ProxyHeaderResult::Invalid;
        }
        if ( size < kFixedSize )
            return ProxyHeaderResult::NeedMore;
        const uint8 versionCommand = pData[Internal::kVersionOffset];
        const uint8 command        = versionCommand & Internal::kLowNibbleMask;
        const bool  bKnownCommand  = command == Internal::kCommandLocal || command == Internal::kCommandProxy;
        if ( ( versionCommand & Internal::kHighNibbleMask ) != Internal::kVersion2 || bKnownCommand == false )
            return ProxyHeaderResult::Invalid;
        const int32 addressSize = static_cast<int32>( ByteReader( pData + Internal::kLengthOffset, sizeof( uint16 ) ).readUint16<ByteOrder::Big>() );
        const int32 headerSize  = kFixedSize + addressSize;
        if ( headerSize > kMaxHeaderSize )
            return ProxyHeaderResult::Invalid; // 거짓 길이 — 받기 버퍼를 묶지 못하게 바로 닫는다
        const uint8 family      = pData[Internal::kFamilyOffset];
        const bool  bIpv4Stream = family == Internal::kFamilyStreamIpv4 && addressSize >= kIpv4AddressSize;
        if ( command == Internal::kCommandProxy && bIpv4Stream == false )
            return ProxyHeaderResult::Invalid; // IPv6 · UDP · UNIX 는 받지 않는다. 주소보다 짧은 길이는 주소 밖을 읽게 한다
        if ( size < headerSize )
            return ProxyHeaderResult::NeedMore;
        outHeader._headerSize = headerSize;
        if ( command == Internal::kCommandLocal )
        {
            outHeader._bLocal = SW_TRUE; // 프록시 자신의 연결이다(건강 검사) — 주소 블록은 무시한다(명세 2.2)
            return ProxyHeaderResult::Parsed;
        }
        ByteReader addressReader( pData + kFixedSize, sizeof( uint32 ) );
        ByteReader portReader( pData + kFixedSize + Internal::kSourcePortStart, sizeof( uint16 ) );
        outHeader._source = NetAddress::makeIpv4( addressReader.readUint32<ByteOrder::Big>(), portReader.readUint16<ByteOrder::Big>() );
        if ( outHeader._source.getIpv4() == 0 || outHeader._source._port == 0 )
            return ProxyHeaderResult::Invalid; // 쓸 수 없는 출처다
        return ProxyHeaderResult::Parsed;
    }

    void ProxyHeader::appendIpv4( vector<uint8>& outBytes, const NetAddress& source, const NetAddress& destination )
    {
        using Internal = ProxyProtocolInternal;
        outBytes.insert( outBytes.end(), Internal::kSignature.begin(), Internal::kSignature.end() );
        outBytes.push_back( static_cast<uint8>( Internal::kVersion2 | Internal::kCommandProxy ) );
        outBytes.push_back( Internal::kFamilyStreamIpv4 );
        ByteOrderCodec::appendUint16<ByteOrder::Big>( outBytes, static_cast<uint16>( kIpv4AddressSize ) );
        ByteOrderCodec::appendUint32<ByteOrder::Big>( outBytes, source.getIpv4() );
        ByteOrderCodec::appendUint32<ByteOrder::Big>( outBytes, destination.getIpv4() );
        ByteOrderCodec::appendUint16<ByteOrder::Big>( outBytes, source._port );
        ByteOrderCodec::appendUint16<ByteOrder::Big>( outBytes, destination._port );
    }
} // namespace sw

namespace sw
{
    ProxyProtocolAcceptTransport::ProxyProtocolAcceptTransport( unique_ptr<IStreamTransport> pInner, vector<uint32> listTrustedProxy )
        : StreamTransportDecorator{ std::move( pInner ) }
        , _innerHandler{ *this }
        , _pHandler{ nullptr }
        , _listTrustedProxy{ std::move( listTrustedProxy ) }
        , _mutex{}
        , _mapConnection{}
    {
    }

    ProxyProtocolAcceptTransport::~ProxyProtocolAcceptTransport()
    {
        if ( _pInner != nullptr )
            _pInner->shutdown(); // 안쪽이 닫힘 콜백을 이 객체로 부르므로 멤버가 사라지기 전에 내린다
    }

    bool ProxyProtocolAcceptTransport::initialize( IStreamHandler* pHandler, const StreamTransportDesc& settings )
    {
        if ( _pInner == nullptr || pHandler == nullptr )
            return false;
        _pHandler                         = pHandler;
        StreamTransportDesc innerSettings = settings;
        innerSettings._bBehindProxy       = SW_TRUE; // 안쪽은 프록시 주소만 본다 — 주소당 상한은 머리를 푼 뒤 `setRemoteAddress` 로 센다
        return _pInner->initialize( &_innerHandler, innerSettings );
    }

    expected<vector<uint32>> ProxyProtocolAcceptTransport::parseTrustedProxies( const vector<string>& listText )
    {
        vector<uint32> listTrustedProxy;
        for ( const string& text : listText )
        {
            NetAddress proxy;
            if ( NetAddress::parse( text, 0, proxy ) == false || proxy.isIpv6() )
                return unexpected( Error{ ErrorKind::InvalidArgument, "the trusted proxy list has an entry that is not an IPv4 address", text } );
            listTrustedProxy.push_back( proxy.getIpv4() );
        }
        return listTrustedProxy;
    }

    bool ProxyProtocolAcceptTransport::isTrustedProxy( const NetAddress& address ) const
    {
        for ( const uint32 trusted : _listTrustedProxy )
        {
            if ( address.isIpv6() == false && trusted == address.getIpv4() ) // 신뢰 목록은 IPv4 다(PROXY v2 해석기가 TCP over IPv4 만 받는다)
                return true;
        }
        return false;
    }

    shared_ptr<ProxyProtocolAcceptTransport::Connection> ProxyProtocolAcceptTransport::findConnection( StreamConnectionHandle handle ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        const auto        found = _mapConnection.find( handle.packed() );
        return found != _mapConnection.end() ? found->second : nullptr;
    }

    NetAddress ProxyProtocolAcceptTransport::getRemoteAddress( StreamConnectionHandle handle ) const
    {
        const shared_ptr<Connection> connection = findConnection( handle );
        if ( connection == nullptr )
            return _pInner->getRemoteAddress( handle ); // 내가 건 연결
        return connection->_bOpened == SW_TRUE ? connection->_client : NetAddress{};
    }

    void ProxyProtocolAcceptTransport::handleOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin )
    {
        if ( origin != StreamOpenOrigin::Accepted )
        {
            _pHandler->onStreamOpened( handle, remote, origin ); // 내가 건 연결은 머리가 없다
            return;
        }
        shared_ptr<Connection> connection = make_shared<Connection>();
        connection->_proxy                = remote;
        if ( isTrustedProxy( remote ) == false )
        {
            connection->_bRejected = SW_TRUE; // 프록시를 건너뛴 연결이다 — 위로 알리지 않고 닫는다
            SW_LOG_WARNING_ONCE_ID( "ProxyProtocolAcceptTransport.UntrustedSource", "Stream from %# is not a trusted proxy - closed", remote.toMaskedString() );
        }
        {
            ScopedLock<mutex> lock{ _mutex };
            _mapConnection[handle.packed()] = connection;
        }
        if ( connection->_bRejected == SW_TRUE )
            _pInner->close( handle, StreamCloseMode::Abort );
    }

    void ProxyProtocolAcceptTransport::handleReceived( StreamConnectionHandle handle, const uint8* pData, int32 size )
    {
        const shared_ptr<Connection> connection = findConnection( handle );
        if ( connection == nullptr )
        {
            _pHandler->onStreamReceived( handle, pData, size );
            return;
        }
        if ( connection->_bRejected == SW_TRUE )
            return;
        if ( connection->_bOpened == SW_TRUE )
        {
            _pHandler->onStreamReceived( handle, pData, size );
            return;
        }
        // 머리를 모은다 — 상한을 넘게 모으지 않는다(해석기가 거짓 길이를 거절한다)
        connection->_header.append( pData, static_cast<size_t>( size ) );
        ProxyHeader             header;
        const ProxyHeaderResult parsed = ProxyHeader::parse( connection->_header.data(), static_cast<int32>( connection->_header.size() ), header );
        if ( parsed == ProxyHeaderResult::NeedMore )
            return;
        if ( parsed == ProxyHeaderResult::Invalid )
        {
            connection->_bRejected = SW_TRUE;
            SW_LOG_WARNING_ONCE_ID( "ProxyProtocolAcceptTransport.InvalidHeader", "Trusted proxy %# sent an invalid PROXY v2 header - closed", connection->_proxy.toMaskedString() );
            _pInner->close( handle, StreamCloseMode::Abort );
            return;
        }
        connection->_client = header._bLocal == SW_TRUE ? connection->_proxy : header._source;
        if ( _pInner->setRemoteAddress( handle, connection->_client ) == false )
        {
            connection->_bRejected = SW_TRUE; // 원래 주소가 주소당 상한을 넘었다 — 위로 알리지 않고 닫는다
            SW_LOG_WARNING_ONCE_ID( "ProxyProtocolAcceptTransport.RemoteLimit", "Stream from %# (via proxy %#) is over the per-address connection limit - closed", connection->_client.toMaskedString(),
                                    connection->_proxy.toMaskedString() );
            _pInner->close( handle, StreamCloseMode::Abort );
            return;
        }
        connection->_bOpened = SW_TRUE;
        _pHandler->onStreamOpened( handle, connection->_client, StreamOpenOrigin::Accepted );
        const int32 restSize = static_cast<int32>( connection->_header.size() ) - header._headerSize;
        if ( restSize > 0 )
            _pHandler->onStreamReceived( handle, connection->_header.data() + header._headerSize, restSize );
        connection->_header = SecretBuffer{}; // 지운 뒤 블록을 놓는다(열린 연결은 더 모으지 않는다)
    }

    void ProxyProtocolAcceptTransport::handleClosed( StreamConnectionHandle handle, StreamCloseReason reason )
    {
        shared_ptr<Connection> connection;
        {
            ScopedLock<mutex> lock{ _mutex };
            const auto        found = _mapConnection.find( handle.packed() );
            if ( found != _mapConnection.end() )
            {
                connection = found->second;
                _mapConnection.erase( found );
            }
        }
        if ( connection != nullptr && connection->_bOpened == SW_FALSE )
            return; // 위로 열지 않은 연결의 닫힘은 알리지 않는다
        _pHandler->onStreamClosed( handle, reason );
    }
} // namespace sw
