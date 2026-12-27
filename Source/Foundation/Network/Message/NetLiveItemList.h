/**
 * @file NetLiveItemList.h
 * @brief 서버가 월드에 알린 살아 있는 것(시퀀스 재생 · 짝 애니메이션 세션)과 이번 갱신에 월드에 들어온 연결을 함께 들고, 끝 → 늦은 참가 → 새 것 차례를 한 곳에서 지킵니다.
 * @details 언리얼 NetDriver 는 새 연결에 액터 채널을 열어 지금 상태를 처음부터 보낸다. 시작 · 끝 메시지만 주고받는 키트는 그 몫을 이 부품으로 한다.
 *          키트마다 들어온 연결 목록과 보내는 차례를 따로 두면 한 키트에서 고친 늦은 참가 결함이 다른 키트에 가지 않는다.
 *          연결마다 기준선을 든 복제(`ReplicationServer` · `MMOReplicator`, 파괴 복제의 스냅숏 요청 줄)는 들어옴 · 나감에 그 연결의 기준선을 비우는 것이 늦은 참가라 이 목록을 쓰지 않고,
 *          연결마다 상태는 `NetConnectionTable` 에 든다.
 *          앞 월드의 메시지를 버리는 일은 라우터가 표의 세대 바이트(`NetWorldMessageTable`)로 한다. 이 부품을 쓰는 표는 월드 범위여야 한다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Foundation/Network/Message/NetMessageWriter.h"

namespace sw
{
    /** @brief 늦은 참가로 보낸 시작의 수입니다(연결 하나에 하나로 센다). */
    struct [[nodiscard]] NetLateJoinSendCount
    {
        uint32 _sentCount{ 0 };
        uint32 _rejectedCount{ 0 }; ///< 연결이 거절했다(신뢰 창이 찼거나 떠났다)
    };

    /**
     * @class NetJoiningPeers
     * @brief 지난 보내기 뒤 월드에 들어와 지금 상태를 처음부터 받을 연결의 목록입니다. 같은 연결은 한 번만 든다.
     * @details 시작 · 끝을 따로 보내는 키트는 `NetLiveItemList` 안에서 쓰고, 목록 전부를 한 메시지로 보내는 서버(`MinigameReplicationServer`)는 이것만 든다.
     */
    class NetJoiningPeers
    {
    public:
        void onPeerEnteredWorld( int32 connectionID )
        {
            VectorUtil::addUnique( _listConnection, connectionID );
        }
        /** @brief 아직 받지 못한 채 떠난 연결을 뺍니다. */
        void onPeerLeftWorld( int32 connectionID ) { (void)VectorUtil::removeSingle( _listConnection, connectionID ); }
        void clear() { _listConnection.clear(); }

        [[nodiscard]] bool   empty() const { return _listConnection.empty(); }
        const vector<int32>& getConnections() const { return _listConnection; }

    private:
        vector<int32> _listConnection{};
    };

    /**
     * @class NetPeerBarrier
     * @brief 참가자(연결) 모두가 답할 때까지 기다리되 시한이 지나면 지나가는 배리어입니다(언리얼 seamless travel 의 대기, 유니티 Netcode `SceneEvent` 완료 대기 자리).
     * @details 답하지 않는 연결 하나가 모두를 붙잡지 못한다. 답했거나 떠난 연결은 `remove` 로 빼고 늦게 들어온 연결은 `add` 로 더한다.
     */
    class NetPeerBarrier
    {
    public:
        /** @brief 시한 @p deadline 인 빈 배리어를 만듭니다. 시한 없는 배리어는 없습니다. */
        explicit NetPeerBarrier( MonotonicNanoseconds deadline )
            : _listConnection{}
            , _deadline{ deadline }
        {
        }

        /** @brief 지금 @p peers 의 월드에 있는 연결을 모두 기다립니다. */
        void addAllInWorld( const INetPeers& peers ) { peers.collectInWorld( _listConnection ); }
        void add( int32 connectionID ) { VectorUtil::addUnique( _listConnection, connectionID ); }
        /** @brief 답했거나 떠난 연결을 뺍니다. 기다리던 연결이었으면 true 입니다. */
        bool remove( int32 connectionID ) { return VectorUtil::removeSingle( _listConnection, connectionID ) > 0; }
        void clear() { _listConnection.clear(); }

        /** @brief 모두 답했거나 시한이 지났으면 true 입니다. */
        [[nodiscard]] bool isPassed( MonotonicNanoseconds now ) const { return _listConnection.empty() || now >= _deadline; }
        size_t             getWaitingCount() const { return _listConnection.size(); }

    private:
        vector<int32>        _listConnection; ///< 아직 답하지 않은 연결
        MonotonicNanoseconds _deadline;
    };

    /**
     * @class NetConnectionTable
     * @brief 연결 번호(엔드포인트 슬롯이라 `NetEndpointDesc::_maxConnections` 아래)를 첨자로 연결마다 상태 @p TState 하나를 드는 표입니다.
     * @details `ReplicationServer` 의 클라이언트와 `MMOReplicator` · `InterestReplicationPolicy` 의 관찰자가 쓴다. 범위 · 켜짐 검사와 늘리기를 이 한 곳에서 한다.
     *          켤 때 채울 처음 값(판정 링 · 입력 버퍼 크기)은 `getOrCreate` 의 @p activate 로 받고, 끌 때 할 일(보이던 복제 객체 깨우기)은 부르는 쪽이 `reset` 앞에 `find` 로 한다.
     *          @p TState 는 `uint8 _bActive` 칸을 두고, 꺼진 칸은 기본값이다. 언리얼 `UNetDriver::ClientConnections` 의 연결마다 상태 자리다.
     */
    template <typename TState>
    class NetConnectionTable
    {
    public:
        /** @brief 연결 @p connectionID 의 켜진 칸입니다. 범위 밖이거나 꺼졌으면 nullptr 입니다. */
        [[nodiscard]] const TState* find( int32 connectionID ) const
        {
            const TState* const pSlot = VectorUtil::findAt( _listSlot, connectionID );
            return pSlot == nullptr || pSlot->_bActive == SW_FALSE ? nullptr : pSlot;
        }
        [[nodiscard]] TState* find( int32 connectionID ) { return const_cast<TState*>( static_cast<const NetConnectionTable&>( *this ).find( connectionID ) ); }

        /**
         * @brief 칸을 켜서 돌려줍니다. 꺼져 있었으면 기본값에서 켜고 @p activate(`void( TState& )`)로 처음 값을 채웁니다.
         * @return 음수 번호면 nullptr 입니다(연결이 아니다).
         */
        template <typename FActivate>
        TState* getOrCreate( int32 connectionID, FActivate&& activate )
        {
            if ( connectionID < 0 )
                return nullptr;
            if ( connectionID >= static_cast<int32>( _listSlot.size() ) )
                _listSlot.resize( static_cast<size_t>( connectionID ) + 1 );
            TState& slot = _listSlot[static_cast<size_t>( connectionID )];
            if ( slot._bActive == SW_FALSE )
            {
                slot          = TState{};
                slot._bActive = SW_TRUE;
                activate( slot );
            }
            return &slot;
        }

        /** @brief 칸을 기본값으로 끕니다. 없으면 할 일이 없습니다. */
        void reset( int32 connectionID )
        {
            TState* const pSlot = VectorUtil::findAt( _listSlot, connectionID );
            if ( pSlot != nullptr )
                *pSlot = TState{};
        }
        void clear() { _listSlot.clear(); }

        /** @brief 모든 칸입니다(첨자가 연결 번호, 꺼진 칸 포함). 틱마다 훑기와 나눠 실행이 쓴다. 칸 수는 `getOrCreate` 만 바꾼다. */
        vector<TState>&       getSlots() { return _listSlot; }
        const vector<TState>& getSlots() const { return _listSlot; }

    private:
        vector<TState> _listSlot{};
    };

    /**
     * @class NetLiveItemList
     * @brief 서버가 시작을 보냈고 아직 끝을 보내지 않은 항목 @p TItem 의 목록과, 다음 `update` 에서 그 시작을 처음부터 받을 연결의 목록입니다.
     * @code
     *     void Server::onPeerEnteredWorld( int32 connectionID ) { _live.onPeerEnteredWorld( connectionID ); }
     *     void Server::update()
     *     {
     *         const NetLateJoinSendCount joined = _live.update( _writer, *_pHost, isLive, sendEnd, writeJoinStart, sendNew );
     *     }
     * @endcode
     */
    template <typename TItem>
    class NetLiveItemList
    {
    public:
        /** @brief 항목과 들어온 연결을 모두 비웁니다(서버를 다시 시작할 때). */
        void reset()
        {
            _listItem.clear();
            _joining.clear();
        }

        /** @brief 다음 `update` 에서 살아 있는 항목의 시작을 그 연결에 보냅니다. 같은 연결은 한 번만 든다. */
        void onPeerEnteredWorld( int32 connectionID ) { _joining.onPeerEnteredWorld( connectionID ); }

        /** @brief 아직 시작을 받지 못한 채 떠난 연결을 뺍니다. */
        void onPeerLeftWorld( int32 connectionID ) { _joining.onPeerLeftWorld( connectionID ); }

        /** @brief 시작을 보낸 새 항목을 더합니다. `update` 의 @p sendNew 안에서 부른다. */
        void add( const TItem& item ) { _listItem.push_back( item ); }

        const vector<TItem>& getItems() const { return _listItem; }

        /**
         * @brief 끝난 항목의 끝, 들어온 연결의 시작, 새 항목의 시작 차례로 보냅니다(게임 스레드).
         * @details 끝이 먼저다. 같은 대상을 새 항목이 쓰면 받는 쪽이 옛 항목을 먼저 놓아야 한다. 새 항목은 들어온 연결도 모두에게 보내기로 받으므로 늦은 참가 뒤에 보낸다
         *          (앞에 보내면 들어온 연결이 같은 시작을 두 번 받는다).
         * @param isLive `bool( const TItem& )`. false 면 끝난 항목이다.
         * @param sendEnd `void( const TItem& )`. 끝 메시지를 쓰고 대상에게 보낸다. 부른 뒤 항목을 지운다.
         * @param writeJoinStart `bool( const TItem& )`. 들어온 연결에 보낼 시작을 @p writer 에 쓴다. false 면 그 항목은 들어온 연결에 보내지 않는다(한 플레이어만의 재생 · 쓸 수 없는 상태).
         * @param sendNew `void()`. 새 항목의 시작을 보내고 `add` 한다.
         */
        template <typename FIsLive, typename FSendEnd, typename FWriteJoinStart, typename FSendNew>
        NetLateJoinSendCount update( NetMessageWriter& writer, INetPeers& peers, FIsLive&& isLive, FSendEnd&& sendEnd, FWriteJoinStart&& writeJoinStart, FSendNew&& sendNew )
        {
            // 끝 메시지는 뒤에서부터 보내는 차례를 지키고, 끝난 항목은 표시했다가 한 번에 뺀다.
            vector<uint8> listEnded( _listItem.size(), 0 );
            for ( size_t index = _listItem.size(); index > 0; --index )
            {
                if ( isLive( _listItem[index - 1] ) )
                    continue;
                sendEnd( _listItem[index - 1] );
                listEnded[index - 1] = 1;
            }
            VectorUtil::removeMarked( _listItem, listEnded );
            NetLateJoinSendCount count{};
            if ( _joining.empty() == false )
            {
                // 거절됐는데 아직 붙은 연결은 목록에 남겨 다음 갱신에 시작을 처음부터 다시 받게 한다(지우면 살아 있는 항목을 영영 모른다).
                // 떠난 연결은 지운다. 받을 일이 없고, 떠남 사건보다 먼저 들어옴 사건만 온 연결은 남기면 갱신마다 거절된다.
                vector<int32> listRetry;
                for ( const TItem& item : _listItem )
                {
                    if ( writeJoinStart( item ) == false )
                        continue;
                    for ( const int32 connectionID : _joining.getConnections() )
                    {
                        if ( writer.send( peers, NetSendTarget::connection( connectionID ) ) )
                        {
                            ++count._sentCount;
                            continue;
                        }
                        ++count._rejectedCount;
                        if ( peers.getConnectionState( connectionID ) == NetConnectionState::Connected )
                            VectorUtil::addUnique( listRetry, connectionID );
                    }
                }
                _joining.clear();
                for ( const int32 connectionID : listRetry )
                {
                    _joining.onPeerEnteredWorld( connectionID );
                }
            }
            sendNew();
            return count;
        }

    private:
        vector<TItem>   _listItem{};
        NetJoiningPeers _joining{}; ///< 이번 갱신 사이에 월드에 들어온 연결
    };
} // namespace sw
