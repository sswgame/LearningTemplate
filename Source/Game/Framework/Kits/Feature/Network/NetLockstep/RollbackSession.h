/**
 * @file RollbackSession.h
 * @brief 롤백 넷코드입니다. 상대 입력을 기다리지 않고 지난 입력 그대로 예측해 바로 진행하고, 진짜 입력이 다르게 오면 그 프레임으로 되감아 다시 시뮬레이션합니다.
 * @details 철권 7, 스트리트 파이터, GGPO 같은 격투 게임의 방식이다.
 *          내 입력은 몇 프레임(보통 1~2프레임) 지연해서 상대에게 미리 닿게 하고, 예측이 너무 앞서면(`_maxPrediction`) 멈춰서 기다린다.
 *          - 입력 확인: 메시지마다 "플레이어별로 빈틈없이 받은 다음 프레임" 을 싣는다.
 *            보내는 쪽은 모두가 확인한 다음 프레임부터 비신뢰로 입력을 싣는다. 잃은 입력은 확인이 올라올 때까지 다음 메시지가 다시 싣는다.
 *            그래서 연속 손실이 길어도 빈틈이 남지 않는다. 송신과 수신은 Core 의 `NetInputSendWindow` 와 `NetInputReceiveBuffer` 가 맡는다.
 *            이 두 클래스는 권위 서버 입력과 같은 부품이며 형식은 `kInputFormat` 이다.
 *          - 시간 동기: 메시지마다 내 프레임과 "상대들에 대한 내 이점" 을 싣는다. 이점은 받을 때의 내 프레임에서 상대가 알린 프레임을 뺀 값이다.
 *            (내 이점 − 상대가 알린 이점) / 2 가 `_maxFrameAdvantage` 를 넘으면 한 프레임 쉰다.
 *            앞서 가는 쪽이 기다리므로 예측과 되감기가 한쪽에 몰리지 않는다(GGPO frame advantage).
 *
 *          게임은 상태 저장, 상태 불러오기, 한 프레임 진행을 제공해야 한다. 같은 입력이면 같은 결과가 나와야 한다.
 *          쉬기와 되감기는 무엇을 언제 시뮬레이션할지만 바꾼다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Container/KeyedRingBuffer.h"
#include "Core/Container/vector.h"

#include "Engine/World/Scene/StateHashHistorySubsystem.h"

#include "Game/Framework/Kits/Feature/Network/NetLockstep/NetLockstepMessage.h"

#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Network/Replication/NetInputReceiveBuffer.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class INetPeers;

    /**
     * @class IRollbackGame
     * @brief 롤백이 호출하는 게임 쪽 인터페이스입니다. 같은 입력이면 같은 결과가 나와야 합니다.
     */
    class IRollbackGame
    {
    public:
        IRollbackGame()          = default;
        virtual ~IRollbackGame() = default;

        IRollbackGame( const IRollbackGame& )            = default;
        IRollbackGame& operator=( const IRollbackGame& ) = default;

        virtual void saveState( vector<uint8>& outStateBuffer )    = 0;
        virtual void loadState( const vector<uint8>& stateBuffer ) = 0;
        /** @brief 한 프레임을 진행합니다. 입력은 플레이어 순서입니다. @p bResimulating 이 true 이면 소리와 이펙트를 내지 않습니다. */
        virtual void advanceFrame( const vector<uint8>& listInput, bool bResimulating ) = 0;
    };

    /**
     * @brief 롤백 설정입니다. 범위는 칸의 `PROPERTY( Min · Max )` 이고, 벗어난 값은 `RollbackSession::initialize` 가 오류로 거절합니다(`ConfigRangeUtil`).
     * @details 예전에는 범위 안으로 조용히 맞췄다. 그러면 지연 20을 준 게임이 8로 돌면서도 아무도 몰랐다(폴백 금지 원칙).
     *          `Max` 는 `RollbackSession::kMaxInputDelay` · `kMaxPrediction` 상수 이름이라 세션의 상한과 어긋나지 않는다.
     */
    REFLECT()
    struct SW_KIT_API RollbackDesc
    {
        REFLECT_BODY();
        PROPERTY( Min = 0, Max = RollbackSession::kMaxInputDelay )
        int32 _inputDelay{ 2 }; ///< 내 입력을 이만큼 뒤 프레임에 적용한다(0 ~ `RollbackSession::kMaxInputDelay`)
        PROPERTY( Min = 1, Max = RollbackSession::kMaxPrediction )
        int32 _maxPrediction{ 8 }; ///< 확인된 상대 입력보다 이 프레임 수를 넘겨 앞서지 않는다(1 ~ `RollbackSession::kMaxPrediction`)
        PROPERTY( Min = 0 )
        int32 _maxFrameAdvantage{ 2 }; ///< 상대보다 이 프레임 수를 넘겨 앞서면 한 프레임 쉰다. 0이면 쉬지 않는다
        PROPERTY()
        uint32 _matchID{ 0 }; ///< 판 번호. 방 · 매치가 정해 모두에게 같은 값을 준다 — 비신뢰 채널이라 지난 판의 입력이 다음 판에 늦게 올 수 있다(GGPO 의 동기 난수 자리)
        PROPERTY()
        bool _bMatchFollowsWorld{ false }; ///< 판 번호가 서버 월드의 세대다(`NetMessageRouter::getWorldGeneration`) — 먼저 열려 옛 세대를 든 클라이언트가 새 세대를 받아 갈아 끼운다(`LockstepDesc` 와 같다)
        /**
         * @brief 서버가 나눠 보내는 프레임 상태 전체의 상한입니다. 서버는 넘는 상태를 보내지 않고 오류를 남기며, 클라이언트는 넘는 크기를 깨진 메시지로 봅니다(받는 메모리의 상한이다).
         * @details 기본값은 상태가 기록(`RollbackSession::kHistorySize` 프레임, 60 Hz 에서 2.1 초) 안에 닿는 크기다 — 기본 송신 상한(초당 100 KB)에서 128 KB 는 1.3 초 걸린다. 기록보다 늦은 상태는 고칠 프레임이 없다.
         */
        PROPERTY( Min = 1, Max = RollbackSession::kMaxHostStateLimit )
        int32 _maxHostStateBytes{ 128 * 1024 };
    };

    /**
     * @class RollbackSession
     * @brief 롤백 세션입니다. 입력 하나는 1바이트(버튼 비트)이며 격투 게임 입력에 충분합니다.
     * @details 플레이어 번호는 서버가 0이고, 클라이언트는 연결 id + 1이다.
     *          망은 스타 토폴로지이다. 서버가 클라이언트의 메시지를 다른 클라이언트에 그대로 다시 보내며, 확인과 이점도 함께 전달된다.
     */
    REFLECT( DevReflect )
    class SW_KIT_API RollbackSession : public NetTableHandler<RollbackSession, NetLockstepMessage::Table, NetMessageDirection::Both>
    {
    public:
        REFLECT_BODY( DevReflect );

        static constexpr int32 kHistorySize = 128;
        /** @brief 받는 입력 프레임 창 [지금 − 창, 지금 + 창) 이자 메시지 하나에 싣는 입력의 상한입니다. 창 밖 입력은 링 버퍼 슬롯을 덮어쓰지 않게 버립니다. */
        static constexpr int32 kFrameWindow = RollbackInputBody::kFrameWindow;
        static_assert( kFrameWindow * 2 == kHistorySize, "the frame window must fill the ring from both sides" );
        static constexpr int32 kMaxPrediction     = 16;
        static constexpr int32 kMaxInputDelay     = 8;
        static constexpr int32 kStateInterval     = 60;          ///< 서버가 확정 상태를 보내는 간격(프레임). 앞 상태를 다 보내기 전에는 새로 시작하지 않는다
        static constexpr int32 kMaxHostStateLimit = 1024 * 1024; ///< `RollbackDesc::_maxHostStateBytes` 의 상한
        /** @brief 롤백 입력 한 프레임의 크기 규칙입니다(버튼 1바이트). */
        static constexpr NetInputFormat kInputFormat{ 1, 1 };
        // 확인되지 않은 내 입력은 (예측 + 지연) × 2 + 1 프레임을 넘지 않는다. 메시지 하나와 받는 창 안에 들어야 다시 보낼 수 있기 때문이다.
        static_assert( 2 * ( kMaxPrediction + kMaxInputDelay ) + 1 < kFrameWindow, "unacknowledged inputs must fit one message and the receive window" );

        RollbackSession();

        // 해시 줄 제공자(`_stateHashChannel`)가 이 객체를 참조로 든다 — 옮기면 옛 주소를 가리킨다.
        RollbackSession( const RollbackSession& )            = delete;
        RollbackSession& operator=( const RollbackSession& ) = delete;

        /**
         * @brief 세션을 시작합니다. 게임이 없거나, 플레이어 수가 1 ~ `RollbackInputBody::kMaxPlayers` 밖이거나, 내 번호가 범위 밖이거나, 설정이 범위 밖이면 오류를 남기고 false 를 반환합니다.
         * @details 실패한 세션은 시작하지 않은 것과 같다. `advanceFrame` 이 false 를 반환한다.
         */
        [[nodiscard]] bool initialize( INetPeers* pHost, IRollbackGame* pGame, int32 playerCount, int32 localPlayer, const RollbackDesc& settings );
        /** @brief 이번 프레임의 내 입력을 넣고 한 프레임 진행합니다. 필요하면 먼저 되감습니다. 너무 앞서 멈췄거나 시간 동기로 쉬었으면 false 를 반환합니다. */
        bool advanceFrame( uint8 localInput );
        /**
         * @brief 진단용 — 마지막 확정 프레임을 내 입력의 @p inputMask 비트만 뒤집어 다시 돌려, 이 프로세스의 상태를 상대와 일부러 갈라놓습니다(서버 정정을 테스트한다).
         * @details 확정된 프레임은 다시 되감지 않으므로 갈라진 상태가 예측 정정에 지워지지 않는다. 뒤집은 입력이 상태를 바꾸지 못했거나 확정된 기록이 없으면 그대로 두고 false 입니다.
         */
        [[nodiscard]] bool corruptConfirmedFrame( uint8 inputMask );
        /** @brief 롤백 입력을 받습니다(표의 메시지). 같은 영역의 락스텝 메시지는 `LockstepSession` 이 받는다. */
        NetHandleResult receive( NetMessageKey<NetLockstepRollbackInputMessage>, const NetMessageContext& context, const RollbackInputBody& body );
        /** @brief 서버의 확정 상태 조각을 받아 모읍니다(표의 메시지). 앞 조각과 이어지지 않거나 크기가 맞지 않으면 깨진 메시지입니다. */
        NetHandleResult receive( NetMessageKey<NetLockstepRollbackStateMessage>, const NetMessageContext& context, const RollbackStateBody& body );
        /** @brief 서버 월드의 세대를 받았습니다. `_bMatchFollowsWorld` 인 세션이 아직 한 프레임도 못 냈으면 판 번호를 그 세대로 바꿉니다(보낼 입력은 번호만 바꿔 다시 실린다). */
        void onWorldOpened( uint32 generation ) override;

        uint32 getMatchID() const { return _settings._matchID; }
        int32  getFrame() const { return _frame; }
        /** @brief 모든 플레이어의 입력이 확인된 마지막 프레임입니다. 그 이전 프레임은 다시 바뀌지 않습니다. */
        int32 getConfirmedFrame() const;
        /** @brief 해시 이력에 등록할 제공자입니다(`trySampleStateHash` 로 넘긴다). 이 세션과 수명이 같습니다. */
        const IStateHashProvider& getStateHashProvider() const { return _stateHashChannel; }

    private:
        /** @brief 세션의 `trySampleStateHash` 를 해시 이력의 제공자로 내보입니다. 세션이 멤버로 들어 수명이 같다. */
        class StateHashChannel final : public IStateHashProvider
        {
        public:
            explicit StateHashChannel( const RollbackSession& session )
                : _session{ session }
            {
            }

            [[nodiscard]] bool trySampleStateHash( uint64 hostTick, StateHashSample& outSample ) const override { return _session.trySampleStateHash( hostTick, outSample ); }

        private:
            const RollbackSession& _session;
        };

        struct FrameRecord
        {
            vector<uint8> _listState{}; ///< 이 프레임을 시작하기 전 상태
            vector<uint8> _listInput{}; ///< 이 프레임에 쓴 입력. 플레이어 순서이다
        };

        /** @brief 상대 하나에게서 받은 정보입니다. */
        struct PeerState
        {
            int32  _ackedLocalFrame{ constant::InvalidIndex::kInt32 }; ///< 그 상대가 빈틈없이 받은 내 입력의 마지막 프레임. 그다음 프레임부터 보낸다
            int32  _reportedFrame{ constant::InvalidIndex::kInt32 };   ///< 그 상대가 알린 자기 프레임 중 가장 새로운 것. -1이면 아직 못 받았다
            int32  _localAdvantage{ 0 };                               ///< 그 알림을 받을 때의 내 프레임에서 알린 프레임을 뺀 값
            int32  _remoteAdvantage{ 0 };                              ///< 그 상대가 알린, 나에 대한 상대의 이점
            size_t _sentStateBytes{ 0 };                               ///< 서버 - 보내는 중인 확정 상태(`_listHostState`)를 그 상대에게 어디까지 보냈는가
        };

        void receiveInput( int32 player, int32 frame, uint8 input );
        /** @brief 새로 받은 입력이 이미 예측으로 진행한 프레임의 입력과 다르면 그 프레임을 되감을 프레임으로 기록합니다. */
        void markMisprediction( int32 player, int32 frame, uint8 input );
        /** @brief 프레임이 바뀔 때마다 받는 창을 [지금 − `kFrameWindow`, 지금 + `kFrameWindow`) 로 옮깁니다. */
        void moveReceiveWindows();
        /** @brief 그 플레이어의 입력을 빈틈없이 받은 마지막 프레임입니다. 아직 받지 못했으면 -1 입니다. */
        int32 getConfirmedInputFrame( int32 player ) const;
        uint8 predictInput( int32 player, int32 frame ) const;
        void  sendLocalInputs();
        void  rollbackTo( int32 frame );
        /** @brief 서버 - `kStateInterval` 프레임마다 확정된 프레임의 상태를 조각으로 나눠 상대마다 프레임에 하나씩 보냅니다. 판정의 정본은 서버입니다. */
        void sendHostState();
        /** @brief 서버 - 보낼 때가 된 확정 상태를 `_listHostState` 에 잡아 둡니다. 보낼 것이 없거나 상한을 넘으면 false 입니다. */
        [[nodiscard]] bool beginHostState();
        /** @brief 서버 - 플레이어 @p player 에게 다음 조각을 보냅니다. 신뢰 창이 찼으면 그대로 두어 다음 프레임이 다시 보냅니다. */
        void sendHostStatePiece( int32 player );
        /** @brief 크기 @p stateBytes 인 상태의 @p offset 에서 시작하는 조각의 바이트 수입니다. 두 쪽이 같은 설정으로 셈합니다. */
        static size_t computePieceBytes( size_t stateBytes, size_t offset );
        /** @brief 클라이언트 - 서버의 확정 상태와 다르면 그 상태를 받아 그 프레임부터 다시 돌립니다. */
        void applyHostState();
        /** @brief 가장 뒤처진 상대보다 앞선 프레임 수의 추정값입니다. (내 이점 − 상대 이점) / 2 의 최댓값이며, 알림을 받은 상대가 없으면 0입니다. */
        int32 computeFrameLead() const;
        /**
         * @brief 확인된 프레임 시작 전의 게임 상태 바이트(`IRollbackGame::saveState`)를 접은 해시를 틱 = 그 프레임 번호로 돌려줍니다(해시 이력의 줄 `rollback`).
         * @details 예측 중인 현재 상태는 상대 입력이 오면 바뀌므로 남기지 않는다 — 확인된 프레임의 상태는 두 쪽에서 같아야 하고, 두 쪽의 이력을 프레임 번호로 견주면 처음 갈린 프레임이 나온다.
         *          게임이 `StateHashHistorySubsystem::registerChannel( "rollback", &session.getStateHashProvider() )` 로 등록한다. 시작 전이거나 확인된 프레임이 기록 밖이면 false 입니다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool trySampleStateHash( uint64 hostTick, StateHashSample& outSample ) const;

    private:
        KeyedRingBuffer<FrameRecord>  _listRecord;  ///< 프레임마다 시작 전 상태와 쓴 입력. 최근 `kHistorySize` 프레임만 보관하며 이것이 되감기 한도이다
        vector<NetInputReceiveBuffer> _listReceive; ///< 플레이어마다 받은 입력(내 것 포함). 빈틈없이 받은 다음 프레임이 확인 프레임이다
        vector<PeerState>             _listPeer;    ///< 플레이어 순서이다. 내 항목은 쓰지 않는다
        NetInputSendWindow            _sendWindow;  ///< 내 입력. 모두가 확인한 다음 프레임부터 싣는다
        RollbackDesc                  _settings;
        uint8                         _bStateTooLargeReported : 1; ///< 서버 - 상한을 넘는 상태를 이 판에서 한 번 알렸다
        [[maybe_unused]] uint8        _reserved               : 7;
        INetPeers*                    _pHost;
        IRollbackGame*                _pGame;
        int32                         _playerCount;
        int32                         _localPlayer;
        int32                         _frame;
        int32                         _pendingRollbackFrame; ///< 예측이 틀린 가장 이른 프레임. 없으면 -1이다
        PROPERTY( NoSave )
        SW_DEV_MEMBER( DevCounter )
        _rollbackCount;
        PROPERTY( NoSave )
        int32            _stallCount;
        NetMessageWriter _messageWriter;    ///< 보낼 메시지. 버퍼를 재사용한다
        StateHashChannel _stateHashChannel; ///< 해시 줄 `rollback` 의 제공자(`getStateHashProvider`)
        vector<uint8>    _listHostState;    ///< 오가는 중인 확정 상태. 서버는 보내는 상태 전체, 클라이언트는 지금까지 모은 조각이다
        vector<uint8>    _listHostBaseline; ///< 다 오간 마지막 확정 상태. 다음 상태의 조각이 여기서 바뀐 것만 싣는다 — 모든 상대에게 다 보낸 뒤에만 바뀌어 두 쪽이 같다
        uint32           _hostStateBytes;   ///< 클라이언트 - 모으는 중인 상태의 전체 크기
        int32            _movingStateFrame; ///< 오가는 중인 상태의 프레임. 없으면 -1이다
        int32            _hostStateFrame;   ///< 클라이언트 - 다 받았지만 아직 견주지 않은 상태(`_listHostBaseline`)의 프레임. 없으면 -1이다
        int32            _sentStateFrame;   ///< 서버 - 마지막으로 보내기 시작한 확정 상태의 프레임
        PROPERTY( NoSave )
        SW_DEV_MEMBER( DevCounter )
        _correctionCount;
    };
} // namespace sw
