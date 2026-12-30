/**
 * @file NetBossRaidGameModeComponent.cpp
 * @brief 잿불 성채 레이드 미니게임(emberkeep)의 디렉터 — 혼자 하면 키트의 디렉터 그대로이고, 넷 세션이 열려 있으면 서버(리슨 호스트)의 판이 정본이라 사람 여럿이 같은 보스 · 단계 · 보상을 봅니다.
 * @details 규칙은 `BossRaidGameModeComponent` 가 하고 여기는 판(`BossRaidSnapshot`)과 조작을 공용 세션(`MatchNetSession`)에 잇는다.
 *          호스트는 공격대 0 번이고 원격 사람은 온 차례대로 1 번부터 맡는다. 원격 사람의 조작(`BossRaidMemberInput`)은 호스트 판의 그 공격대원을 몰고,
 *          자동 플레이를 켠 사람과 떠난 사람의 자리는 동료 판단이 다시 맡는다. 준비 화면(관문 · 편성)은 호스트가 고른다(공격대장이 관문을 정하는 로스트아크와 같다).
 *          shortcut: 원격 사람의 직업 · 갈래는 호스트가 정한 편성의 동료 자리 그대로다, 준비 화면을 사람마다 따로 복제할 때 자리별 빌드를 싣는다.
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidSnapshot.h"
#include "Game/Framework/Kits/Genre/Action/BossRaid/Component/BossRaidGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Network/MatchNetSession.h"
#include "Game/Framework/Runtime/Base/Network/RemoteSeatTable.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class NetBossRaidGameModeComponent
     * @brief 넷 세션이 열렸으면 서버가 간격(`_netSendInterval`)마다 판을 보내고 원격 공격대원의 조작을 받습니다. 판이 끝난 걸음에는 마지막 판을 간격과 무관하게 보냅니다.
     */
    REFLECT( Category = "BossRaid", DisplayName = "Net Boss Raid Game Mode", Tooltip = "Runs the boss raid; with an open net session the host is the authority and each joined client drives one party member" )
    class NetBossRaidGameModeComponent : public BossRaidGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit NetBossRaidGameModeComponent( GameObject& owner );
        ~NetBossRaidGameModeComponent() override;

        /** @brief 처리기를 닫고 판을 끝냅니다. */
        void onEndPlay() override;

        /** @brief 서버가 보낸 판 가운데 마지막으로 받아 본 것의 차례입니다. 받은 적이 없으면(서버 · 혼자 하는 판 포함) 값이 없습니다. */
        FUNCTION( Watch = "BossRaidNet.SnapshotTick", Tooltip = "Tick of the last raid state received from the host (no value on the host or in a solo raid)" )
        optional<int32> findNetSnapshotTick() const;
        /** @brief 호스트가 준 내 공격대원 번호입니다. 호스트의 판을 받은 적이 없으면 값이 없습니다. */
        FUNCTION( Watch = "BossRaidNet.LocalMember", Tooltip = "Party member the host gave this client (no value on the host or in a solo raid)" )
        optional<int32> findNetLocalMember() const;

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;

    private:
        /** @brief 클라이언트: 새로 온 판을 덮고, 조작을 올리고, 내 공격대원을 그 조작으로 바로 움직여 보입니다. */
        void followHost( const BossRaidSnapshot& snapshot, GameSeconds frameTime );
        /** @brief 클라이언트: 모인 조작을 때(`MatchInputPacer`)에 맞춰 올립니다. */
        void sendChangedInput();
        /** @brief 호스트: 떠난 사람의 공격대원을 동료 판단에 돌려주고 받은 조작을 겁니다. */
        void applyRemoteInputs();
        /** @brief 호스트: 판을 연결마다 보냅니다. 새 연결에 빈 공격대원을 맡기고 그 번호와 확인 틱(`makeInputAcks`)을 @p snapshot 에 채웁니다. */
        void sendToMembers( BossRaidSnapshot& snapshot );

    private:
        PROPERTY( Category = "Net", DisplayName = "Send Interval", Tooltip = "Seconds between two raid states the host sends", Min = 0.02, Units = s )
        Duration _netSendInterval{ Duration::fromMilliseconds( 100 ) };
        PROPERTY( NoSave )
        MatchNetSession<BossRaidSnapshot, BossRaidMemberInput> _session; ///< 넷 세션이 열렸을 때의 처리기. 판 상태가 아니라 세이브에 싣지 않는다
        PROPERTY( NoSave )
        RemoteSeatTable<> _seatTable; ///< 서버: 원격 연결이 맡은 공격대원
        PROPERTY( NoSave )
        vector<MatchReceivedInput<BossRaidMemberInput>> _listRemoteInput; ///< 서버: 이번 걸음에 꺼낸 공격대원 조작
        PROPERTY( NoSave )
        vector<int32> _listConnection; ///< 서버: 이번 판을 받을 연결
        PROPERTY( NoSave )
        BossRaidMemberInput _sentInput; ///< 클라이언트: 마지막으로 올린 조작
        PROPERTY( NoSave )
        MatchInputPacer _inputPacer; ///< 클라이언트: 조작을 올릴 때
        PROPERTY( NoSave )
        uint32 _sendTick; ///< 서버: 보낸 판의 차례. 세션과 함께 `startGame` 이 다시 센다
        PROPERTY( NoSave )
        uint32 _seenTick; ///< 클라이언트: 마지막으로 받아 본 판의 차례(0 은 아직 없음)
        PROPERTY( NoSave, ReadOnly, Watch = "BossRaidNet.RemoteInputs", Tooltip = "Inputs of remote people the host applied to their party members (auto play notices are not counted)" )
        int32 _remoteInputCount{ 0 };
    };

    NetBossRaidGameModeComponent::NetBossRaidGameModeComponent( GameObject& owner )
        : BossRaidGameModeComponent{ owner }
        , _session{}
        , _seatTable{}
        , _listRemoteInput{}
        , _listConnection{}
        , _sentInput{}
        , _inputPacer{}
        , _sendTick{ 0 }
        , _seenTick{ 0 }
    {
    }

    NetBossRaidGameModeComponent::~NetBossRaidGameModeComponent() = default;

    void NetBossRaidGameModeComponent::onEndPlay()
    {
        _session.close();
        BossRaidGameModeComponent::onEndPlay();
    }

    bool NetBossRaidGameModeComponent::startGame()
    {
        _sentInput        = BossRaidMemberInput{};
        _sendTick         = 0;
        _seenTick         = 0;
        _remoteInputCount = 0;
        _seatTable.initialize( 1, BossRaidEncounter::kPartySize );
        _inputPacer.reset();
        return BossRaidGameModeComponent::startGame() && _session.open();
    }

    void NetBossRaidGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        if ( _session.isClient() )
        {
            // 호스트의 판이 정본이다 — 첫 판이 오기 전에도 이쪽 규칙(자동 출정 포함)을 돌리지 않는다
            if ( const BossRaidSnapshot* const pRemote = _session.findRemote() )
                followHost( *pRemote, frameTime );
            return;
        }
        applyRemoteInputs();
        BossRaidGameModeComponent::updateMatch( frameTime );
        if ( _session.consumeSendTurn( frameTime.count(), _netSendInterval, isMatchEnded() ) == false )
            return;
        BossRaidSnapshot snapshot;
        snapshot._tick = ++_sendTick;
        if ( tryMakeHostSnapshot( snapshot ) )
            sendToMembers( snapshot );
    }

    void NetBossRaidGameModeComponent::sendToMembers( BossRaidSnapshot& snapshot )
    {
        const vector<uint32> listInputAck = makeInputAcks();
        _session.collectInWorld( _listConnection );
        for ( const int32 connectionID : _listConnection )
        {
            const int32 member    = _seatTable.assign( connectionID )._seat;
            const bool  bSeated   = member != RemoteSeat::kNoSeat;
            snapshot._localMember = bSeated ? member : BossRaidSnapshot::kNoMember; // 자리가 다 찼으면 구경만 한다
            snapshot._inputAck    = bSeated ? listInputAck[static_cast<size_t>( member )] : 0u;
            _session.sendTo( connectionID, snapshot, isMatchEnded() );
        }
    }

    void NetBossRaidGameModeComponent::applyRemoteInputs()
    {
        _session.takeInputs( _listRemoteInput );
        for ( const MatchReceivedInput<BossRaidMemberInput>& remote : _listRemoteInput )
        {
            if ( remote._bLeft == SW_TRUE )
                _seatTable.release( remote._connection );
        }
        for ( int32 member = 1; member < BossRaidEncounter::kPartySize; ++member )
        {
            if ( _seatTable.isSeated( member ) == false )
                releaseMember( member );
        }
        for ( const MatchReceivedInput<BossRaidMemberInput>& remote : _listRemoteInput )
        {
            // 공격대원은 보낸 연결의 자리가 정한다(메시지의 값을 믿지 않는다). 자리 없는 연결(구경 · 떠남 · 아직 판을 받지 못함)의 조작은 버린다
            const RemoteSeat* const pSeat = _seatTable.find( remote._connection );
            if ( pSeat == nullptr || pSeat->_seat == RemoteSeat::kNoSeat )
                continue;
            applyMemberInput( pSeat->_seat, remote._input );
            _remoteInputCount += remote._input._bAutoPlay == SW_FALSE ? 1 : 0;
        }
    }

    void NetBossRaidGameModeComponent::followHost( const BossRaidSnapshot& snapshot, GameSeconds frameTime )
    {
        // 같은 차례는 한 번만 덮는다. 거절된 판(`applyHostSnapshot` 이 경고를 남긴다)도 그 차례는 다시 읽지 않는다. 형식이 다른 빌드의 판은 세션이 읽지 않아 여기 오지 않는다
        if ( snapshot._tick != _seenTick )
        {
            _seenTick = snapshot._tick;
            (void)applyHostSnapshot( snapshot, _netSendInterval );
        }
        followServerClock();
        _inputPacer.advance( frameTime );
        sendChangedInput();
        predictLocalMember( frameTime, _sentInput ); // 보낸 값으로 걷는다 — 아직 보내지 않은 조작으로 앞서 가면 호스트와 어긋난다
    }

    void NetBossRaidGameModeComponent::sendChangedInput()
    {
        // 쉬다가 처음 누른 조작은 그 걸음에 바로 나간다
        const BossRaidMemberInput input = makeMemberInput();
        if ( _inputPacer.isDue( input.hasPress() || input.isSameAs( _sentInput ) == false ) == false )
            return;
        if ( _session.sendInput( input ) == false )
            return; // 신뢰 창이 찼다 — 누름을 든 채 다음 걸음에 다시 올린다
        clearMemberPresses();
        _sentInput = input;
        _inputPacer.markSent();
    }

    optional<int32> NetBossRaidGameModeComponent::findNetSnapshotTick() const
    {
        return _seenTick != 0 ? optional<int32>( static_cast<int32>( _seenTick ) ) : nullopt;
    }

    optional<int32> NetBossRaidGameModeComponent::findNetLocalMember() const
    {
        return _seenTick != 0 ? optional<int32>( getLocalMember() ) : nullopt;
    }
} // namespace sw

#include "NetBossRaidGameModeComponent.cpp.gen.inl"
