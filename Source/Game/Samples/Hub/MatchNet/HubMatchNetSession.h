/**
 * @file HubMatchNetSession.h
 * @brief 허브 미니게임 넷(배틀로얄 · 메카 아레나 · 비대칭 호러 · 항해 · 레이드)의 호스트 권위 상태를 같은 세션의 클라이언트에 알리는 넷 메시지 표와 처리기입니다.
 * @details 서버(리슨 호스트)의 판이 상태를 주기로 보내고, 붙은 클라이언트는 마지막 값을 들고 있다. 클라이언트가 올리는 것은 항해 선원 · 레이드 공격대원의 조작뿐이고 요청 상한(`NetRequestLimit`)과 대기 상한을 건다.
 *          - 레이드의 판(`BossRaidSnapshot`)은 연결마다 그 연결이 맡은 공격대원 번호와 함께 보낸다. 조작이 어느 공격대원의 것인지는 보낸 연결이 정한다(메시지의 값을 믿지 않는다).
 *          - 배틀로얄 자기장은 복제 스키마(`BattleRoyaleZone::writeState`)로 싣는다. 설정과 시드는 양쪽이 같다고 보므로 클라이언트가 자기 판의 자기장을 본으로 삼아 읽는다.
 *          - 메카 · 호러 스냅샷은 `makeSnapshot` 결과(`REFLECT` 레이아웃)를 그대로 싣는다. 화면용으로 양자화한 값이라 판 상태로 복원하지 않는다(`MechArenaSnapshot` 설명).
 *          - 항해 상태(`SeaVoyageSnapshot`)는 연결마다 그 선원의 조작을 어디까지 치렀는지와 함께 보내고, 클라이언트가 자기 판에 덮는다(`SeaVoyageSimulation::applySnapshot`).
 *          - 월드 범위 표(`NetWorldMessageTable`)라 서버가 씬을 바꾸면 앞 월드의 메시지는 라우터가 버린다. 영역 자리는 `HubNetMessageRange` 가 정한다.
 *          - 판마다 한 처리기만 단다. 혼자 하는 판(넷 세션 없음)이면 아무것도 하지 않는다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Layout/ReplicatedLayout.h"
#include "Engine/Net/Network/NetMessageBodyCodec.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleZone.h"
#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidSnapshot.h"
#include "Game/Framework/Kits/Genre/Action/MechArena/MechArenaSnapshot.h"
#include "Game/Framework/Kits/Genre/Action/SeaVoyage/SeaVoyageSnapshot.h"
#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/AsymmetricHorrorSnapshot.h"
#include "Game/Samples/Hub/HubNetMessageRange.h"

#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Network/NetProtocol.h"

namespace sw
{
    class NetSessionSubsystem;

    /**
     * @brief 자기장 메시지의 서술자입니다. 본문은 손으로 쓴 비트(`BattleRoyaleZone::writeState`)이지만 판은 자기장의 복제 스키마 해시라, 칸을 바꾸면 와이어 버전이 갈려 라우터가 끊습니다.
     */
    struct HubBattleRoyaleZoneDesc : NetMessageDesc<0, NetMessageDirection::ToClient, NetChannelKind::ReliableOrdered>
    {
        /** @brief 64 비트 스키마 해시를 와이어 버전 칸(32 비트)으로 접은 값입니다(`NetMessageBodyCodec::computeRevision` 와 같은 접기). */
        static uint32 getBodyRevision()
        {
            const uint64 schemaHash = ReplicatedLayout::getSchemaHash<BattleRoyaleZone>();
            return static_cast<uint32>( schemaHash ) ^ static_cast<uint32>( schemaHash >> 32 );
        }
    };

    /**
     * @brief 허브 판 상태 메시지의 표입니다. 상태는 서버 → 클라이언트, 항해 선원의 조작(`SeaInput`)과 레이드 공격대원의 조작(`RaidInput`)만 클라이언트 → 서버입니다. 스냅샷은 신뢰 순서 채널이라(255 개 목록이 한 패킷을 넘을 수 있다) 보내는 간격을 판 디렉터가 늦춘다.
     */
    struct HubMatchNetMessage
    {
        using Zone      = HubBattleRoyaleZoneDesc;
        using Mech      = NetMessageBodyDesc<1, NetMessageDirection::ToClient, NetChannelKind::ReliableOrdered, MechArenaSnapshot>;
        using Horror    = NetMessageBodyDesc<2, NetMessageDirection::ToClient, NetChannelKind::ReliableOrdered, AsymmetricHorrorSnapshot>;
        using Sea       = NetMessageBodyDesc<3, NetMessageDirection::ToClient, NetChannelKind::ReliableOrdered, SeaVoyageSnapshot>;
        using SeaInput  = NetLimitedMessageDesc<NetMessageBodyDesc<4, NetMessageDirection::ToServer, NetChannelKind::ReliableOrdered, SeaCrewInput>, NetRequestLimit::kCommand>;
        using Raid      = NetMessageBodyDesc<5, NetMessageDirection::ToClient, NetChannelKind::ReliableOrdered, BossRaidSnapshot>;
        using RaidInput = NetLimitedMessageDesc<NetMessageBodyDesc<6, NetMessageDirection::ToServer, NetChannelKind::ReliableOrdered, BossRaidMemberInput>, NetRequestLimit::kCommand>;
        using Table     = NetWorldMessageTable<HubNetMessageRange::kMatch, Zone, Mech, Horror, Sea, SeaInput, Raid, RaidInput>;
    };

    /** @brief 서버가 받은 레이드 공격대원의 조작 하나입니다. 공격대원 번호는 보낸 연결의 자리다(메시지에 실리지 않는다). */
    struct HubRaidMemberInput
    {
        BossRaidMemberInput _input{};
        int32               _member{ 0 };
    };

    /** @brief 서버가 받은 항해 선원의 조작 하나이거나, 그 선원이 떠났다는 알림입니다. */
    struct HubSeaCrewInput
    {
        SeaCrewInput _input{};
        int32        _connection{ 0 };
        uint8        _bLeft{ SW_FALSE }; ///< 떠났다 — `_input` 은 비어 있다
    };

    /**
     * @class HubInputPacer
     * @brief 클라이언트가 호스트에 조작을 올릴 때를 정합니다(항해 선원 · 레이드 공격대원). 바뀐 조작은 `kInterval` 을 띄워 올리고, 바뀌지 않아도 `kRefresh` 마다 올립니다.
     */
    class HubInputPacer
    {
    public:
        static constexpr Duration kInterval = Duration::fromMilliseconds( 50 );
        static constexpr Duration kRefresh  = Duration::fromSeconds( 1 ); ///< 호스트가 판을 다시 열거나 조작을 버려도 이 안에 잡은 축과 맡은 자리를 다시 안다

        HubInputPacer()
            : _sinceSent{ 0.0f }
            , _bSent{ SW_FALSE }
        {
        }

        void reset() { *this = HubInputPacer{}; }
        void advance( GameSeconds frameTime ) { _sinceSent += frameTime.count(); }
        /** @brief 지금 올릴 차례이면 true 입니다. 첫 조작은 바뀌지 않아도 바로 올립니다(사람인지 자동 플레이인지 알린다). @p bChanged 는 마지막으로 올린 것과 다르거나 누름이 있다는 뜻입니다. */
        bool isDue( bool bChanged ) const
        {
            const Duration wait = bChanged ? kInterval : kRefresh;
            return _bSent == SW_FALSE || _sinceSent >= wait.toSecondsFloat32();
        }
        /** @brief 올렸습니다. 넣지 못했으면 부르지 않아 다음 걸음에 다시 올립니다. */
        void markSent()
        {
            _sinceSent = 0.0f;
            _bSent     = SW_TRUE;
        }

    private:
        float32 _sinceSent;
        uint8   _bSent;
    };

    /**
     * @class HubMatchNetSession
     * @brief 넷 세션에 처리기를 달고(`open`), 서버면 상태를 보내고 클라이언트면 받은 마지막 값을 듭니다. 게임 스레드에서 씁니다.
     */
    class HubMatchNetSession
        : public NetTableHandler<HubMatchNetSession, HubMatchNetMessage::Table, HubMatchNetMessage::Zone, HubMatchNetMessage::Mech, HubMatchNetMessage::Horror, HubMatchNetMessage::Sea,
                                 HubMatchNetMessage::SeaInput, HubMatchNetMessage::Raid, HubMatchNetMessage::RaidInput>
    {
    public:
        HubMatchNetSession();
        ~HubMatchNetSession();

        // 구독이 이 객체의 주소를 든다 — 옮기면 옛 주소를 가리킨다.
        HubMatchNetSession( const HubMatchNetSession& )            = delete;
        HubMatchNetSession& operator=( const HubMatchNetSession& ) = delete;

        /**
         * @brief 넷 세션이 열려 있으면 처리기를 답니다. 넷 세션이 없으면 혼자 하는 판이라 아무것도 하지 않고 true 입니다.
         * @return 넷 세션은 열렸는데 이 영역을 다른 처리기가 쥐었으면 오류를 남기고 false 입니다(판을 열지 않는다).
         */
        [[nodiscard]] bool open();
        void               close();

        bool isActive() const { return _handlerSubscription.isActive(); }
        /** @brief 서버이고 월드에 들어온 클라이언트가 있으면 true 입니다(받을 쪽이 없는 메시지는 보내지 않는다). */
        bool canSend() const;
        /**
         * @brief 보낼 차례이면 true 이고 간격을 다시 셉니다. 보낼 수 있고(`canSend`) 마지막으로 보낸 뒤 @p interval 이 지났거나 @p bFinal(판의 마지막 상태)일 때입니다.
         * @details 상태 간격은 판 디렉터의 칸이다. 받을 쪽이 없는 동안에도 시간은 쌓으므로, 그렇게 간격이 지난 뒤 클라이언트가 붙으면 첫 걸음에 바로 보낸다.
         */
        [[nodiscard]] bool consumeSendTurn( float32 deltaSeconds, Duration interval, bool bFinal );

        /** @brief 배틀로얄: 클라이언트가 읽을 자기장의 본(설정 · 시드가 같은 자기 판의 자기장)을 정합니다. 받은 상태가 이 위에 덮인다. */
        void seedZone( const BattleRoyaleZone& local ) { _remoteZone = local; }

        // 판 상태를 보냅니다. @p bFinal 은 판의 마지막 상태입니다 — 뒤이을 상태가 없으므로 신뢰 창이 차도 조용히 버리지 않는다.
        void sendZone( const BattleRoyaleZone& zone, bool bFinal );
        void sendMech( const MechArenaSnapshot& snapshot, bool bFinal );
        void sendHorror( const AsymmetricHorrorSnapshot& snapshot, bool bFinal );
        /** @brief 항해의 상태는 받는 선원마다 다른 칸(`_inputAck` · `_bOtherWalking`)이 있어 연결 하나(@p connectionID)에 보냅니다. 받을 연결은 `collectInWorld` 가 준다. */
        void sendSea( int32 connectionID, const SeaVoyageSnapshot& snapshot, bool bFinal );
        /** @brief 서버: 월드에 든 연결을 @p outListConnection 에 모읍니다. 보낼 수 없으면 비웁니다. */
        void collectInWorld( vector<int32>& outListConnection ) const;
        /** @brief 서버가 아닌 쪽(붙은 클라이언트)이면 true 입니다. */
        bool isClient() const;
        /** @brief 클라이언트: 선원의 조작을 서버에 보냅니다. 신뢰 창이 차 넣지 못했거나 서버 · 세션 없음이면 false 이고, 부른 쪽이 한 번짜리 요청을 들고 있다가 다시 보냅니다. */
        [[nodiscard]] bool sendSeaInput( const SeaCrewInput& input );
        /** @brief 서버: 지난 번 뒤에 받은 선원의 조작과 떠났다는 알림을 온 차례대로 @p outListInput 에 옮깁니다. */
        void takeSeaInputs( vector<HubSeaCrewInput>& outListInput );

        /**
         * @brief 서버: 레이드의 판 @p snapshot 을 월드에 든 연결마다 보냅니다. 연결마다 빈 공격대원(1 부터, 0 은 호스트)을 온 차례대로 맡기고 그 번호와 확인 틱을 함께 싣습니다.
         * @param listInputAck 공격대원마다의 확인 틱(`BossRaidGameModeComponent::makeInputAcks`)입니다. 길이가 공격대원 수입니다.
         * @details 자리가 다 찼으면 `BossRaidSnapshot::kNoMember` 를 실어 구경만 하게 한다. 떠난 연결의 자리는 `onPeerLeftWorld` 가 비운다.
         */
        void sendRaid( BossRaidSnapshot snapshot, const vector<uint32>& listInputAck, bool bFinal );
        /** @brief 서버: 공격대원 @p member 를 원격 연결이 맡고 있으면 true 입니다. */
        bool isRaidMemberSeated( int32 member ) const;
        /** @brief 클라이언트: 공격대원의 조작을 서버에 보냅니다. false 의 뜻은 `sendSeaInput` 과 같습니다. */
        [[nodiscard]] bool sendRaidInput( const BossRaidMemberInput& input );
        /** @brief 서버: 지난 번 뒤에 받은 공격대원의 조작을 온 차례대로 @p outListInput 에 옮깁니다. */
        void takeRaidInputs( vector<HubRaidMemberInput>& outListInput );

        /** @brief 서버가 보낸 마지막 값입니다. 받은 적이 없으면(서버이거나 혼자 하는 판 포함) nullptr 입니다. */
        const BattleRoyaleZone*         findRemoteZone() const { return _bZoneReceived == SW_TRUE ? &*_remoteZone : nullptr; }
        const MechArenaSnapshot*        findRemoteMech() const { return _remoteMech.findValue(); }
        const AsymmetricHorrorSnapshot* findRemoteHorror() const { return _remoteHorror.findValue(); }
        const SeaVoyageSnapshot*        findRemoteSea() const { return _remoteSea.findValue(); }
        const BossRaidSnapshot*         findRemoteRaid() const { return _remoteRaid.findValue(); }

        NetHandleResult receive( HubMatchNetMessage::Zone, const NetMessageContext& context, BitReader& body );
        NetHandleResult receive( HubMatchNetMessage::Mech, const NetMessageContext& context, const MechArenaSnapshot& body );
        NetHandleResult receive( HubMatchNetMessage::Horror, const NetMessageContext& context, const AsymmetricHorrorSnapshot& body );
        NetHandleResult receive( HubMatchNetMessage::Sea, const NetMessageContext& context, const SeaVoyageSnapshot& body );
        NetHandleResult receive( HubMatchNetMessage::SeaInput, const NetMessageContext& context, const SeaCrewInput& body );
        NetHandleResult receive( HubMatchNetMessage::Raid, const NetMessageContext& context, const BossRaidSnapshot& body );
        NetHandleResult receive( HubMatchNetMessage::RaidInput, const NetMessageContext& context, const BossRaidMemberInput& body );
        /** @brief 새 월드입니다 — 앞 월드의 값을 잊습니다. */
        void onWorldOpened( uint32 generation ) override;
        /** @brief 서버 — 클라이언트가 이 월드를 떠났습니다(로그 하나를 남긴다. 두 프로세스 시나리오가 호스트를 끝내는 신호다). */
        void onPeerLeftWorld( int32 connectionID ) override;

    private:
        /** @brief 서버가 보는 원격 공격대원 하나입니다. */
        struct RaidSeat
        {
            int32 _connection{ 0 };
            int32 _member{ 0 };
        };

    private:
        Subscription                       _handlerSubscription;
        NetSessionSubsystem*               _pNetSession;
        NetMessageWriter                   _writer;
        optional<BattleRoyaleZone>         _remoteZone;
        optional<MechArenaSnapshot>        _remoteMech;
        optional<AsymmetricHorrorSnapshot> _remoteHorror;
        optional<SeaVoyageSnapshot>        _remoteSea;
        optional<BossRaidSnapshot>         _remoteRaid;
        vector<HubSeaCrewInput>            _listSeaInput;  ///< 서버가 아직 꺼내지 않은 선원 조작
        vector<HubRaidMemberInput>         _listRaidInput; ///< 서버가 아직 꺼내지 않은 공격대원 조작
        vector<RaidSeat>                   _listRaidSeat;  ///< 서버: 원격 연결이 맡은 공격대원
        float32                            _sinceSend;
        uint8                              _bZoneReceived;
    };
} // namespace sw
