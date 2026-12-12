/**
 * @file ServerRecord.h
 * @brief 서버 등록 기록입니다. 서버 하나의 설명(id, 종류, 지역, 주소, 빌드 버전, 정원)과 상태(하트비트, 부하, 열림 상태), 캐시 키와 와이어 형식을 둡니다.
 * @details 캐시 키 `sd/srv/<서버 16 진 16>` 은 기록을 가리키며 시한이 있어 하트비트가 멈추면 사라진다.
 *          `sd/idx/<종류>` 는 정렬 집합이다(멤버는 서버 16 진, 점수는 하트비트 초).
 *          종류와 지역은 `[0-9a-z_-]` 16 바이트 이하다("game", "chat", "match", "kr", "eu-west"). 주소는 클라이언트가 접속하는 호스트 이름이나 IP 문자열이다.
 *          기록 첫 바이트는 형식 버전(2 — 게임 포트 수가 생겼다)이고, 다른 버전은 읽지 않는다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/GameFrameworkExports.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class CacheValue;
    struct CacheReply;
    template <typename TShape>
    class ServiceKey;
} // namespace sw

namespace sw
{
    class BitReader;
    class BitWriter;

    /** @brief 서버의 열림 상태입니다. 배정은 Open 만 받는다(점검 허용 계정은 Maintenance 도). 서버 목록 응답에 실린다. */
    ENUM()
    enum class ServerState : uint8
    {
        Starting    ENUMERATOR( DisplayName = "starting" ) = 0, ///< 기동 중이라 아직 받지 않는다
        Open        ENUMERATOR( DisplayName = "open" ),
        Draining    ENUMERATOR( DisplayName = "draining" ),    ///< 새 손님은 받지 않고 있는 손님은 둔다(종료 전)
        Maintenance ENUMERATOR( DisplayName = "maintenance" ), ///< 점검 중이라 허용 계정만 받는다
        Count
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 서버 하나의 설명(띄울 때 정해진다)입니다.
     * @details 게임 포트는 `_port` 부터 `_portCount` 개다(포트 샤딩 — `ServerConfig::_gamePortShardCount`, 한 포트를 나누면 1). 배정은 `pickPort` 로 계정마다 한 포트를 고른다.
     */
    REFLECT()
    struct ServerDescriptor
    {
        REFLECT_BODY();
        /** @brief 게임 포트 수의 상한입니다. `ServerConfig::_gamePortShardCount` 의 상한과 같습니다. */
        static constexpr int32 kMaxPortCount = 64;

        PROPERTY( MaxCount = 16 )
        string _kind{}; ///< `ServerRecord::kMaxNameSize`
        PROPERTY( MaxCount = 16 )
        string _region{};
        PROPERTY( MaxCount = 128 )
        string _address{}; ///< `ServerRecord::kMaxAddressSize`
        PROPERTY()
        uint64 _serverID{ 0 };
        PROPERTY()
        uint32 _buildVersion{ 0 };
        PROPERTY()
        int32 _capacity{ 0 };
        PROPERTY()
        uint16 _port{ 0 };
        PROPERTY( Min = 1, Max = ServerDescriptor::kMaxPortCount )
        uint8 _portCount{ 1 }; ///< 기록을 읽을 때 범위 밖은 거절한다 — 배정이 없는 포트를 알리게 된다

        /**
         * @brief @p accountID 가 붙을 게임 포트입니다. 계정마다 늘 같은 샤드라 다시 배정받아도 같은 포트이고, 계정이 고르게 퍼진다(나머지 연산).
         * @details 포트 수 0 은 만들 수 없는 값이다 — 기록을 짓고 읽을 때 거절하고(`PROPERTY( Min = 1 )`), 서버는 설정의 1 이상을 싣는다.
         */
        uint16 pickPort( uint64 accountID ) const { return pickShardPort( _port, _portCount, accountID ); }
        /** @brief 첫 포트 @p firstPort 부터 @p portCount 개인 서버에서 @p accountID 의 포트입니다. 배정(디렉터리 · 매칭 · 백필)이 모두 이 규칙 하나를 쓴다. */
        static uint16 pickShardPort( uint16 firstPort, uint8 portCount, uint64 accountID )
        {
            SW_ASSERT( isValidPortRange( firstPort, portCount ) );
            return static_cast<uint16>( firstPort + accountID % portCount );
        }
        /**
         * @brief 첫 포트 @p firstPort 부터 @p portCount 개가 1..`kMaxPortCount` 개이고 포트 범위 안에서 끝나는지입니다.
         * @details 등록(`ServerRegistration::initialize`)과 읽는 쪽(`ServerRecord::decode` · 백필 요청)이 이 규칙 하나를 본다. 칸마다의 `PROPERTY( Min, Max )` 는
         *          둘의 합을 보지 못한다. 끝이 65535 를 넘으면 `pickShardPort` 가 낮은 포트로 감겨 다른 서비스의 포트를 알린다.
         */
        static constexpr bool isValidPortRange( uint16 firstPort, int32 portCount )
        {
            return 1 <= portCount && portCount <= kMaxPortCount && static_cast<int32>( firstPort ) + portCount - 1 <= constant::network::kMaxPort;
        }
    };
} // namespace sw

