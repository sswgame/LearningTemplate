/**
 * @file NetLiveItemList.h
 * @brief 서버가 월드에 알린 살아 있는 것(시퀀스 재생 · 짝 애니메이션 세션)과 이번 갱신에 월드에 들어온 연결을 함께 들고, 끝 → 늦은 참가 → 새 것 차례를 한 곳에서 지킵니다.
 * @details 언리얼 NetDriver 는 새 연결에 액터 채널을 열어 지금 상태를 처음부터 보낸다. 시작 · 끝 메시지만 주고받는 키트는 그 몫을 이 부품으로 한다.
 *          키트마다 들어온 연결 목록과 보내는 차례를 따로 두면 한 키트에서 고친 늦은 참가 결함이 다른 키트에 가지 않는다.
 *          연결마다 기준선을 든 복제(`ReplicationServer` · `MMOReplicator`, 파괴 복제의 스냅숏 요청 줄)는 들어옴 · 나감에 그 연결의 기준선을 비우는 것이 늦은 참가라 이 부품을 쓰지 않는다.
 *          앞 월드의 메시지를 버리는 일은 라우터가 표의 세대 바이트(`NetWorldMessageTable`)로 한다. 이 부품을 쓰는 표는 월드 범위여야 한다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Network/Message/NetMessageWriter.h"

namespace sw
{
    /** @brief 늦은 참가로 보낸 시작의 수입니다(연결 하나에 하나로 센다). */
    struct NetLateJoinSendCount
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
            if ( VectorUtil::contains( _listConnection, connectionID ) == false )
                _listConnection.push_back( connectionID );
        }
        /** @brief 아직 받지 못한 채 떠난 연결을 뺍니다. */
        void onPeerLeftWorld( int32 connectionID ) { (void)VectorUtil::removeFirst( _listConnection, connectionID ); }
        void clear() { _listConnection.clear(); }

        [[nodiscard]] bool   empty() const { return _listConnection.empty(); }
        const vector<int32>& getConnections() const { return _listConnection; }

    private:
        vector<int32> _listConnection{};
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
            for ( size_t index = _listItem.size(); index > 0; --index )
            {
                if ( isLive( _listItem[index - 1] ) )
                    continue;
                sendEnd( _listItem[index - 1] );
                _listItem.erase( _listItem.begin() + static_cast<std::ptrdiff_t>( index - 1 ) );
            }
            NetLateJoinSendCount count{};
            if ( _joining.empty() == false )
            {
                for ( const TItem& item : _listItem )
                {
                    if ( writeJoinStart( item ) == false )
                        continue;
                    for ( const int32 connectionID : _joining.getConnections() )
                    {
                        if ( writer.send( peers, NetSendTarget::connection( connectionID ) ) )
                            ++count._sentCount;
                        else
                            ++count._rejectedCount;
                    }
                }
                _joining.clear();
            }
            sendNew();
            return count;
        }

    private:
        vector<TItem>   _listItem{};
        NetJoiningPeers _joining{}; ///< 이번 갱신 사이에 월드에 들어온 연결
    };
} // namespace sw
