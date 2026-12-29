/**
 * @file SeatSessionMessage.h
 * @brief 자리(seat) 기반 소규모 여러 사람 플레이의 전송 규약입니다. 서버 권위이고, 클라이언트는 입력 · 행동 · 음성만 보내고 자기에게 허용된 상태만 받습니다.
 * @details 접속한 연결은 빈 자리를 하나 받는다(없으면 구경만 한다). 상태는 연결마다 따로 만들어 보내므로 숨은 정보가 선에 실리지 않는다.
 *          - 입력(걸음 · 조준 · 누른 버튼)은 비신뢰 · 최신 값만, 한 번뿐인 행동(투표 · 처치)은 신뢰 순서다.
 *          - 상태는 순번이 붙은 전체 스냅샷이고 한 패킷에 들면 비신뢰, 넘으면 신뢰 조각이다. 낡은 순번은 버린다.
 *          - 레코드(붓칠처럼 가끔 바뀌는 큰 값)는 바뀔 때만 신뢰로 보내고, 늦게 들어온 연결에는 전부 보낸다.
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

#include "Engine/Network/Session/NetMessageBodyCodec.h"

#include "Foundation/Compression/VoiceChatFormat.h"
#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Network/NetProtocol.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class INetPeers;

    /** @brief 선 형식의 상한입니다. 본문 형식(`PROPERTY( MaxCount )`)과 `SeatSessionMessage` 가 함께 쓴다. */
    struct SeatSessionLimit
    {
        static constexpr int32 kMaxSeatCount   = 16;
        static constexpr int32 kLastSeat       = kMaxSeatCount - 1;
        static constexpr int32 kNoSeat         = -1;
        static constexpr int32 kMaxStateBytes  = 4096;
        static constexpr int32 kMaxRecordBytes = 4096;
    };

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

    /** @brief 음성 패킷(Opus) 하나입니다. 받은 쪽에서 `_seat` 는 말한 자리입니다. */
    struct SeatVoiceBlock
    {
        vector<uint8> _bytes{};
        float32       _gain{ 1.0f };
        int32         _seat{ 0 };
        uint32        _epoch{ 0 };    ///< 말한 흐름 — 바뀌면 순번이 처음부터다
        uint32        _sequence{ 0 }; ///< 흐름 안의 패킷 순번(1 부터)
    };

    /** @brief 바뀔 때만 보내는 값 하나이고, 그대로 레코드 메시지의 본문입니다. */
    REFLECT()
    struct SeatRecord
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = SeatSessionLimit::kMaxRecordBytes, Min = 0, Max = 255 )
        vector<uint8> _bytes{};
        PROPERTY()
        uint32 _key{ 0 };
    };

    /** @brief 자리 알림 본문입니다. 빈 자리가 없으면 `SeatSessionMessage::kNoSeat` 이다. */
    REFLECT()
    struct SeatWelcomeBody
    {
        REFLECT_BODY();
        PROPERTY( Min = SeatSessionLimit::kNoSeat, Max = SeatSessionLimit::kLastSeat )
        int32 _seat{ SeatSessionLimit::kNoSeat };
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
        uint32 _sequence{ 0 };
        PROPERTY( MaxCount = SeatSessionLimit::kMaxStateBytes, Min = 0, Max = 255 )
        vector<uint8> _bytes{};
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

    /** @brief 서버가 넘기는 음성 패킷 본문입니다. */
    REFLECT()
    struct SeatHeardBody
    {
        REFLECT_BODY();
        PROPERTY( Min = 0, Max = SeatSessionLimit::kLastSeat )
        int32 _seat{ 0 }; ///< 말한 자리
        PROPERTY()
        uint32 _epoch{ 0 };
        PROPERTY()
        uint32 _sequence{ 0 };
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
                                           NetMessageBodyDesc<struct SeatSessionRecordMessage, 4, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, SeatRecord>,
                                           NetLimitedMessageDesc<NetMessageBodyDesc<struct SeatSessionVoiceMessage, 5, NetMessageDirection::ToServer, NetChannelType::Unreliable, SeatVoiceBody>, NetRequestLimit::kPerTick>,
                                           NetMessageBodyDesc<struct SeatSessionHeardMessage, 6, NetMessageDirection::ToClient, NetChannelType::Unreliable, SeatHeardBody>>;

        static constexpr int32   kMaxSeatCount       = SeatSessionLimit::kMaxSeatCount;
        static constexpr int32   kNoSeat             = SeatSessionLimit::kNoSeat;
        static constexpr int32   kMaxStateBytes      = SeatSessionLimit::kMaxStateBytes;
        static constexpr int32   kMaxRecordBytes     = SeatSessionLimit::kMaxRecordBytes;
        static constexpr int32   kMaxUnreliableState = 1000; ///< 넘으면 신뢰 채널(조각)로 보낸다
        static constexpr uint32  kMaxQueuedActions   = 64;
        static constexpr uint32  kMaxQueuedVoice     = 128;   ///< 16 자리가 프레임 하나 동안 낸 패킷보다 넉넉하다
        static constexpr float32 kVoiceBurstBlocks   = 20.0f; ///< 한 자리가 몰아 보낼 수 있는 패킷(400 ms)
        static constexpr float32 kVoiceBlocksPerSec  = 60.0f; ///< 채우는 빠르기 — 실제 음성은 초당 50 패킷이라 그 위는 버린다
        static constexpr uint32  kMaxRecordKeys      = 80;    ///< 숨바꼭질이 65 개를 쓴다(몸 64 + 소품 목록 1)
    };

    /** @brief 서버 쪽입니다. 자리를 나눠 주고 입력 · 행동 · 음성을 모읍니다. */
    class SW_GAME_API SeatSessionServer : public NetTableHandler<SeatSessionServer, SeatSessionMessage::Table, NetMessageDirection::ToServer>
    {
    public:
        SeatSessionServer();

        /** @brief @p firstRemoteSeat 부터 @p seatCount 앞까지를 접속한 연결에게 줍니다(앞자리는 호스트 몫). */
        void initialize( INetPeers* pPeers, int32 seatCount, int32 firstRemoteSeat );
        /** @brief 새 연결에 자리 알림과 레코드를 보내고, 지난 시간 @p deltaSeconds 만큼 음성 몫을 채웁니다(게임 스레드, 프레임마다). */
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
        const SeatInput*       findInput( int32 seat ) const;
        vector<SeatAction>     takeActions();
        vector<SeatVoiceBlock> takeVoice();

        /** @brief 자리 @p seat 의 연결에 상태를 보냅니다. 상한을 넘으면 false 입니다. */
        [[nodiscard]] bool sendState( int32 seat, const vector<uint8>& bytes );
        /** @brief @p block 을 자리 @p listenerSeat 의 연결에 `block._gain` 세기로 넘깁니다. */
        void sendHeard( int32 listenerSeat, const SeatVoiceBlock& block );
        /** @brief 레코드 @p key 를 바뀌었으면 모두에게 보냅니다. */
        void publishRecord( uint32 key, const vector<uint8>& bytes );

    private:
        struct Peer
        {
            SeatInput _input{};
            int32     _connectionID{ 0 };
            int32     _seat{ SeatSessionMessage::kNoSeat };
            uint32    _stateSequence{ 0 };
            uint32    _voiceSequence{ 0 }; ///< 마지막으로 받은 음성 순번
            uint32    _voiceEpoch{ 0 };    ///< 이 연결의 말하는 흐름 번호
            float32   _voiceBudget{ SeatSessionMessage::kVoiceBurstBlocks };
            uint8     _bNeedsWelcome{ SW_TRUE };
        };

        Peer*       findPeerByConnection( int32 connectionID );
        const Peer* findPeerBySeat( int32 seat ) const;
        void        sendRecord( int32 connectionID, const SeatRecord& record );

    private:
        vector<Peer>           _listPeer;
        vector<SeatAction>     _listAction;
        vector<SeatVoiceBlock> _listVoice;
        vector<SeatRecord>     _listRecord;
        NetMessageWriter       _writer;
        INetPeers*             _pPeers;
        int32                  _seatCount;
        int32                  _firstRemoteSeat;
        uint32                 _lastVoiceEpoch; ///< 들어온 연결마다 하나씩 올린다(0 은 호스트)
    };

    /** @brief 클라이언트 쪽입니다. */
    class SW_GAME_API SeatSessionClient : public NetTableHandler<SeatSessionClient, SeatSessionMessage::Table, NetMessageDirection::ToClient>
    {
    public:
        SeatSessionClient();

        void initialize( INetPeers* pPeers );

        NetHandleResult receive( NetMessageKey<SeatSessionWelcomeMessage>, const NetMessageContext& context, const SeatWelcomeBody& body );
        NetHandleResult receive( NetMessageKey<SeatSessionStateMessage>, const NetMessageContext& context, const SeatStateBody& body );
        NetHandleResult receive( NetMessageKey<SeatSessionRecordMessage>, const NetMessageContext& context, const SeatRecord& body );
        NetHandleResult receive( NetMessageKey<SeatSessionHeardMessage>, const NetMessageContext& context, const SeatHeardBody& body );
        void            onWorldOpened( uint32 generation ) override;

        /** @brief 받은 내 자리입니다. 아직 모르거나 구경 중이면 `kNoSeat` 입니다. */
        int32 getSeat() const { return _seat; }

        /** @brief 입력을 보냅니다. 이 입력의 차례를 돌려주고, 자리를 몰라 보내지 않았으면 0 입니다(@p input 의 `_sequence` 는 읽지 않습니다). */
        uint32 sendInput( const SeatInput& input );
        void   sendAction( uint32 action, int32 argument );
        void   sendVoice( const vector<uint8>& bytes );

        /** @brief 지난 호출 뒤에 새 상태가 왔으면 @p outBytes 에 옮기고 true 입니다. */
        [[nodiscard]] bool     takeState( vector<uint8>& outBytes );
        vector<SeatRecord>     takeRecords();
        vector<SeatVoiceBlock> takeHeard();

    private:
        void reset();

    private:
        vector<uint8>          _state;
        vector<SeatRecord>     _listRecord;
        vector<SeatVoiceBlock> _listHeard;
        NetMessageWriter       _writer;
        INetPeers*             _pPeers;
        int32                  _seat;
        uint32                 _stateSequence;
        uint32                 _inputSequence;
        uint32                 _voiceSequence; ///< 내가 보낸 마지막 음성 순번
        uint8                  _bHasState;
    };
} // namespace sw