namespace sw
{
    /** @brief 서버 하나의 상태입니다. */
    REFLECT()
    struct ServerStatus
    {
        REFLECT_BODY();
        PROPERTY()
        ServerDescriptor _descriptor{};
        PROPERTY( Name = "_heartbeatMs" )
        UnixMilliseconds _heartbeat{}; ///< 마지막으로 기록을 쓴 시각
        PROPERTY()
        int32 _load{ 0 }; ///< 지금 손님 수(정원과 같은 단위 — 게임 포트를 연 서버는 게임 접속 수)
        PROPERTY()
        ServerState _state{ ServerState::Starting };
    };
} // namespace sw

namespace sw
{
    /**
     * @struct ServerRecord
     * @brief 키 · 형식입니다.
     */
    struct SW_GAME_API ServerRecord
    {
        static constexpr int32 kMaxNameSize    = 16;
        static constexpr int32 kMaxAddressSize = 128;

        /** @brief 서버 기록 키 `sd/srv/<서버 16진>` 입니다. */
        struct RecordKeyShape
        {
            static constexpr const utf8* kLayout = "sd/srv/%x";
        };
        /**
         * @brief 서버 하나의 좌석 예약 셈(`sd/seat/<id>`, 정수, 고정 창 TTL)의 키입니다. 배정하는 서버들이 나눠 쓴다(감사 O-18).
         * @details 배정이 더하고(`ServerDirectoryReader::pickServer`) 게임 서버가 받은 사람을 부하로 알리면서 뺀다(`ServerRegistration::confirmSeats`). 확정되지 않은 예약은 창이 끝나면 사라진다 —
         *          Agones `GameServerAllocation` 이 Ready 서버를 Allocated 로 잡아 두고, 게임 서버가 받지 않으면 풀리는 것과 같은 자리다.
         */
        struct SeatKeyShape
        {
            static constexpr const utf8* kLayout = "sd/seat/%x";
        };
        /** @brief 종류별 서버 색인(정렬 집합) 키 `sd/idx/<종류>` 입니다. */
        struct IndexKeyShape
        {
            static constexpr const utf8* kLayout = "sd/idx/%s";
        };
        using RecordKey = ServiceKey<RecordKeyShape>;
        using SeatKey   = ServiceKey<SeatKeyShape>;
        using IndexKey  = ServiceKey<IndexKeyShape>;

        static string             makeMember( uint64 serverID );
        [[nodiscard]] static bool parseMember( string_view member, uint64& outServerID );
        /** @brief 종류 · 지역 이름 규칙(`[0-9a-z_-]`, 1..16 바이트)을 지키는가입니다. */
        static bool isValidName( string_view name );

        /** @brief 서버 기록의 휘발 값입니다(`CacheRecordTable<ServerStatus>`). 선언 범위 밖이면 오류 로그를 남기고 false 입니다. */
        [[nodiscard]] static bool makeValue( const ServerStatus& status, CacheValue& outValue );
        /** @brief 서버 기록을 읽습니다. 없거나 다른 판 · 깨진 값 · 누구도 가질 수 없는 상태 · 포트 범위를 넘는 포트(`ServerDescriptor::isValidPortRange`)면 false 입니다. */
        [[nodiscard]] static bool decode( const CacheReply& reply, ServerStatus& outStatus );
    };
} // namespace sw
