/**
 * @file NetAddress.h
 * @brief IPv4 · IPv6 주소와 포트, 일괄 보내기의 데이터그램 보기, 밖 저장소 연결의 전송 보안 판정을 정의합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Hash/Hash.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 주소군입니다. 값은 저장 · 와이어에 쓰지 않는다(소켓 주소군과의 대응은 `NativeSocketAddress` 한 곳). */
    ENUM()
    enum class NetAddressFamily : uint8
    {
        Ipv4 = 0,
        Ipv6,
    };

    /**
     * @struct NetAddress
     * @brief IPv4 · IPv6 주소와 포트입니다(감사 N-14 — 주소군 + 16 바이트, 언리얼 `FInternetAddr` · 유니티 `NetworkEndpoint` 의 자리). 루프백 네트워크(테스트나 한 프로세스 안의 서버)의
     *        엔드포인트도 같은 타입으로 나타냅니다(`127.0.0.1` 에 포트만 다릅니다).
     * @details 바이트는 네트워크 순서다. IPv4 는 앞 4 바이트만 쓰고 나머지는 0 이다 — 같음 · 해시가 16 바이트 전체를 보므로 IPv4 를 만드는 길은 `make` 하나다.
     *          IPv4 사상 IPv6(`::ffff:a.b.c.d`)는 소켓 경계(`NativeSocketAddress::fromNative`)에서 IPv4 로 바꾼다 — 같은 상대가 두 주소로 보이지 않는다.
     */
    REFLECT( DevReflect )
    struct SW_API NetAddress
    {
        REFLECT_BODY( DevReflect );
        /** @brief `host[:port]` 글을 가른 결과입니다(`NetAddress::splitHostPort`). 보기는 원래 글을 가리킵니다. */
        struct HostPortText
        {
            string_view _host{};                ///< 대괄호를 벗긴 호스트
            string_view _port{};                ///< 쌍점 뒤 글(검사 전 — 비어 있을 수 있다)
            bool        _bHasPort{ false };     ///< 쌍점으로 포트를 적었다
            bool        _bIpv6Literal{ false }; ///< `[IPv6]` 꼴이었다
        };

        static constexpr int32 kByteCount          = 16;
        static constexpr int32 kIpv4ByteCount      = 4;
        static constexpr int32 kMappedMarkerOffset = 10; ///< IPv4 사상 주소(RFC 4291 2.5.5.2)의 `ffff` 두 바이트 자리 — 앞은 모두 0 이다
        static constexpr int32 kMappedIpv4Offset   = 12; ///< IPv4 사상 주소에서 IPv4 네 바이트가 시작하는 자리
        static constexpr uint8 kMappedMarkerByte   = 0xFFu;
        static constexpr uint8 kUniqueLocalPrefix  = 0xFCu; ///< 고유 지역 주소 `fc00::/7` 의 첫 바이트
        static constexpr uint8 kUniqueLocalMask    = 0xFEu; ///< /7 — 첫 바이트의 위 7 비트
        static constexpr uint8 kLoopbackOctet      = 127;   ///< IPv4 루프백 `127.0.0.1` 의 첫 옥텟

        uint8            _arrByte[kByteCount]{}; ///< 네트워크 바이트 순서(127.0.0.1 은 7F 00 00 01, 나머지 0)
        uint16           _port{ 0 };
        NetAddressFamily _family{ NetAddressFamily::Ipv4 };

        static constexpr NetAddress make( uint8 a, uint8 b, uint8 c, uint8 d, uint16 port )
        {
            NetAddress address{};
            address._arrByte[0] = a;
            address._arrByte[1] = b;
            address._arrByte[2] = c;
            address._arrByte[3] = d;
            address._port       = port;
            return address;
        }
        /** @brief 호스트 바이트 순서의 IPv4 값(`getIpv4` 와 같은 꼴 — 첫 옥텟이 최상위 바이트)으로 주소를 만듭니다. */
        static constexpr NetAddress makeIpv4( uint32 hostOrderIpv4, uint16 port )
        {
            return make( static_cast<uint8>( hostOrderIpv4 >> 24 ), static_cast<uint8>( hostOrderIpv4 >> 16 ), static_cast<uint8>( hostOrderIpv4 >> 8 ),
                         static_cast<uint8>( hostOrderIpv4 ), port );
        }
        /** @brief IPv6 주소를 만듭니다. @p arrByte 는 네트워크 바이트 순서입니다. */
        static constexpr NetAddress makeIpv6( const uint8 ( &arrByte )[kByteCount], uint16 port )
        {
            NetAddress address{};
            for ( int32 index = 0; index < kByteCount; ++index )
            {
                address._arrByte[index] = arrByte[index];
            }
            address._port   = port;
            address._family = NetAddressFamily::Ipv6;
            return address;
        }
        static constexpr NetAddress makeLoopback( uint16 port ) { return make( kLoopbackOctet, 0, 0, 1, port ); }
        /** @brief IPv6 루프백(`::1`)입니다. */
        static constexpr NetAddress makeIpv6Loopback( uint16 port )
        {
            NetAddress address               = makeIpv6AnyInterface( port );
            address._arrByte[kByteCount - 1] = 1;
            return address;
        }
        /** @brief 모든 인터페이스(0.0.0.0)에 바인드할 주소입니다. 리슨과 바인드에만 씁니다. */
        static constexpr NetAddress makeAnyInterface( uint16 port ) { return make( 0, 0, 0, 0, port ); }
        /** @brief IPv6 의 모든 인터페이스(`::`)입니다. 이중 스택으로 묶어 IPv4 상대도 받는다(`PlatformSocketUtil::openUDPSocket`). */
        static constexpr NetAddress makeIpv6AnyInterface( uint16 port )
        {
            NetAddress address{};
            address._port   = port;
            address._family = NetAddressFamily::Ipv6;
            return address;
        }
        /**
         * @brief "1.2.3.4:5678" · "[2001:db8::1]:5678" · "2001:db8::1"(대괄호 없으면 포트 없음) 형식을 읽습니다. 포트가 없으면 @p defaultPort 를 씁니다.
         * @details IPv6 는 RFC 4291 의 16 진 묶음과 `::` 하나만 읽는다 — 끝에 점 넷 IPv4 를 붙인 꼴과 영역 번호(`%eth0`)는 false 다.
         */
        [[nodiscard]] static bool parse( string_view text, uint16 defaultPort, NetAddress& outAddress );
        /**
         * @brief `host[:port]` 글을 호스트와 포트 글로 가릅니다. `[IPv6]` · `[IPv6]:포트` 는 대괄호를 벗기고, 대괄호 없이 쌍점이 둘 이상이면 포트 없는 IPv6 로 봅니다(`parse` 와 같은 꼴).
         * @details 값은 검사하지 않는다 — 주소 읽기(`parse`) · URL 권한부(`HTTPAddress::parseAuthority`) · 캐시 엔드포인트가 같은 가르기를 쓰고 각자 규칙으로 본다.
         * @return 닫는 대괄호가 없거나 대괄호 뒤가 `:포트` 가 아니면 false 입니다.
         */
        [[nodiscard]] static bool splitHostPort( string_view text, HostPortText& outParts );

        /** @brief "1.2.3.4:5678" · "[2001:db8::1]:5678"(RFC 5952 — 소문자, 가장 긴 0 묶음을 `::` 로)입니다. */
        string toString() const;
        /**
         * @brief 로그에 남길 가린 주소입니다 — IPv4 는 마지막 옥텟을 `x` 로 가리고(`203.0.113.x`), IPv6 는 앞 48 비트만 남긴다(`2001:db8:85a3::x`). 포트는 뺀다.
         *        클라이언트 주소는 개인 정보라 운영 로그에는 이것만 남긴다.
         * @details /24 · /48 로 줄이면 망 · 지역은 남고 사람은 가려진다(GA4 의 IP 익명화와 같은 폭). 연결을 가르는 일은 연결 ID 가 한다.
         */
        string toMaskedString() const;
        /**
         * @brief 주소마다 거는 제한(동시 연결 · 요청 도배)의 단위 키입니다. 포트는 빼고 IP 만 본다(포트를 바꿔 새 연결로 우회하지 못하게). IPv6 는 앞 64 비트(/64)다.
         * @details 가입자 하나가 /64 를 통째로 받으므로 주소 하나로 세면 주소를 바꿔 가며 우회한다(Cloudflare · Nginx 의 IPv6 제한 단위). IPv4 키는 2^32 + 1 아래이고
         *          IPv6 키는 맨 위 비트를 켜 두 군이 겹치지 않는다. 0 은 나오지 않는다.
         */
        uint64         makeLimitKey() const;
        bool           isValid() const { return _port != 0; }
        constexpr bool isIpv6() const { return _family == NetAddressFamily::Ipv6; }
        /** @brief IPv4 주소를 호스트 바이트 순서로 읽습니다(127.0.0.1 은 0x7F000001). IPv6 면 0 입니다. */
        constexpr uint32 getIpv4() const
        {
            if ( isIpv6() )
                return 0;
            return ( static_cast<uint32>( _arrByte[0] ) << 24 ) | ( static_cast<uint32>( _arrByte[1] ) << 16 ) | ( static_cast<uint32>( _arrByte[2] ) << 8 ) | _arrByte[3];
        }
        /**
         * @brief 이 기계의 루프백(IPv4 `127.0.0.0/8` · `::1`)이면 true 입니다(포트는 보지 않는다). 루프백에만 묶인 채널 · 세션이 받는 주소를 가린다.
         * @details IPv4 는 블록 전체다(RFC 1122 3.2.1.3). `127.0.0.7` 에 띄운 캐시도 이 기계 밖으로 나가지 않는다.
         */
        constexpr bool isLoopback() const { return isIpv6() ? hasSameHost( makeIpv6Loopback( 0 ) ) : ( getIpv4() & kPrivateMask8 ) == kLoopbackBlock127; }
        /** @brief 모든 인터페이스(0.0.0.0 · `::`)면 true 입니다(포트는 보지 않는다). */
        constexpr bool isAnyInterface() const { return hasSameHost( isIpv6() ? makeIpv6AnyInterface( 0 ) : makeAnyInterface( 0 ) ); }
        /** @brief IPv4 주소를 IPv4 사상 IPv6 로 바꿉니다(이중 스택 IPv6 소켓이 IPv4 상대에게 보낼 때). IPv6 면 그대로입니다. */
        constexpr NetAddress toIpv4Mapped() const
        {
            if ( isIpv6() )
                return *this;
            NetAddress mapped                        = makeIpv6AnyInterface( _port );
            mapped._arrByte[kMappedMarkerOffset]     = kMappedMarkerByte;
            mapped._arrByte[kMappedMarkerOffset + 1] = kMappedMarkerByte;
            for ( int32 index = 0; index < kIpv4ByteCount; ++index )
            {
                mapped._arrByte[kMappedIpv4Offset + index] = _arrByte[index];
            }
            return mapped;
        }
        /** @brief IPv4 사상 IPv6 를 IPv4 로 되돌립니다. 아니면 그대로입니다. */
        constexpr NetAddress toUnmapped() const
        {
            if ( isIpv4Mapped() == false )
                return *this;
            const uint8* pIpv4 = _arrByte + kMappedIpv4Offset;
            return make( pIpv4[0], pIpv4[1], pIpv4[2], pIpv4[3], _port );
        }

        /** @brief 이 기계(루프백)나 사설망 주소면 true 입니다. 인증이 약한 운영 · GM 포트가 받을 수 있는 바인드다. */
        constexpr bool isLoopbackOrPrivate() const { return isLoopback() || isPrivate(); }

        static constexpr uint32 kLoopbackBlock127 = 0x7F000000u; ///< 127.0.0.0/8
        static constexpr uint32 kPrivateBlock10   = 0x0A000000u; ///< 10.0.0.0/8
        static constexpr uint32 kPrivateBlock172  = 0xAC100000u; ///< 172.16.0.0/12
        static constexpr uint32 kPrivateBlock192  = 0xC0A80000u; ///< 192.168.0.0/16
        static constexpr uint32 kPrivateMask8     = 0xFF000000u;
        static constexpr uint32 kPrivateMask12    = 0xFFF00000u;
        static constexpr uint32 kPrivateMask16    = 0xFFFF0000u;

        /** @brief 주소군과 16 바이트가 같은지입니다(포트는 보지 않는다). */
        constexpr bool hasSameHost( const NetAddress& other ) const
        {
            if ( _family != other._family )
                return false;
            for ( int32 index = 0; index < kByteCount; ++index )
            {
                if ( _arrByte[index] != other._arrByte[index] )
                    return false;
            }
            return true;
        }
        constexpr bool operator==( const NetAddress& other ) const { return _port == other._port && hasSameHost( other ); }
        constexpr bool operator!=( const NetAddress& other ) const { return ( *this == other ) == false; }

        /** @brief 해시 맵 키로 쓸 해시입니다(주소군 · 16 바이트를 8 바이트 둘로 · 포트, `HashAlgorithm::Local`, `DefaultHash` 가 부른다). 같음이 전체를 보므로 겹쳐도 다른 주소를 같은 키로 보지 않는다. */
        size_t computeHash() const noexcept
        {
            static_assert( kByteCount == 2 * sizeof( uint64 ) );
            uint64 arrWord[2]{};
            Memory::copy( arrWord, _arrByte, kByteCount );
            return static_cast<size_t>( Hash::compute<HashAlgorithm::Local>( _family, arrWord[0], arrWord[1], _port ) );
        }

    private:
        /** @brief IPv4 사상 IPv6(`::ffff:a.b.c.d`)면 true 입니다. */
        constexpr bool isIpv4Mapped() const
        {
            if ( isIpv6() == false )
                return false;
            for ( int32 index = 0; index < kMappedMarkerOffset; ++index )
            {
                if ( _arrByte[index] != 0 )
                    return false;
            }
            return _arrByte[kMappedMarkerOffset] == kMappedMarkerByte && _arrByte[kMappedMarkerOffset + 1] == kMappedMarkerByte;
        }

        /**
         * @brief 사설 주소면 true 입니다 — IPv4 는 RFC 1918(10/8 · 172.16/12 · 192.168/16), IPv6 는 고유 지역 주소(RFC 4193 `fc00::/7`).
         *        모든 인터페이스(0.0.0.0 · `::`)는 사설이 아니다 — 공용 인터페이스도 포함한다.
         * @details 인증 없는 운영 포트처럼 "이 기계 · 사설망에만 연다" 를 형식으로 가르는 자리가 쓴다(`OpsHTTPEndpoint`).
         */
        FUNCTION( TestCallable )
        constexpr bool isPrivate() const
        {
            if ( isIpv6() )
                return ( _arrByte[0] & kUniqueLocalMask ) == kUniqueLocalPrefix;
            const uint32 ipv4 = getIpv4();
            return ( ipv4 & kPrivateMask8 ) == kPrivateBlock10 || ( ipv4 & kPrivateMask12 ) == kPrivateBlock172 || ( ipv4 & kPrivateMask16 ) == kPrivateBlock192;
        }
    };

    /** @brief 일괄 보내기에 넘기는 데이터그램 하나의 보기입니다. 바이트는 부른 쪽이 호출이 끝날 때까지 살려 둡니다(사본 없음). */
    struct NetDatagramView
    {
        NetAddress   _to{};
        int32        _size{ 0 };
        const uint8* _pData{ nullptr };
    };

    /** @brief 연결의 보호 수준입니다. 인증서만 보고 이름을 보지 않는 TLS(libpq `verify-ca` · `require`)는 `Plaintext` 로 친다. 가로채는 쪽이 제 인증서를 내밀 수 있다. */
    ENUM()
    enum class TransportProtection : uint8
    {
        Plaintext = 0,
        VerifiedTLS, ///< 신뢰 체인과 서버 이름(또는 고정한 인증서)을 확인한다
    };

    /**
     * @struct TransportSecurity
     * @brief 서버가 밖 저장소(SQL · 캐시)에 붙을 때의 전송 보안 판정입니다. 이 기계 밖으로 나가는 연결은 인증서와 서버 이름을 확인하는 TLS 만 받습니다.
     * @details 드라이버마다 판정을 따로 두면 한쪽만 느슨해진다. 드라이버는 자기 설정을 `TransportProtection` 으로 바꿔 넘기고, 설정 글을 판정에 그대로 넘기는 길은 없다.
     */
    struct SW_API TransportSecurity
    {
        /**
         * @brief 호스트 글이 이 기계를 가리키면 true 입니다: `localhost`, 루프백 주소(`127.0.0.0/8` · `::1`, `NetAddress::isLoopback`), 로컬 소켓 경로(`/…`, Windows 드라이브 절대 경로 `C:\…` · `C:/…`).
         * @details 주소로 읽히는 글은 경로로 보지 않는다(`a::1` 은 드라이브 `a:` 가 아닌 IPv6). `127.0.0.1.example` 같은 이름은 루프백이 아니다.
         */
        [[nodiscard]] static bool isLocalHost( string_view host );
        /** @brief @p host 가 이 기계 밖인데 @p protection 이 `VerifiedTLS` 가 아니면 @p pMessage 를 글로 하는 오류입니다(대상은 @p host). */
        [[nodiscard]] static expected<void> validate( string_view host, TransportProtection protection, const utf8* pMessage );
    };
} // namespace sw
