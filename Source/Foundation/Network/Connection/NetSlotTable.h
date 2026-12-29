/**
 * @file NetSlotTable.h
 * @brief `NetEndpoint` 의 연결 슬롯 표와 주소에서 슬롯으로 가는 해시 맵입니다.
 * @details 슬롯 번호가 곧 연결 ID다. 클라이언트는 슬롯 하나(서버 연결, ID 0), 서버는 `_maxConnections` 개를 쓴다.
 *          주소 맵은 패킷마다 슬롯을 O(1)로 찾게 한다. 맵에는 지금 그 주소를 가진 슬롯만 있다(`bindAddress` 와 `unbindAddress` 가 짝을 맞춘다).
 *
 *          살아 있는 슬롯 · 빈 슬롯 목록(감사 N-8): 슬롯의 열기 · 닫기 · 놓기(`open` · `close` · `release`)는 여기서만 상태를 바꾼다.
 *          살아 있는(Connecting · Connected) 슬롯은 번호 순으로 정렬된 조밀한 목록에 다음에 볼 시각(`NetSlotTable::LiveSlot::_dueTime`)과 함께 있고,
 *          빈 슬롯은 오름차순 집합의 처음이 가장 낮은 번호다. 그래서 갱신은 정원(`_maxConnections`)이 아니라 기한이 된 연결만 보고,
 *          위조 요청마다 빈 슬롯을 선형으로 찾지 않는다. 열기 · 닫기는 목록을 밀어 O(N) 이지만 드물다.
 *
 *          연결 객체는 열 때 만든다: `NetConnection`(신뢰 창 · 순서 버퍼 — 약 75 KB)은 `open` 이 만들고 `close` 가 놓는다(받은 메시지를 남기는 닫기는 `release` 가 놓는다). 빈 슬롯은 몇십 바이트라
 *          정원이 커도 연결된 수만큼만 메모리를 쓴다. 언리얼(`UNetConnection` 을 연결마다 NewObject) · GameNetworkingSockets(연결마다 new)와 같고,
 *          ENet 처럼 `peerCount` 개를 미리 잡지 않는다. 풀은 두지 않는다 — 열기는 챌린지를 통과한 응답에만 일어나 드물다.
 *          언리얼은 연결 객체 배열(`ClientConnections`)만 돌고 빈 칸이 없다 — 슬롯 번호가 곧 연결 ID 인 이 구조에서 같은 효과를 내는 모양이다.
 *
 *          스레드: 잠금이 없다. `NetEndpoint` 의 값 멤버로 그 잠금 안에서만 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/set.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Network/Connection/NetConnection.h"
#include "Foundation/Network/Connection/NetSendThrottle.h"
#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/NetConnectionState.h"
#include "Foundation/Network/Security/NetPacketSealer.h"

namespace sw
{
    /** @brief `NetEndpoint` 의 연결 슬롯 하나입니다. 소멸시키는 번역 단위는 `INetSecurityProvider.h` 를 include 해야 합니다(`NetSlotSecurity`). */
    struct NetEndpointSlot
    {
        unique_ptr<NetSlotSecurity> _security{};     ///< 암호화 방식일 때만 있다.
        unique_ptr<NetConnection>   _connection{};   ///< 살아 있는 동안 있다(`NetSlotTable::open` 이 만들고 `close` 가 놓는다). 받은 메시지를 남긴 닫기(`closeKeepingReceived`)는 `release` 까지 든다.
        NetAddress                  _address{};      ///< `NetSlotTable::bindAddress` 로만 바꾼다(주소 맵과 주소별 살아 있는 수가 이 값을 따른다)
        NetAddress                  _probeAddress{}; ///< 확인하는 중인 새 주소(서버) — `_probeToken` 이 0 이면 없다
        uint64                      _probeToken{ 0 };
        MonotonicNanoseconds        _probeTime{}; ///< 경로 확인을 마지막으로 보낸 때
        uint64                      _clientSalt{ 0 };
        uint64                      _serverSalt{ 0 };
        uint64                      _principalID{ 0 }; ///< 서버 전용. 인증기가 지정한 주체. 닫혀도 슬롯이 빌 때까지 남는다 — 0 은 계정 없는 손님이라 남은 메시지가 손님의 것이 된다
        MonotonicNanoseconds        _lastReceiveTime{};
        MonotonicNanoseconds        _lastSendTime{ MonotonicNanoseconds::min() };     ///< min() 이면 아직 보내지 않았다
        MonotonicNanoseconds        _connectStartTime{ MonotonicNanoseconds::min() }; ///< 연결을 시작한 시각. min() 이면 첫 갱신이 정한다
        Duration                    _linger{};                                        ///< Disconnecting 인 동안 비울 시간. 첫 갱신이 기한으로 바꾼다
        MonotonicNanoseconds        _lingerDeadline{ MonotonicNanoseconds::min() };   ///< 비우기의 기한. min() 이면 아직 정하지 않았다
        float64                     _sendCredit{ 0.0 };                               ///< 대역폭 토큰(바이트). 0보다 크면 꽉 찬 패킷을 보낼 수 있다. 보낸 뒤에는 음수가 될 수 있다.
        MonotonicNanoseconds        _lastCreditTime{ MonotonicNanoseconds::min() };   ///< 토큰을 마지막으로 채운 시각. min() 이면 아직 채운 적이 없다는 뜻이며, 연결되면 가득 채운다.
        NetSendThrottle             _sendThrottle{};                                  ///< 토큰이 차는 속도(`NetEndpointDesc::_sendThrottle` 이 있을 때만 조절한다).
        NetConnectionState          _state{ NetConnectionState::Disconnected };       ///< 서버 슬롯은 Connecting 을 거치지 않는다. 응답이 맞아야 슬롯을 할당하기 때문이다.
        uint8                       _bRemoteDebugHold{ SW_FALSE };                    ///< 상대가 마지막 데이터 패킷에서 디버거 대기를 알렸다(개발 빌드만 읽는다).
        /**
         * @brief 이 슬롯의 Disconnected 사건을 게임 스레드가 아직 꺼내지 않았다 — 그때까지 다른 연결에 주지 않는다(`NetSlotTable::findFreeSlot`).
         * @details 슬롯 번호가 곧 연결 ID 라, 끊긴 A 의 번호를 같은 갱신에서 B 가 받으면 게임 스레드가 A 에게 보내려던 상태 · 스냅샷이 B 에게 갔다(감사 P0-8).
         *          게임 스레드가 끊김을 알기 전에는 그 번호가 A 다(언리얼은 UNetConnection 객체가 신원, 유니티 NGO 는 단조 증가 clientId).
         */
        uint8 _bReleasePending{ SW_FALSE };

        /** @brief 패킷을 주고받는 연결인가입니다 — 닫는 중(비우는 중)도 확인을 주고받는다. */
        bool isEstablished() const { return _state == NetConnectionState::Connected || _state == NetConnectionState::Disconnecting; }

        /** @brief 닫혔지만 받아 둔 메시지를 꺼낼 수 있게 연결 객체를 남긴 슬롯인가입니다(`NetSlotTable::closeKeepingReceived` 부터 `release` 까지). */
        bool hasClosedConnection() const { return _state == NetConnectionState::Disconnected && _bReleasePending == SW_TRUE && _connection != nullptr; }

        /** @brief 연결 값입니다. 두 솔트를 섞은 값으로, 같은 주소의 옛 연결이나 위조 패킷을 걸러 냅니다. */
        uint64 getConnectionToken() const { return _clientSalt ^ _serverSalt; }
    };

    /**
     * @class NetSlotTable
     * @brief 연결 슬롯과 주소 맵을 함께 쥡니다. 슬롯을 비우거나 다시 채우는 일은 맵과 짝을 맞춰 여기서만 합니다.
     */
    class SW_API NetSlotTable
    {
    public:
        /** @brief 살아 있는(Connecting · Connected) 슬롯 하나와 갱신이 그 슬롯을 다시 볼 시각입니다. */
        struct LiveSlot
        {
            MonotonicNanoseconds _dueTime{}; ///< 이 시각이 되면 `NetEndpoint::updateSlots` 가 본다. min() 이면 다음 갱신에서 바로 본다(`markDue`).
            int32                _slotIndex{ 0 };
        };

        NetSlotTable();
        ~NetSlotTable();

        NetSlotTable( const NetSlotTable& )            = delete;
        NetSlotTable& operator=( const NetSlotTable& ) = delete;

        /** @brief 모든 슬롯을 버리고 비어 있는(Disconnected) 슬롯 @p slotCount 개로 다시 채웁니다. 주소 맵 · 살아 있는 목록도 비우고 모두 빈 슬롯이 됩니다. */
        void reset( int32 slotCount );

        /** @brief 빈 슬롯 @p slotIndex 를 @p state(Connecting · Connected)로 열어 살아 있는 목록에 넣고 새 연결 객체를 만듭니다. 다음 갱신에서 바로 봅니다. 빈 슬롯이 아니면 단언입니다. */
        void open( int32 slotIndex, NetConnectionState state );
        /**
         * @brief 살아 있는 슬롯을 닫습니다(Disconnected, 살아 있는 목록에서 빼고 연결 객체를 놓는다 — 받은 메시지 · 신뢰 창도 함께 버린다).
         * @param bHoldUntilReleased 참이면 게임 스레드가 끊김 사건을 꺼낼 때까지(`release`) 빈 슬롯으로 돌리지 않는다(`NetEndpointSlot::_bReleasePending`).
         */
        void close( int32 slotIndex, bool bHoldUntilReleased );
        /**
         * @brief `close( slotIndex, true )` 처럼 닫고 붙잡되 연결 객체를 남깁니다 — 받아 둔 메시지를 게임 스레드가 끊김 사건을 꺼낼 때(`release`)까지 꺼낼 수 있다.
         * @details 상대가 신뢰 메시지를 보내고 끊으면 그 메시지와 끊김 알림이 게임 스레드의 두 꺼내기 사이에 함께 닿는다. 닫으며 받은 줄을 버리면 확인 응답까지 한
         *          메시지가 게임에 닿지 않는다(보낸 쪽은 전달된 것으로 안다). GameNetworkingSockets 도 상대가 닫은 연결의 읽지 않은 메시지를 연결을 놓을 때까지 준다.
         */
        void closeKeepingReceived( int32 slotIndex );
        /** @brief 닫힌 뒤 붙잡아 둔 슬롯을 빈 슬롯으로 돌리고, 남겨 둔 연결 객체(받은 메시지)가 있으면 놓습니다. 붙잡지 않았거나 이미 놓았으면 아무것도 하지 않습니다. */
        void release( int32 slotIndex );
        /** @brief 이 슬롯을 다음 갱신에서 보게 합니다(받은 패킷 · 넣은 메시지가 보낼 것을 만들었다). 살아 있지 않으면 아무것도 하지 않습니다. */
        void markDue( int32 slotIndex );
        /** @brief 살아 있는 슬롯 모두를 다음 갱신에서 보게 합니다(시계를 민 뒤처럼 기한이 모두 바뀌었을 때). */
        void markAllDue();
        /** @brief 살아 있는 슬롯 @p slotIndex 를 다시 볼 시각을 정합니다. 살아 있지 않으면 단언입니다. */
        void setDueTime( int32 slotIndex, MonotonicNanoseconds dueTime );
        /** @brief 살아 있는 슬롯 가운데 가장 이른 기한입니다. 살아 있는 슬롯이 없으면 `max()` 입니다(`NetEndpoint` 가 다음 갱신 시각을 정한다). */
        MonotonicNanoseconds getNextDueTime() const;
        /** @brief 기한(@p now 이하)이 된 살아 있는 슬롯 번호를 @p outListSlot 에 비운 뒤 번호 순으로 담습니다. */
        void collectDueSlots( MonotonicNanoseconds now, vector<int32>& outListSlot ) const;
        /** @brief 살아 있는 슬롯 목록(번호 순)입니다. 받은 메시지 꺼내기 · 보내기처럼 연결된 것만 도는 쪽이 씁니다. */
        const vector<LiveSlot>& getLiveSlots() const { return _listLiveSlot; }

        int32                  getCount() const { return static_cast<int32>( _listSlot.size() ); }
        bool                   isValid( int32 slotIndex ) const;
        NetEndpointSlot&       get( int32 slotIndex ) { return _listSlot[static_cast<size_t>( slotIndex )]; }
        const NetEndpointSlot& get( int32 slotIndex ) const { return _listSlot[static_cast<size_t>( slotIndex )]; }
        /** @brief 연결된(Connected) 슬롯이면 그 슬롯, 아니면 nullptr 입니다. 범위 밖 번호도 nullptr 입니다. */
        NetEndpointSlot*       findConnected( int32 slotIndex );
        const NetEndpointSlot* findConnected( int32 slotIndex ) const;
        NetEndpointSlot*       begin() { return _listSlot.data(); }
        NetEndpointSlot*       end() { return _listSlot.data() + _listSlot.size(); }
        const NetEndpointSlot* begin() const { return _listSlot.data(); }
        const NetEndpointSlot* end() const { return _listSlot.data() + _listSlot.size(); }

        /** @brief 이 주소에 묶인 슬롯 번호입니다. 없으면 비어 있습니다. */
        [[nodiscard]] optional<int32> findByAddress( const NetAddress& address ) const;
        /** @brief 데이터 패킷에 실린 연결 값(아래 32 비트)의 슬롯 번호입니다(`bindToken` 한 것만). 없으면 비어 있습니다. */
        [[nodiscard]] optional<int32> findByToken( uint32 connectionToken ) const;
        /**
         * @brief 슬롯의 연결 값을 맵에 넣습니다(두 솔트가 정해진 뒤). 닫으면 저절로 빠집니다.
         * @return 같은 값(아래 32 비트)이 이미 다른 슬롯에 묶여 있으면 false 이고 맵을 바꾸지 않습니다. 부르는 쪽은 그 연결을 열지 않는다(주소가 바뀐 패킷이 옛 슬롯으로 간다).
         */
        [[nodiscard]] bool bindToken( int32 slotIndex );
        /** @brief 슬롯의 주소를 정하고 주소 맵에 묶습니다. */
        void bindAddress( int32 slotIndex, const NetAddress& address );
        /** @brief 슬롯의 주소를 주소 맵에서 풉니다. 같은 주소가 다른 슬롯에 묶여 있으면 그대로 둡니다. */
        void unbindAddress( int32 slotIndex );
        /** @brief 가장 낮은 빈(Disconnected, 끊김 사건을 게임 스레드가 꺼낸) 슬롯 번호입니다. 없으면(가득 참) 비어 있습니다. O(1) 입니다. */
        [[nodiscard]] optional<int32> findFreeSlot() const;
        int32                         countConnected() const;
        /**
         * @brief @p remote 와 상한 키(`NetAddress::makeLimitKey` — 포트를 빼고 IPv6 는 /64)가 같은 살아 있는 슬롯 수입니다. O(1) 입니다.
         * @details 챌린지를 통과한 응답마다 부르고 상한에 걸린 거절은 챌린지를 쓰지 않아, 응답 하나를 되풀이하는 상대가 패킷마다 살아 있는 슬롯 전체를 세게 했다.
         *          그래서 열기 · 닫기 · 주소 바꾸기가 주소별 수를 맞춘다(`StreamConnectionTable::_mapRemoteCount` 와 같다).
         */
        int32 countLiveFromRemote( const NetAddress& remote ) const;
        /** @brief 빈 슬롯이 아닌 슬롯 수입니다 — 살아 있는 것과, 닫혔지만 게임 스레드가 끊김 사건을 꺼내지 않아 붙잡아 둔 것(`countReleasePending`). */
        int32 countOccupied() const { return getCount() - static_cast<int32>( _uniqueFreeSlot.size() ); }
        /** @brief 닫혔지만 게임 스레드가 끊김 사건을 꺼내지 않아 붙잡아 둔 슬롯 수입니다(`NetEndpointSlot::_bReleasePending`). 곧 빈 슬롯이 된다. */
        int32 countReleasePending() const { return countOccupied() - static_cast<int32>( _listLiveSlot.size() ); }
        /** @brief 연결된 슬롯 번호를 @p outListConnection 에 비운 뒤 담습니다. */
        void collectConnected( vector<int32>& outListConnection ) const;

    private:
        /** @brief 살아 있는 목록에서 @p slotIndex 의 자리입니다(정렬돼 있어 이분 탐색). 없으면 비어 있습니다. */
        [[nodiscard]] optional<size_t> findLive( int32 slotIndex ) const;
        /** @brief 닫힌 슬롯을 빈 슬롯으로 돌립니다. 연결 객체와 주체를 놓아 다음 연결이 물려받지 않게 합니다. */
        void addFreeSlot( int32 slotIndex );
        /** @brief `close` · `closeKeepingReceived` 의 몸입니다. @p bKeepConnection 이면 연결 객체를 놓지 않습니다(붙잡는 닫기에서만). */
        void closeLive( int32 slotIndex, bool bHoldUntilReleased, bool bKeepConnection );
        /** @brief 살아 있던 슬롯의 주소 @p address 를 주소별 수에서 하나 뺍니다. 0 이 되면 칸을 지웁니다. */
        void removeLiveRemoteCount( const NetAddress& address );

    private:
        vector<NetEndpointSlot>          _listSlot;
        vector<LiveSlot>                 _listLiveSlot;         ///< 살아 있는 슬롯, 번호 오름차순 — 순서를 번호 순으로 두어 사건 · 메시지를 꺼내는 순서가 예전 전 슬롯 훑기와 같다.
        set<int32>                       _uniqueFreeSlot;       ///< 빈 슬롯, 번호 오름차순 — 처음이 가장 낮은 번호다.
        unordered_map<uint32, int32>     _mapSlotByToken;       ///< 연결 값 → 슬롯 — 주소가 바뀐 연결을 찾는다(QUIC 의 연결 ID 자리)
        unordered_map<NetAddress, int32> _mapSlotByAddress;     ///< 연결이 많아도 패킷마다 선형 탐색하지 않게 한다. 키는 주소 전체다 — 줄인 키는 IPv6 두 상대를 한 슬롯에 묶는다
        unordered_map<uint64, int32>     _mapLiveCountByRemote; ///< 상한 키(`NetAddress::makeLimitKey`) → 살아 있는 슬롯 수. 0 인 칸은 두지 않는다
    };
} // namespace sw
