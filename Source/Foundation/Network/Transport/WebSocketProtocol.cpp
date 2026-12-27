#include "pch.h"

#include "Foundation/Network/Transport/WebSocketProtocol.h"

#include "Core/Encoding/Base64Util.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    namespace
    {
        struct WebSocketProtocolInternal
        {
            /** @brief 키에 붙이는 고정 GUID(RFC 6455 1.3). */
            static constexpr const utf8* kAcceptGUID   = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
            static constexpr size_t      kClientKeyRaw = 16; ///< 키는 16 바이트 난수의 base64 다(RFC 6455 4.1)
            static constexpr const utf8* kVersion      = "13";

            // 프레임 머리(RFC 6455 5.2): 첫 바이트 = FIN · RSV1..3 · opcode, 둘째 = 가리개 · 길이 7 비트(126 = 16 비트 길이가 뒤따른다, 127 = 64 비트).
            static constexpr uint8  kFinBit         = 0x80u;
            static constexpr uint8  kReservedBits   = 0x70u;
            static constexpr uint8  kKindBits       = 0x0Fu;
            static constexpr uint8  kControlKindBit = 0x08u;
            static constexpr uint8  kMaskedBit      = 0x80u;
            static constexpr uint8  kLengthBits     = 0x7Fu;
            static constexpr uint8  kLength16       = 126;
            static constexpr uint8  kLength64       = 127;
            static constexpr size_t kMaskSize       = 4;
            static constexpr size_t kShortHeader    = 2;

            // SHA-1(RFC 3174 6.1)의 상수.
            static constexpr size_t kSHA1Digest         = 20;
            static constexpr size_t kSHA1Block          = 64;
            static constexpr size_t kSHA1LengthBytes    = 8;
            static constexpr size_t kSHA1BlockWords     = 16;
            static constexpr size_t kSHA1Rounds         = 80;
            static constexpr size_t kSHA1RoundsPerStage = 20;
            static constexpr size_t kSHA1StateWords     = 5;
            static constexpr uint32 kSHA1H0             = 0x67452301u; // 처음 상태 H0..H4
            static constexpr uint32 kSHA1H1             = 0xEFCDAB89u;
            static constexpr uint32 kSHA1H2             = 0x98BADCFEu;
            static constexpr uint32 kSHA1H3             = 0x10325476u;
            static constexpr uint32 kSHA1H4             = 0xC3D2E1F0u;
            static constexpr uint32 kSHA1K0             = 0x5A827999u; // 단계(20 회전)마다의 상수 K
            static constexpr uint32 kSHA1K1             = 0x6ED9EBA1u;
            static constexpr uint32 kSHA1K2             = 0x8F1BBCDCu;
            static constexpr uint32 kSHA1K3             = 0xCA62C1D6u;
            static constexpr size_t kSHA1TapA           = 3; // W[t] = rotl1( W[t-3] ^ W[t-8] ^ W[t-14] ^ W[t-16] )
            static constexpr size_t kSHA1TapB           = 8;
            static constexpr size_t kSHA1TapC           = 14;
            static constexpr size_t kSHA1TapD           = 16;
            static constexpr uint32 kSHA1RotateA        = 5;
            static constexpr uint32 kSHA1RotateB        = 30;
            static constexpr uint32 kWordBits           = 32;
            static constexpr uint32 kByteBits           = 8;

            static uint32 rotateLeft( uint32 value, uint32 bits ) { return ( value << bits ) | ( value >> ( kWordBits - bits ) ); }

            /**
             * @brief SHA-1(RFC 3174)입니다. 핸드셰이크 수락 키를 만드는 데만 쓴다 — 프로토콜이 정한 값이고 보안 성질에 기대지 않는다.
             *        그래서 암호 제공자(INetSecurityProvider — GameFramework)가 아니라 Core 전송 곁에 둔다(Core 는 그 층을 모른다).
             */
            static vector<uint8> computeSHA1( const uint8* pData, size_t size )
            {
                uint32        arrState[kSHA1StateWords] = { kSHA1H0, kSHA1H1, kSHA1H2, kSHA1H3, kSHA1H4 };
                const uint32  arrStageConstant[]        = { kSHA1K0, kSHA1K1, kSHA1K2, kSHA1K3 };
                vector<uint8> message( pData, pData + size );
                message.push_back( kFinBit ); // 끝 표시 비트 1 하나(0x80 — 프레임 FIN 비트와 같은 값)
                while ( message.size() % kSHA1Block != kSHA1Block - kSHA1LengthBytes )
                {
                    message.push_back( 0 );
                }
                ByteOrderCodec::appendUint64<ByteOrder::Big>( message, static_cast<uint64>( size ) * kByteBits ); // SHA-1 길이 · 다이제스트 · 프레임 확장 길이는 모두 네트워크 바이트 순서다
                for ( size_t block = 0; block < message.size(); block += kSHA1Block )
                {
                    uint32     arrWord[kSHA1Rounds];
                    ByteReader blockReader( message.data() + block, kSHA1Block );
                    for ( size_t index = 0; index < kSHA1BlockWords; ++index )
                    {
                        arrWord[index] = blockReader.readUint32<ByteOrder::Big>();
                    }
                    for ( size_t index = kSHA1BlockWords; index < kSHA1Rounds; ++index )
                    {
                        const uint32 mixed = arrWord[index - kSHA1TapA] ^ arrWord[index - kSHA1TapB] ^ arrWord[index - kSHA1TapC] ^ arrWord[index - kSHA1TapD];
                        arrWord[index]     = rotateLeft( mixed, 1 );
                    }
                    uint32 a = arrState[0];
                    uint32 b = arrState[1];
                    uint32 c = arrState[2];
                    uint32 d = arrState[3];
                    uint32 e = arrState[4];
                    for ( size_t index = 0; index < kSHA1Rounds; ++index )
                    {
                        const size_t stage = index / kSHA1RoundsPerStage;
                        uint32       f     = b ^ c ^ d; // 단계 1 · 3(패리티)
                        if ( stage == 0 )
                            f = ( b & c ) | ( ~b & d );
                        else if ( stage == 2 )
                            f = ( b & c ) | ( b & d ) | ( c & d );
                        const uint32 temp = rotateLeft( a, kSHA1RotateA ) + f + e + arrStageConstant[stage] + arrWord[index];
                        e                 = d;
                        d                 = c;
                        c                 = rotateLeft( b, kSHA1RotateB );
                        b                 = a;
                        a                 = temp;
                    }
                    arrState[0] += a;
                    arrState[1] += b;
                    arrState[2] += c;
                    arrState[3] += d;
                    arrState[4] += e;
                }
                vector<uint8> digest;
                for ( const uint32 word : arrState )
                {
                    ByteOrderCodec::appendUint32<ByteOrder::Big>( digest, word );
                }
                SW_ASSERT( digest.size() == kSHA1Digest );
                return digest;
            }

            static constexpr size_t kMaxHostFieldSize = 261; ///< 이름 255 + `:` + 포트 5 자리
            static constexpr size_t kMaxPortDigits    = 5;

            static bool isAlphaNumeric( utf8 character )
            {
                const bool bDigit = '0' <= character && character <= '9';
                const bool bLower = 'a' <= character && character <= 'z';
                const bool bUpper = 'A' <= character && character <= 'Z';
                return bDigit || bLower || bUpper;
            }

            /** @brief @p text 의 글자가 모두 영숫자이거나 @p extraCharacters 안에 있으면 true 입니다(빈 글은 false). */
            static bool hasOnly( string_view text, string_view extraCharacters )
            {
                for ( const utf8 character : text )
                {
                    if ( isAlphaNumeric( character ) == false && extraCharacters.find( character ) == string_view::npos )
                        return false;
                }
                return text.empty() == false;
            }

            /**
             * @brief Host 값이 `uri-host [ ":" port ]` 꼴이면 true 입니다(RFC 9112 3.2 · RFC 3986 3.2.2). 꼴이 아닌 요청은 받지 않는다.
             * @details 값은 쓰지 않고(한 리슨에 한 끝점) 꼴만 본다. 출처 파서(`HTTPAddress`)는 Engine 에 있어 이 층에서 볼 수 없으므로 글자 규칙만 둔다 —
             *          대괄호 안은 IP 리터럴 글자(16 진 · `:` · `.`), 밖은 이름 글자(unreserved · sub-delims · `%`)이고 포트는 숫자 다섯 자리까지다.
             */
            static bool isHostFieldValue( string_view value )
            {
                if ( value.empty() || value.size() > kMaxHostFieldSize )
                    return false;
                string_view host = value;
                string_view port{};
                const bool  bLiteral = value.front() == '[';
                if ( bLiteral )
                {
                    const size_t closeIndex = value.find( ']' );
                    if ( closeIndex == string_view::npos )
                        return false;
                    host                   = value.substr( 1, closeIndex - 1 );
                    const string_view rest = value.substr( closeIndex + 1 );
                    if ( rest.empty() == false && rest.front() != ':' )
                        return false;
                    port = rest.empty() ? string_view{} : rest.substr( 1 );
                }
                else
                {
                    const size_t colonIndex = value.rfind( ':' );
                    const bool   bHasPort   = colonIndex != string_view::npos;
                    host                    = bHasPort ? value.substr( 0, colonIndex ) : value;
                    port                    = bHasPort ? value.substr( colonIndex + 1 ) : string_view{};
                }
                const bool bLiteralOk = host.empty() == false && host.find_first_not_of( "0123456789abcdefABCDEF:." ) == string_view::npos;
                const bool bHostOk    = bLiteral ? bLiteralOk : hasOnly( host, "-._~%!$&'()*+,;=" );
                // 포트는 비어도 된다(`port = *DIGIT`). 숫자 밖 글자와 다섯 자리를 넘는 값만 거절한다
                const bool bPortOk = port.size() <= kMaxPortDigits && port.find_first_not_of( "0123456789" ) == string_view::npos;
                return bHostOk && bPortOk;
            }

            static bool isKnownKind( uint8 kind )
            {
                switch ( static_cast<WebSocketFrameKind>( kind ) )
                {
                    case WebSocketFrameKind::Continuation:
                    case WebSocketFrameKind::Text:
                    case WebSocketFrameKind::Binary:
                    case WebSocketFrameKind::Close:
                    case WebSocketFrameKind::Ping:
                    case WebSocketFrameKind::Pong:
                        return true;
                }
                return false;
            }
        };
    } // namespace

    string WebSocketProtocol::makeAcceptKey( string_view clientKey )
    {
        string keyed{ clientKey };
        keyed += WebSocketProtocolInternal::kAcceptGUID;
        const vector<uint8> digest = WebSocketProtocolInternal::computeSHA1( reinterpret_cast<const uint8*>( keyed.data() ), keyed.size() );
        return Base64Util::encode( digest.data(), digest.size() );
    }

    bool WebSocketProtocol::parseUpgradeRequest( string_view request, string& outClientKey )
    {
        if ( StringUtil::startsWith( request, kRequestPrefix ) == false )
            return false;
        bool  bUpgrade    = false;
        bool  bConnection = false;
        bool  bVersion    = false;
        bool  bFirstLine  = true;
        bool  bHostValue  = false;
        int32 hostCount   = 0;
        outClientKey.clear();
        StringUtil::forEachLine( request,
                                 [&]( string_view line )
        {
            if ( bFirstLine )
            {
                bFirstLine = false; // 요청 줄(GET <경로> HTTP/1.1) — 경로는 보지 않는다(한 리슨에 한 끝점)
                return;
            }
            string_view name;
            string_view value;
            if ( StringUtil::trySplitKeyValue( line, name, value, ':' ) == false )
                return;
            if ( StringUtil::equals( name, "Host", TextCase::IgnoreCase ) )
            {
                ++hostCount;
                bHostValue = WebSocketProtocolInternal::isHostFieldValue( value );
                return;
            }
            if ( StringUtil::equals( name, "Upgrade", TextCase::IgnoreCase ) )
                bUpgrade = StringUtil::equals( value, "websocket", TextCase::IgnoreCase );
            else if ( StringUtil::equals( name, "Connection", TextCase::IgnoreCase ) )
                bConnection = StringUtil::contains( value, "upgrade", TextCase::IgnoreCase ); // "keep-alive, Upgrade" 처럼 목록으로 온다
            else if ( StringUtil::equals( name, "Sec-WebSocket-Version", TextCase::IgnoreCase ) )
                bVersion = value == WebSocketProtocolInternal::kVersion;
            else if ( StringUtil::equals( name, "Sec-WebSocket-Key", TextCase::IgnoreCase ) )
                outClientKey = string{ value };
        } );
        vector<uint8> keyBytes;
        const bool    bKey  = Base64Util::decode( outClientKey, keyBytes ) && keyBytes.size() == WebSocketProtocolInternal::kClientKeyRaw;
        const bool    bHost = hostCount == 1 && bHostValue;
        return bUpgrade && bConnection && bVersion && bKey && bHost;
    }

    string WebSocketProtocol::makeUpgradeResponse( string_view clientKey )
    {
        string response = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: ";
        response += makeAcceptKey( clientKey );
        response += kHeaderTerminator;
        return response;
    }

    string WebSocketProtocol::makeRejectResponse()
    {
        return "HTTP/1.1 400 Bad Request\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
    }

    void WebSocketProtocol::appendFrame( SecretBuffer& outBytes, WebSocketFrameKind kind, const uint8* pData, int32 size )
    {
        using Internal = WebSocketProtocolInternal;
        SW_ASSERT( size >= 0 );
        uint8  arrHeader[Internal::kShortHeader + sizeof( uint64 )]{};
        size_t headerSize   = Internal::kShortHeader;
        arrHeader[0]        = static_cast<uint8>( Internal::kFinBit | static_cast<uint8>( kind ) ); // 서버 프레임은 가리지 않는다(RFC 6455 5.1)
        const uint64 length = static_cast<uint64>( size );
        if ( length < Internal::kLength16 )
        {
            arrHeader[1] = static_cast<uint8>( length );
        }
        else if ( length <= MathUtil::kMaxUInt16 )
        {
            arrHeader[1] = Internal::kLength16;
            ByteOrderCodec::writeUint16<ByteOrder::Big>( arrHeader + headerSize, static_cast<uint16>( length ) );
            headerSize += sizeof( uint16 );
        }
        else
        {
            arrHeader[1] = Internal::kLength64;
            ByteOrderCodec::writeUint64<ByteOrder::Big>( arrHeader + headerSize, length );
            headerSize += sizeof( uint64 );
        }
        outBytes.append( arrHeader, headerSize );
        outBytes.append( pData, static_cast<size_t>( size ) );
    }

    WebSocketFrameDecoder::WebSocketFrameDecoder( int32 maxPayloadBytes )
        : _buffer{}
        , _maxPayloadBytes{ maxPayloadBytes }
    {
    }

    void WebSocketFrameDecoder::append( const uint8* pData, int32 size )
    {
        _buffer.append( pData, static_cast<size_t>( size ) );
    }

    FrameDecodeResult WebSocketFrameDecoder::next( WebSocketFrameView& outFrame )
    {
        using Internal         = WebSocketProtocolInternal;
        const size_t available = _buffer.getUnreadSize();
        if ( available < Internal::kShortHeader )
            return FrameDecodeResult::NeedMore;
        uint8* const pHead        = _buffer.getUnreadData();
        const bool   bFinal       = ( pHead[0] & Internal::kFinBit ) != 0;
        const uint8  kind         = pHead[0] & Internal::kKindBits;
        const bool   bMasked      = ( pHead[1] & Internal::kMaskedBit ) != 0;
        const bool   bClientFrame = bMasked && ( pHead[0] & Internal::kReservedBits ) == 0;
        if ( bClientFrame == false || Internal::isKnownKind( kind ) == false )
            return FrameDecodeResult::Malformed;
        const bool bControl = ( kind & Internal::kControlKindBit ) != 0;
        uint64     length   = pHead[1] & Internal::kLengthBits;
        size_t     header   = Internal::kShortHeader;
        if ( length == Internal::kLength16 || length == Internal::kLength64 )
        {
            const size_t extended = length == Internal::kLength16 ? sizeof( uint16 ) : sizeof( uint64 );
            if ( available < header + extended )
                return FrameDecodeResult::NeedMore;
            ByteReader extendedReader( pHead + header, extended );
            length = extended == sizeof( uint16 ) ? extendedReader.readUint16<ByteOrder::Big>() : extendedReader.readUint64<ByteOrder::Big>();
            header += extended;
        }
        const bool bFitsControlFrame = bFinal && length <= static_cast<uint64>( WebSocketProtocol::kMaxControlPayload );
        if ( bControl && bFitsControlFrame == false )
            return FrameDecodeResult::Malformed;
        if ( length > static_cast<uint64>( _maxPayloadBytes ) )
            return FrameDecodeResult::Malformed; // 몸을 받기 전에 본다 — 머리만 와도 큰 버퍼를 잡지 않는다
        if ( available < header + Internal::kMaskSize + length )
            return FrameDecodeResult::NeedMore;
        const uint8* pMask    = pHead + header;
        uint8*       pPayload = pHead + header + Internal::kMaskSize;
        for ( size_t index = 0; index < length; ++index )
        {
            pPayload[index] ^= pMask[index % Internal::kMaskSize];
        }
        outFrame._pPayload    = pPayload;
        outFrame._payloadSize = static_cast<int32>( length );
        outFrame._kind        = static_cast<WebSocketFrameKind>( kind );
        _buffer.consume( header + Internal::kMaskSize + static_cast<size_t>( length ) );
        return FrameDecodeResult::Frame;
    }
} // namespace sw
