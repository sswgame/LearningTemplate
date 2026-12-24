/**
 * @file LaneBattleNetSession.h
 * @brief 공격로 대전의 서버 권위 복제 — 넷 메시지 표와 처리기입니다.
 * @details 판이 결정적이라 상태를 보내지 않고 **서버가 받아들인 명령 기록과 걸음 수**만 보낸다. 클라이언트는 같은 씨앗 · 카탈로그의 판을 그 걸음까지 다시 흘린다.
 *          - 클라이언트는 `Join`(받을 준비가 됐다) 과 `Command` 만 보낸다. 챔피언 번호는 서버가 연결로 정하고 받은 값은 버린다. `SetBot` 은 받지 않는다.
 *          - 원격 자리는 호스트(챔피언 0)를 뺀 모두다. 서버가 온 차례대로 두 팀을 번갈아 앉히고 `Seat` 로 알린다. 자리 없는 연결의 명령은 버린다.
 *
 * shortcut: 상대 팀에게 숨겨야 할 것(안개 · 블라인드 픽)까지 클라이언트가 계산할 수 있다(RTS 락스텝과 같은 한계), 경쟁전을 열면 상태 복제 + 시야 거르기로 바꾼다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Delegate/Subscription.h"

#include "Game/Framework/Kits/Genre/Strategy/LaneBattle/LaneBattleMatch.h"

#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Network/NetProtocol.h"

namespace sw
{
    class BitReader;
    class BitWriter;
    class NetSessionSubsystem;

    /** @brief 공격로 대전 복제 메시지의 표입니다. 본문은 손으로 쓴 비트(`LaneBattleNetSession::writeCommand`)라 칸을 바꾸면 본문 판을 올립니다. */
    struct LaneBattleNetMessage
    {
        static constexpr uint32 kBodyRevision = 2;

        using Join    = NetLimitedMessageDesc<NetMessageDesc<0, NetMessageDirection::ToServer, NetChannelKind::ReliableOrdered, kBodyRevision>, NetRequestLimit::kCommand>;
        using Command = NetLimitedMessageDesc<NetMessageDesc<1, NetMessageDirection::ToServer, NetChannelKind::ReliableOrdered, kBodyRevision>, NetRequestLimit::kCommand>;
        using Applied = NetMessageDesc<2, NetMessageDirection::ToClient, NetChannelKind::ReliableOrdered, kBodyRevision>;
        using Step    = NetMessageDesc<3, NetMessageDirection::ToClient, NetChannelKind::ReliableOrdered, kBodyRevision>;
        using Seat    = NetMessageDesc<4, NetMessageDirection::ToClient, NetChannelKind::ReliableOrdered, kBodyRevision>;
        using Table   = NetWorldMessageTable<static_cast<uint8>( NetMessageRange::kGame + 2 * NetMessageRange::kSize ), Join, Command, Applied, Step, Seat>;
    };

    /**
     * @class LaneBattleNetSession
     * @brief 넷 세션에 처리기를 달고(`open`) 명령 · 걸음을 주고받습니다. 판은 디렉터가 흘립니다. 게임 스레드에서 씁니다.
     */
    class LaneBattleNetSession
        : public NetTableHandler<LaneBattleNetSession, LaneBattleNetMessage::Table, LaneBattleNetMessage::Join, LaneBattleNetMessage::Command, LaneBattleNetMessage::Applied, LaneBattleNetMessage::Step, LaneBattleNetMessage::Seat>
    {
    public:
        static constexpr uint32 kMaxStep = 20 * 60 * 60; ///< 받는 걸음 번호의 상한(20 Hz 로 한 시간)

        LaneBattleNetSession();
        ~LaneBattleNetSession();

        // 구독이 이 객체의 주소를 든다 — 옮기면 옛 주소를 가리킨다.
        LaneBattleNetSession( const LaneBattleNetSession& )            = delete;
        LaneBattleNetSession& operator=( const LaneBattleNetSession& ) = delete;

        /** @brief 명령 본문을 씁니다. 아이템 · 챔피언 id 는 카탈로그 목록 번호 + 1(없으면 0)입니다. */
        static void writeCommand( BitWriter& writer, const LaneBattleCatalog& catalog, const LaneCommand& command );
        /** @brief 명령 본문을 읽습니다. 모르는 종류 · 목록 밖 번호 · 유한하지 않은 좌표 · 모자란 비트면 false 입니다. */
        [[nodiscard]] static bool readCommand( BitReader& reader, const LaneBattleCatalog& catalog, LaneCommand& outCommand );

        /** @brief 넷 세션이 열려 있으면 처리기를 답니다. 혼자 하는 판이면 아무것도 하지 않고 true 입니다. 영역을 남이 쥐었으면 false 입니다. */
        [[nodiscard]] bool open( const LaneBattleCatalog& catalog );
        void               close();

        bool isServer() const;
        bool isClient() const;
        /** @brief @p order 번째(0 부터)로 온 원격 연결이 앉는 챔피언 번호입니다. 자리가 없으면 `kNoLaneIndex` 입니다. */
        static int32 findSeatChampion( int32 order, int32 teamSize );
        /** @brief 서버 — 챔피언 @p champion 에 원격 연결이 앉아 있으면 true 입니다. */
        bool isSeated( int32 champion ) const;
        /** @brief 클라이언트 — 서버가 정한 내 챔피언 번호입니다. 아직 못 받았으면 `kNoLaneIndex` 입니다. */
        int32 getSeatChampion() const { return _seatChampion; }

        /** @brief 서버 — 아직 안 보낸 명령 기록과 걸음 수를 원격 연결에 보냅니다. */
        void sendProgress( const vector<LaneCommand>& listLog, uint32 stepCount );
        /** @brief 클라이언트 — 서버가 첫 걸음을 알릴 때까지 1 초마다 `Join` 을 보냅니다. */
        void requestJoin( float32 deltaSeconds );
        /** @brief 클라이언트 — 명령을 서버에 보냅니다. 보내지 못하면 false 입니다. */
        [[nodiscard]] bool sendCommand( const LaneCommand& command );
        /** @brief 받은 명령(서버는 원격의 요청, 클라이언트는 서버가 받아들인 것)을 온 차례로 옮겨 줍니다. */
        void takeCommands( vector<LaneCommand>& outListCommand );
        /** @brief 클라이언트 — 서버가 알린 걸음 수입니다. */
        uint32 getServerStep() const { return _serverStep; }

        NetHandleResult receive( LaneBattleNetMessage::Join, const NetMessageContext& context, BitReader& body );
        NetHandleResult receive( LaneBattleNetMessage::Command, const NetMessageContext& context, BitReader& body );
        NetHandleResult receive( LaneBattleNetMessage::Applied, const NetMessageContext& context, BitReader& body );
        NetHandleResult receive( LaneBattleNetMessage::Step, const NetMessageContext& context, BitReader& body );
        NetHandleResult receive( LaneBattleNetMessage::Seat, const NetMessageContext& context, BitReader& body );
        /** @brief 새 월드입니다 — 앞 월드의 값을 잊습니다. */
        void onWorldOpened( uint32 generation ) override;
        /** @brief 서버 — 원격 연결이 떠났으면 자리를 비웁니다. */
        void onPeerLeftWorld( int32 connectionID ) override;

    private:
        /** @brief 서버가 보는 원격 자리 하나입니다. */
        struct Seat
        {
            size_t _sentCount{ 0 };
            int32  _connection{ 0 };
            int32  _champion{ 0 };
            uint32 _sentStep{ 0 };
            uint8  _bAnnounced{ 0 };
        };

        void reset();

    private:
        Subscription             _handlerSubscription;
        NetSessionSubsystem*     _pNetSession;
        const LaneBattleCatalog* _pCatalog;
        NetMessageWriter         _writer;
        vector<LaneCommand>      _listReceived;
        vector<Seat>             _listSeat;
        uint32                   _serverStep;
        int32                    _seatChampion;
        float32                  _sinceJoin;
        uint8                    _bStepReceived;
    };
} // namespace sw
