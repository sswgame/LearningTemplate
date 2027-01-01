/**
 * @file SeatSessionMessage.h
 * @brief 자리(seat) 기반 소규모 여러 사람 플레이의 전송 규약입니다. 서버 권위이고, 클라이언트는 입력 · 행동 · 음성만 보내고 자기에게 허용된 상태만 받습니다.
 * @details 접속한 연결은 빈 자리를 하나 받는다(없으면 구경만 한다). 상태는 연결마다 따로 만들어 보내므로 숨은 정보가 선에 실리지 않는다.
 *          - 입력(걸음 · 조준 · 누른 버튼)은 비신뢰 · 최신 값만, 한 번뿐인 행동(투표 · 처치)은 신뢰 순서다.
 *          - 상태는 순번이 붙은 전체 스냅샷이고 한 패킷에 들면 비신뢰, 넘으면 신뢰 조각(`NetStatePiece`)이다. 낡은 순번은 버린다.
 *          - 레코드(붓칠처럼 가끔 바뀌는 큰 값)는 바뀔 때만 신뢰 조각으로 보내고, 늦게 들어온 연결에는 전부 보낸다.
 *          - 상태 · 레코드의 크기와 레코드 수는 콘텐츠와 함께 커지므로 상한이 없다. 신뢰 창에 들지 않는 몫은 `flush` 가 잇는다.
 *          - 음성은 20 ms Opus 패킷(`VoiceChatFormat.h`)이고 말하는 쪽이 순번을 붙인다. 서버는 풀지도 저장하지도 않고, 낡은 순번 · 상한을 넘는 길이를 버린 뒤
 *            들을 수 있는 자리에만 감쇠 값과 말한 흐름 번호(`epoch`, 자리에 새 연결이 앉으면 바뀐다)를 붙여 넘긴다.
 *          언리얼은 액터 채널의 `Server` RPC · `COND_OwnerOnly` 복제와 VOIP 채널이 나눠 하는 일이고, 여기서는 자리 수가 작아 표 하나로 둔다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"

#include "Engine/Network/Session/NetMessageBodyCodec.h"
#include "Engine/Network/Session/NetStatePiece.h"

#include "Game/Framework/Runtime/Base/Network/RemoteSeatTable.h"

#include "Foundation/Compression/VoiceChatFormat.h"
#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Network/NetProtocol.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class INetPeers;

    /** @brief 매 틱 갱신하는 조종 입력이고, 그대로 입력 메시지의 본문입니다. */
    REFLECT()
    struct SeatInput
    {
        REFLECT_BODY();
        PROPERTY()
        float2 _move{}; ///< 걸음(길이 1 이하로 서버가 자른다)
        PROPERTY( Min = -100, Max = 100 )
        float32 _yaw{ 0.0f }; ///< 조준 요(라디안). 범위는 조준각으로 말이 되는 상한이다
        PROPERTY( Min = -100, Max = 100 )
        float32 _pitch{ 0.0f }; ///< 조준 피치
        PROPERTY()
        uint32 _buttonMask{ 0 }; ///< 누르고 있는 버튼
        PROPERTY()
        uint32 _sequence{ 0 }; ///< 보낸 차례(1 부터, `SeatSessionClient::sendInput` 이 매긴다) — 서버는 이보다 새 것만 받는다
    };

    /** @brief 한 번뿐인 행동입니다. 뜻은 게임이 정합니다. */
    struct SeatAction
    {
        int32  _seat{ 0 };
        int32  _argument{ 0 };
        uint32 _action{ 0 };
    };

    /** @brief 바뀔 때만 보내는 값 하나입니다. */
    struct SeatRecord
    {
        vector<uint8> _bytes{};
        uint32        _key{ 0 };
    };

    /** @brief 레코드 조각의 본문입니다. */
    REFLECT()
    struct SeatRecordBody
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _key{ 0 };
        PROPERTY()
        NetStatePiece _piece{};
    };

    /** @brief 자리 알림 본문입니다. 빈 자리가 없으면 `SeatSessionMessage::kNoSeat` 이다. */
    REFLECT()
    struct SeatWelcomeBody
    {
        REFLECT_BODY();

        static constexpr int32 kMaxSeatCount = 16;
        static constexpr int32 kLastSeat     = kMaxSeatCount - 1;
        static constexpr int32 kNoSeat       = -1;

        PROPERTY( Min = SeatWelcomeBody::kNoSeat, Max = SeatWelcomeBody::kLastSeat )
        int32 _seat{ SeatWelcomeBody::kNoSeat };
    };

    /** @brief 행동 본문입니다. 자리는 서버가 연결로 정한다. */
    REFLECT()
    struct SeatActionBody
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _action{ 0 };
        PROPERTY()
        int32 _argument{ 0 };
    };

    /** @brief 상태 스냅샷 본문입니다. 바이트의 배치와 판은 게임의 상태 형식(`StateFormatDesc`)이 정한다. */
    REFLECT()
    struct SeatStateBody
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _sequence{ 0 }; ///< 한 상태의 조각은 순번이 같다
        PROPERTY()
        NetStatePiece _piece{};
    };

    /** @brief 말한 음성 패킷 본문입니다. */
    REFLECT()
    struct SeatVoiceBody
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _sequence{ 0 };
        PROPERTY( MaxCount = VoiceChatFormat::kMaxPacketBytes, Min = 0, Max = 255 )
        vector<uint8> _bytes{};
    };

    /** @brief 음성 패킷(Opus) 하나이고, 그대로 서버가 넘기는 메시지의 본문입니다. 칸 차례가 전송 배치입니다. */
    REFLECT()
    struct SeatHeardBody
    {
        REFLECT_BODY();
        PROPERTY( Min = 0, Max = SeatWelcomeBody::kLastSeat )
        int32 _seat{ 0 }; ///< 말한 자리
        PROPERTY()
        uint32 _epoch{ 0 }; ///< 말한 흐름 — 바뀌면 순번이 처음부터다
        PROPERTY()
        uint32 _sequence{ 0 }; ///< 흐름 안의 패킷 순번(1 부터)
        PROPERTY( Min = 0, Max = 1, Step = 0.004 )
        float32 _gain{ 1.0f };
        PROPERTY( MaxCount = VoiceChatFormat::kMaxPacketBytes, Min = 0, Max = 255 )
        vector<uint8> _bytes{};
    };
    /** @brief 메시지 표와 상한입니다. */
    struct SeatSessionMessage
    {
        using Table = NetWorldMessageTable<NetMessageRange::kSeatSession,
                                           NetMessageBodyDesc<struct SeatSessionWelcomeMessage, 0, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, SeatWelcomeBody>,
                                           NetLimitedMessageDesc<NetMessageBodyDesc<struct SeatSessionInputMessage, 1, NetMessageDirection::ToServer, NetChannelType::Unreliable, SeatInput>, NetRequestLimit::kPerTick>,
                                           NetLimitedMessageDesc<NetMessageBodyDesc<struct SeatSessionActionMessage, 2, NetMessageDirection::ToServer, NetChannelType::ReliableOrdered, SeatActionBody>, NetRequestLimit::kCommand>,
                                           NetSenderChannelBodyDesc<struct SeatSessionStateMessage, 3, NetMessageDirection::ToClient, NetChannelType::Unreliable, SeatStateBody>,
                                           NetMessageBodyDesc<struct SeatSessionRecordMessage, 4, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, SeatRecordBody>,
                                           NetLimitedMessageDesc<NetMessageBodyDesc<struct SeatSessionVoiceMessage, 5, NetMessageDirection::ToServer, NetChannelType::Unreliable, SeatVoiceBody>, NetRequestLimit::kPerTick>,
                                           NetMessageBodyDesc<struct SeatSessionHeardMessage, 6, NetMessageDirection::ToClient, NetChannelType::Unreliable, SeatHeardBody>>;

        static constexpr int32 kMaxSeatCount = SeatWelcomeBody::kMaxSeatCount;
        static constexpr int32 kNoSeat       = SeatWelcomeBody::kNoSeat;
        static_assert( kNoSeat == RemoteSeat::kNoSeat, "the welcome body carries the seat table's value" );
        static constexpr int32   kMaxUnreliableState = 1000; ///< 넘으면 신뢰 채널(조각)로 보낸다. 머리까지 비신뢰 메시지 하나(1024 B)에 든다
        static constexpr uint32  kMaxQueuedActions   = 64;
        static constexpr uint32  kMaxQueuedVoice     = 128;   ///< 16 자리가 프레임 하나 동안 낸 패킷보다 넉넉하다
        static constexpr float32 kVoiceBurstBlocks   = 20.0f; ///< 한 자리가 몰아 보낼 수 있는 패킷(400 ms)
        static constexpr float32 kVoiceBlocksPerSec  = 60.0f; ///< 채우는 빠르기 — 실제 음성은 초당 50 패킷이라 그 위는 버린다
    };

    /** @brief 서버 쪽입니다. 자리를 나눠 주고 입력 · 행동 · 음성을 모읍니다. */
    class SW_GAME_API SeatSessionServer : public NetTableHandler<SeatSessionServer, SeatSessionMessage::Table, NetMessageDirection::ToServer>
    {
    public:
        SeatSessionServer();

        /** @brief @p firstRemoteSeat 부터 @p seatCount 앞까지를 접속한 연결에게 줍니다(앞자리는 호스트 몫). */
        void initialize( INetPeers* pPeers, int32 seatCount, int32 firstRemoteSeat );
        /** @brief 새 연결에 자리 알림과 레코드를 보내고, 다 나가지 않은 상태 · 레코드의 조각을 잇고, 지난 시간 @p deltaSeconds 만큼 음성 몫을 채웁니다(게임 스레드, 프레임마다). */
        void flush( float32 deltaSeconds );

        NetHandleResult receive( NetMessageKey<SeatSessionInputMessage>, const NetMessageContext& context, const SeatInput& body );
        NetHandleResult receive( NetMessageKey<SeatSessionActionMessage>, const NetMessageContext& context, const SeatActionBody& body );
        NetHandleResult receive( NetMessageKey<SeatSessionVoiceMessage>, const NetMessageContext& context, const SeatVoiceBody& body );
        void            onPeerEnteredWorld( int32 connectionID ) override;
        void            onPeerLeftWorld( int32 connectionID ) override;

        /** @brief 접속한 사람이 쥔 자리의 비트 마스크입니다. */
        uint32 getRemoteMask() const;
        /** @brief 자리 @p seat 을 쥔 연결입니다. 접속한 사람이 없으면 비어 있습니다. */
        optional<int32> findConnection( int32 seat ) const;
        /** @brief 자리 @p seat 의 마지막 입력입니다. 접속한 사람이 없으면 nullptr 입니다. */
        const SeatInput*      findInput( int32 seat ) const;
        vector<SeatAction>    takeActions();
        vector<SeatHeardBody> takeVoice();

        /** @brief 자리 @p seat 의 연결에 상태를 보냅니다. 뒤처진 연결은 아직 나가지 않은 옛 상태를 건너뛰고 새것을 받습니다. */
        void sendState( int32 seat, const vector<uint8>& bytes );
        /** @brief @p block 을 자리 @p listenerSeat 의 연결에 `block._gain` 세기로 넘깁니다. */
        void sendHeard( int32 listenerSeat, const SeatHeardBody& block );
        /** @brief 레코드 @p key 를 바뀌었으면 모두에게 보냅니다. */
        void publishRecord( uint32 key, const vector<uint8>& bytes );

    private:
        struct Peer : RemoteSeat
        {
            SeatInput _input{};
            uint32    _stateSequence{ 0 };
            uint32    _voiceSequence{ 0 }; ///< 마지막으로 받은 음성 순번
            uint32    _voiceEpoch{ 0 };    ///< 이 연결의 말하는 흐름 번호
            float32   _voiceBudget{ SeatSessionMessage::kVoiceBurstBlocks };
            uint8     _bNeedsWelcome{ SW_TRUE };
        };

        /** @brief 낸 레코드 하나입니다. 바이트는 받을 연결의 줄과 함께 듭니다. */
        struct Record
        {
            shared_ptr<const vector<uint8>> _pBytes{};
            uint32                          _key{ 0 };
        };

        /** @brief 신뢰 창이 비는 만큼 남은 조각을 보냅니다. */
        void flushPieces();
        bool sendStatePiece( int32 connectionID, NetStatePiece&& piece, NetChannelType channel );

    private:
        RemoteSeatTable<Peer> _peerTable;
        vector<SeatAction>    _listAction;
        vector<SeatHeardBody> _listVoice;
        vector<Record>        _listRecord;
        NetStateSendQueue     _stateQueue;  ///< 한 패킷에 들지 않는 상태
        NetStateSendQueue     _recordQueue; ///< 열쇠는 레코드의 `_key`
        NetMessageWriter      _writer;
        INetPeers*            _pPeers;
        uint32                _lastVoiceEpoch; ///< 들어온 연결마다 하나씩 올린다(0 은 호스트)
    };

    /** @brief 클라이언트 쪽입니다. */
    class SW_GAME_API SeatSessionClient : public NetTableHandler<SeatSessionClient, SeatSessionMessage::Table, NetMessageDirection::ToClient>
    {
    public:
        SeatSessionClient();

        void initialize( INetPeers* pPeers );

        NetHandleResult receive( NetMessageKey<SeatSessionWelcomeMessage>, const NetMessageContext& context, const SeatWelcomeBody& body );
        NetHandleResult receive( NetMessageKey<SeatSessionStateMessage>, const NetMessageContext& context, const SeatStateBody& body );
        NetHandleResult receive( NetMessageKey<SeatSessionRecordMessage>, const NetMessageContext& context, const SeatRecordBody& body );
        NetHandleResult receive( NetMessageKey<SeatSessionHeardMessage>, const NetMessageContext& context, const SeatHeardBody& body );
        void            onWorldOpened( uint32 generation ) override;

        /** @brief 받은 내 자리입니다. 아직 모르거나 구경 중이면 `kNoSeat` 입니다. */
        int32 getSeat() const { return _seat; }

        /** @brief 입력을 보냅니다. 이 입력의 차례를 돌려주고, 자리를 몰라 보내지 않았으면 0 입니다(@p input 의 `_sequence` 는 읽지 않습니다). */
        uint32 sendInput( const SeatInput& input );
        void   sendAction( uint32 action, int32 argument );
        void   sendVoice( const vector<uint8>& bytes );

        /** @brief 지난 호출 뒤에 새 상태가 왔으면 @p outBytes 에 옮기고 true 입니다. */
        [[nodiscard]] bool    takeState( vector<uint8>& outBytes );
        vector<SeatRecord>    takeRecords();
        vector<SeatHeardBody> takeHeard();

    private:
        void reset();

    private:
        vector<uint8>         _state;
        vector<SeatRecord>    _listRecord;
        vector<SeatHeardBody> _listHeard;
        NetStateAssembly      _stateAssembly;
        NetStateAssembly      _recordAssembly;
        NetMessageWriter      _writer;
        INetPeers*            _pPeers;
        int32                 _seat;
        uint32                _stateSequence;
        uint32                _inputSequence;
        uint32                _voiceSequence; ///< 내가 보낸 마지막 음성 순번
        uint8                 _bHasState;
    };
} // namespace sw
