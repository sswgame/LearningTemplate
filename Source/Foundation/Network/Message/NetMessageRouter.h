/**
 * @file NetMessageRouter.h
 * @brief 엔드포인트가 받은 메시지를 종류(첫 바이트)마다 맡은 처리기 하나에게 나눠 주는 라우터를 정의합니다.
 * @details 네트워크 키트(`Game_Net*`)와 게임은 모두 "종류 바이트 + 비트 본문" 형식의 메시지를 주고받는다. 받은 메시지는 라우터가 종류마다 맡은 처리기 하나에게(영역과 종류 마스크로) 나눠 준다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Time/Duration.h"
#include "Core/Time/IClock.h"
#include "Core/Time/TimePoint.h"
#include "Core/Time/TimeSeconds.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/NetConnectionState.h"
#include "Foundation/Network/NetProtocol.h"
#include "Foundation/Network/Replication/NetClock.h"
#include "Foundation/Reflection/ReflectionMacros.h"

#include <utility>

namespace sw
{
    class Subscription;

    /**
     * @class NetMessageRouter
     * @brief 받은 메시지를 종류(첫 바이트)마다 맡은 처리기 하나에게 바로 전달합니다(종류 256개짜리 테이블). 연결 사건은 메시지보다 먼저 모든 처리기에 알립니다.
     *        영역마다 쓰는 메시지 표의 판을 상대와 맞춰 보고, 다르면 그 연결을 끊습니다(아래 "판 맞춤").
     * @details 판 맞춤: 키트 처리기는 접속한 뒤에 등록되므로(게임이 링크를 세우는 첫 틱) 접속 핸드셰이크 판(`NetEndpointDesc::_wireVersion`)에 섞을 수 없다.
     *          그래서 라우터가 맡는다 — 처리기의 판(`INetMessageHandler::getWireVersion`, 순수 가상)을 연결이 열릴 때와 등록이 바뀐 다음 `poll` 에서 상대 모두에게
     *          알리고(`NetRouterMessage::WireVersion`), 상대가 알린 판은 연결마다 들고 있다가 양쪽이 같은 영역을 쓰면 견준다. 다르면 오류를 남기고 그 연결을 끊고,
     *          같은 `poll` 안의 그 연결 메시지는 처리기에 넘기지 않는다. 상대가 아직 등록하지 않은 영역은 견주지 않는다(뒤에 등록하면 그때 알려 온다).
     *          한 영역의 표는 세션이 닫힐 때까지 처음 단 것 하나다. 처리기를 뗀 뒤에 다른 표를 달아도 거절한다 — 씬을 넘으며 표를 바꿔 달면 두 쪽이 다른 표를 든 순간에
     *          판 맞춤이 연결을 끊었다. 상대가 붙어 있을 때만 드러나던 것을 혼자 돌려도 등록에서 지게 한다. 본문을 바꿔 다시 읽은 모듈도 세션을 다시 열어야 단다.
     *          게임이 표 판을 손으로 섞던 방식(`NetWireVersion::combine`)은 빠뜨릴 수 있었다 — 섞는 게임이 하나도 없었다.
     * @details - 보류: 처리기가 아직 처리할 수 없는 메시지(대상이 서지 않았다 — `NotReady`)와, 처리기가 아직 없는 신뢰 메시지(씬을 읽는 중)는 버리지 않고 상한(연결마다
     *            개수 · 바이트, 종류마다 시간) 안에서 들고 있다가 `poll` 마다 온 순서대로 다시 준다. 시한 · 상한을 넘거나 월드가 바뀌면 버리고, 보류를 선언한 종류면 보낸 쪽에 알린다
     *            (`onMessageDeliveryFailed`). 유니티 NGO `DeferredMessageManager`(스폰 앞에 온 RPC, `SpawnTimeout`) · 언리얼 GUID 대기 큐 자리 — 시한 뒤 조용히 버리는 것만 다르다.
     *          - 처리기는 빌려 쓴다. 등록은 `registerHandler` 가 돌려주는 구독(`Subscription`)이 소유한다 — 처리기와 같은 수명의 객체(보통 처리기를 가진 쪽)가 들고,
     *            구독이 사라지면 처리기가 빠진다. 라우터가 먼저 사라지거나 세션이 닫히면(`closeSession`) 구독은 무효가 된다. 한 종류를 둘이 맡으려 하면 나중 것을 받지 않는다(빈 구독).
     *          - `poll` 는 엔드포인트에서 사건과 메시지를 잠금 한 번에 꺼내(`INetPeers::pollInbound` — 엔드포인트 하나든 포트 샤드 묶음이든) 잠금 밖에서 나눠 준다. 처리기는 그 안에서 보내도 된다.
     *          - 깨진 메시지(처리기가 Malformed 를 반환)는 세고 버린다.
     *          - 등록과 구독의 해제는 `poll` 를 부르는 스레드에서 한다(구독 목록에 잠금이 없다).
     * @code
     *     _replicationSubscription = router.registerHandler( &replicationServer );
     *     _gameSubscription        = router.registerHandler( &gameMessages );     // kGame..kGame + 0x0F
     *     router.poll( host, &listUnhandled );                                    // 매 틱 host.update 뒤
     * @endcode
     */
    REFLECT( DevReflect )
    class SW_API NetMessageRouter
    {
    public:
        /** @brief 처리기가 없는 메시지입니다. */
        struct ReceivedMessage
        {
            SecretBuffer   _buffer{}; ///< 복호한 메시지 사본 — 사라질 때 지운다
            int32          _connectionID{ constant::InvalidIndex::kInt32 };
            NetChannelType _channel{ NetChannelType::ReliableOrdered };
        };

        REFLECT_BODY( DevReflect );
        static constexpr int32 kTypeCount = NetMessageTypeStatsTable::kTypeCount;
        /** @brief 연결 하나가 보류 줄에 둘 수 있는 메시지 수 · 바이트입니다. 넘는 것은 전하지 못한 것이다(상대가 줄을 끝없이 늘리지 못한다). */
        static constexpr int32 kMaxHeldMessages = 64;
        static constexpr int32 kMaxHeldBytes    = 128 * 1024;
        /** @brief 연결 하나가 `kPresenceSpan` 안에 알릴 수 있는 월드 들고 남의 수입니다. 넘으면 끊는다 — 들어올 때마다 서버가 월드 상태를 처음부터 보낸다. */
        static constexpr int32    kMaxPresencePerSpan = 16;
        static constexpr Duration kPresenceSpan       = Duration::fromSeconds( 10 );
        /** @brief 처리기가 아직 없는 신뢰 메시지를 기다리는 시간입니다 — 씬을 읽고 처리기를 다는 동안이다. */
        static constexpr Duration kMissingHandlerHold = Duration::fromSeconds( 10 );
        /**
         * @brief 서버가 한 연결에게서 `poll` 한 번에 받는, 처리기가 없는 종류(`kFramework` 이상)의 신뢰 메시지 상한이자 라우터 종류(`NetMessageRange::isRouterType`) 메시지의 상한입니다.
         *        넘으면 신뢰 메시지는 끊고 비신뢰는 버린다.
         * @details 종류마다 상한을 적을 처리기가 없어 연결마다 칸 하나씩(처리기 없는 종류 · 라우터 종류)으로 센다. 값은 신뢰 창(`NetRequestLimit::kCommand`)이라 정상 연결은 닿지 않는다.
         */
        static constexpr uint32 kMissingHandlerMaxPerPoll = 256;
        /** @brief 서버 시계를 알리는 간격(서버 틱)입니다 — 0.1 초. 언리얼 `ServerWorldTimeSecondsUpdateFrequency` 의 기본과 같다. */
        static constexpr uint32 kClockSendTicks = 6;

        NetMessageRouter();

        /** @brief 보류 시한의 시계를 바꿉니다(기본은 실제 단조 시계). 테스트 · 하니스가 실행 속도와 무관하게 돌린다. 빌린 시계는 라우터보다 오래 살아야 합니다. */
        void setClock( ClockReference clock ) { _clock = clock; }

        NetMessageRouter( const NetMessageRouter& )            = delete;
        NetMessageRouter& operator=( const NetMessageRouter& ) = delete;

        /**
         * @brief 처리기를 등록하고 그 등록을 소유하는 구독을 반환합니다. 구독이 사라지면 처리기가 빠집니다.
         * @details 맡으려는 종류 중 하나라도 이미 맡은 처리기가 있거나(같은 처리기를 다시 달아도 자기 종류와 겹친다), @p pHandler 가 nullptr 이면 통째로 받지 않고
         *          오류를 남긴 뒤 빈 구독(`isActive` 가 false)을 반환합니다(일부만 등록된 처리기는 없습니다). 영역이 겹친 게임은 빈 구독을 기동 실패로 다룬다.
         *          키트는 자기 영역(`NetKitMessageRange`)을 쓰고, 게임 처리기 여럿은 영역 안에서 서로 다른 마스크를 쓴다.
         */
        [[nodiscard]] Subscription registerHandler( INetMessageHandler* pHandler );
        /**
         * @brief 이 라우터를 쓰던 세션이 닫혔습니다 — 등록을 모두 풀고(들고 있던 구독은 무효가 된다) 상대마다 들던 판을 잊으며, 세션 번호를 올립니다.
         * @details 라우터를 여러 세션에 다시 쓰는 주인(`NetSessionSubsystem`)이 닫을 때 부른다 — 처리기를 쥔 쪽이 푸는 것을 잊어도 다음 세션의 메시지 · 사건을 받지 않고,
         *          다음 세션의 처리기가 "이미 맡은 종류" 로 거절되지 않는다. 링크(`SceneNetContext`)는 세션 번호로 닫힌 세션을 가려낸다.
         */
        void closeSession();
        /** @brief 지금 세션의 번호입니다(`closeSession` 마다 는다). 번호가 다르면 닫힌 세션의 것이다. */
        uint32 getSessionSerial() const { return _sessionSerial; }
        /**
         * @brief 서버가 새 월드(씬)를 열었습니다 — 세대를 하나 올리고 연결된 모두에게 알립니다(뒤에 붙는 연결은 열릴 때 받는다).
         * @details 오브젝트 번호는 씬마다 다시 매겨진다(씬 번호는 이름 해시라 다음 씬의 같은 이름과 겹친다). 번호를 실은 메시지는 이 세대를 함께 싣고 다르면 버린다
         *          (`SceneNetContextSubsystem::getWorldGeneration`). 유니티 NGO 처럼 번호를 다시 쓰지 않는 길은 양쪽이 이름으로 따로 내는 씬 번호를 덮지 못해, 언리얼이 레벨 이동마다 NetGUID 를
         *          새로 짜는 것처럼 서버가 정하는 세대로 가른다. 양쪽이 따로 세면 클라이언트 혼자 씬을 다시 여는 때 어긋난다.
         */
        void openWorld( INetPeers& peers, uint64 sceneID );
        /**
         * @brief 클라이언트가 씬 @p sceneID 를 세웠습니다(`SceneNetContextSubsystem::link`). 서버가 알린 월드의 씬이면 그 세대가 이쪽 월드의 세대가 되고 서버에 들어왔다고 알립니다.
         * @details 부르기 전에는 어느 월드에도 들지 않는다 — 서버의 월드가 문서 없는 월드(0)여도 같다.
         *          서버가 먼저 새 씬을 열면 그 메시지는 앞 씬의 오브젝트에 닿으면 안 된다 — 이쪽 씬이 다르면 세대는 0 이고, 서버는 들어온 연결에만 월드 범위 메시지를 보낸다.
         *          같은 씬을 다시 여는 것(재대결)은 씬 번호로 가를 수 없어 알림이 온 때 바뀐다.
         */
        void setLocalScene( INetPeers& peers, uint64 sceneID );
        /** @brief 월드를 올린 횟수입니다(`openWorld` · `setLocalScene`). 같은 라우터에 나중에 올라온 씬이 있는지 가른다. */
        uint32 getWorldLinkSerial() const { return _world.getLinkSerial(); }
        /** @brief 이쪽 월드의 세대입니다. 서버는 자기가 연 것, 클라이언트는 서버에게 받았고 이쪽 씬이 그 씬인 것이다. 아직 없거나 씬이 다르면 0. */
        uint8 getWorldGeneration() const { return _world.getGeneration(); }
        /** @brief 세대 @p generation 이 이쪽 월드보다 뒤(아직 서지 않은 월드)면 true 입니다. 월드를 손으로 싣는 원격 호출만 묻는다(월드 범위 표의 메시지는 같은 월드에만 나간다). */
        bool isLaterWorld( uint8 generation ) const;
        /**
         * @brief 이쪽 월드의 서버 시계를 프레임에 한 번 흘립니다(`SceneNetContextSubsystem::update`). 서버면 `kClockSendTicks` 마다 연결된 모두에게 알립니다.
         * @details 시계는 월드 세대와 수명이 같다 — 새 월드 · 새 연결이면 처음부터다.
         */
        void advanceWorldClock( INetPeers& peers, GameSeconds frameTime );
        /** @brief 이쪽 월드의 서버 시계입니다. 서버 틱을 실은 메시지를 받은 키트는 `observe` 로 알린다. */
        NetClock&       getWorldClock() { return _world.getClock(); }
        const NetClock& getWorldClock() const { return _world.getClock(); }
        /**
         * @brief 메시지 하나를 그 종류의 처리기에 넘깁니다. 처리기가 없으면(빈 메시지도) NotMine 을 반환합니다.
         * @details 받는 쪽 역할 @p role 로 갈 수 없는 종류(서버가 받은 `ToClient` 종류)는 처리기에 넘기지 않고 세고 Malformed 를 반환합니다.
         *          `poll` 은 그 연결도 끊는다 — 반대 방향 종류는 상대가 프로토콜을 어긴 것이다.
         */
        NetHandleResult dispatch( NetPeerRole role, const NetMessageContext& context, const uint8* pData, int32 size );
        /**
         * @brief @p peers 에 쌓인 연결 사건과 받은 메시지를 모두 꺼내 사건부터 나눠 줍니다. 반환값은 꺼낸 메시지 수입니다.
         * @param pOutListUnhandled 처리기가 없는 메시지를 뒤에 붙입니다(nullptr 이면 버립니다).
         * @param pOutListEvent 꺼낸 사건을 뒤에 붙입니다(처리기 말고도 게임이 알아야 할 때 씁니다).
         */
        int32 poll( INetPeers& peers, vector<ReceivedMessage>* pOutListUnhandled = nullptr, vector<NetEndpointEvent>* pOutListEvent = nullptr );
        /**
         * @brief 서버가 받은 메시지를 보낸 연결을 뺀 모두에게 받은 채널 그대로 다시 보냅니다. 클라이언트에서는 하지 않고 0을 반환합니다. 반환값은 보낸 수입니다.
         * @details 처리기 안에서 부른다(@p context 의 메시지 바이트는 처리기 호출 동안만 유효하다).
         */
        static int32 relayToOtherPeers( INetPeers& peers, const NetMessageContext& context );
        /** @brief `poll` 가 지금까지 꺼낸 종류별 메시지 수와 바이트입니다(받은 쪽 셈 — 처리기가 없는 메시지도 센다. 보낸 쪽은 `INetPeers::addSentTypeStats`). */
        const NetMessageTypeStatsTable& getTypeStats() const { return _typeStats; }

    private:
        /** @brief 처리기의 등록 구독이 풀렸습니다(구독 목록이 부른다). */
        void releaseHandler( INetMessageHandler* pHandler );
        /** @brief 전달 통지 하나를 그 종류를 보내는 처리기에 넘깁니다. 없으면 세고 버립니다. */
        void dispatchNotification( const NetDeliveryNotification& notification );
        /** @brief 이 쪽 처리기의 판 알림을 @p connectionID 에(-1 이면 상대 모두에게) 보냅니다. 알릴 판이 없으면 보내지 않습니다. */
        void sendWireVersions( INetPeers& peers, int32 connectionID );
        /** @brief 상대 @p connectionID 의 판 알림을 읽어 들고 이 쪽과 견줍니다. 깨졌거나 다르면 연결을 끊습니다. */
        void receiveWireVersions( INetPeers& peers, int32 connectionID, const uint8* pData, int32 size );
        /** @brief 연결 사건 하나를 모든 처리기에 등록 순서대로 알립니다. */
        FUNCTION( TestCallable )
        void dispatchEvent( const NetEndpointEvent& event );
        /** @brief 메시지를 보류한 까닭입니다. */
        ENUM()
        enum class HoldReason : uint8
        {
            HoldKey = 0,    ///< 처리기가 보류를 선언했다(같은 열쇠의 앞 메시지만 앞지르지 않는다)
            MissingHandler, ///< 처리기가 없어 기다린다(열쇠를 모르므로 같은 영역의 뒤 메시지가 모두 뒤에 선다)
        };

        /** @brief 처리기가 없는 신뢰 메시지를 어떻게 할지입니다. */
        ENUM()
        enum class MissingHandlerAction : uint8
        {
            Hold = 0, ///< 보류 줄에 세운다
            Return,   ///< NotMine 으로 돌려준다(부르는 쪽이 처리하지 못한 목록을 받는다)
        };

    public:
        /** @brief 보류 중인 메시지 하나입니다(값 구조체라 공개다 — 테스트가 보류 줄 칸의 형식 이름을 쓴다). */
        struct HeldMessage
        {
            SecretBuffer         _buffer{}; ///< 처리기를 기다리는 복호한 메시지(로그인 요청일 수 있다) — 사라질 때 지운다
            uint64               _key{ 0 };
            MonotonicNanoseconds _deadline{};
            int32                _connectionID{ 0 };
            NetChannelType       _channel{ NetChannelType::ReliableOrdered };
            HoldReason           _reason{ HoldReason::HoldKey };
            uint8                _rangeBase{ 0 };
        };

        /**
         * @class HeldMessageQueue
         * @brief 연결마다 보류 중인 메시지의 줄(온 순서)입니다. 앞지르기는 같은 연결 안에서만 따지므로 연결의 줄 하나만 봅니다.
         * @details 연결 번호로 찾는 바깥 줄은 줄이지 않는다 — 다시 주는 반복이 도는 중에 비워도 번호가 그대로 맞는다.
         */
        class HeldMessageQueue
        {
        public:
            /** @brief 연결 @p connectionID 에서 @p byteCount 바이트를 더 세울 자리가 있으면 true 입니다(`kMaxHeldMessages` · `kMaxHeldBytes`). */
            [[nodiscard]] bool hasRoom( int32 connectionID, int32 byteCount ) const;
            /** @brief 그 연결의 줄 끝에 세웁니다. 새 메시지는 `hasRoom` 을 먼저 본다(떼어 냈던 것을 다시 세울 때는 자리가 있다). */
            void push( HeldMessage&& held );
            /** @brief 같은 연결 · 영역에 같은 열쇠이거나 처리기를 기다리는 앞 메시지가 있으면 true 입니다. */
            bool isBlocked( int32 connectionID, uint8 rangeBase, uint64 key ) const;
            /** @brief 같은 연결 · 영역에 처리기를 기다리는 앞 메시지가 있으면 true 입니다. */
            bool isBlockedByMissingHandler( int32 connectionID, uint8 rangeBase ) const;
            /** @brief 그 연결의 줄을 통째로 @p outListHeld 로 떼어 냅니다. */
            void take( int32 connectionID, vector<HeldMessage>& outListHeld );
            /** @brief 닫힌 연결의 줄을 비웁니다. 같은 번호의 다음 연결이 물려받지 않는다. */
            void removeConnection( int32 connectionID );
            void clear();
            /** @brief 줄을 가진 적이 있는 연결 번호의 끝입니다. */
            int32 getConnectionCount() const { return static_cast<int32>( _listByConnection.size() ); }
            /** @brief 연결 @p connectionID 의 줄입니다. 세운 적이 없는 번호면 nullptr 입니다. */
            const vector<HeldMessage>* findConnection( int32 connectionID ) const { return 0 <= connectionID && connectionID < getConnectionCount() ? &_listByConnection[static_cast<size_t>( connectionID )] : nullptr; }

        private:
            vector<vector<HeldMessage>> _listByConnection{};
        };

    private:
        /** @brief 표 판 하나입니다(영역마다). 이 쪽 것을 알릴 때와 상대 것을 들 때 쓴다. */
        struct RangeWireVersion
        {
            uint32 _wireVersion{ 0 };
            uint8  _rangeBase{ 0 };
        };

        /**
         * @class HandlerTable
         * @brief 단 처리기와, 처리기들이 낸 종류 표와, 이번 `poll` 의 종류별 셈입니다. 처리기가 바뀌면 셈 칸의 번호와 폭도 바뀌므로 셋이 한 묶음입니다.
         */
        class HandlerTable
        {
        public:
            /** @brief 종류 하나의 처리기 · 방향 · 수신 상한입니다(`rebuildTypes` 가 짓는다). */
            struct TypeEntry
            {
                INetMessageHandler* _pHandler{ nullptr };
                INetMessageHandler* _pNotificationHandler{ nullptr }; ///< 그 종류를 전달 통지로 보내는 처리기(`getNotifiedTypeMask`)
                uint16              _maxPerPoll{ 0 };                 ///< 서버 수신 상한(0 이면 세지 않는다)
                uint8               _limitIndex{ 0 };                 ///< 상한이 있는 종류의 셈 칸 번호
                uint8               _bToServer{ SW_FALSE };           ///< 맡은 처리기가 적은 방향(`NetMessageDirectionMask`)
                uint8               _bToClient{ SW_FALSE };
            };

            /** @brief 처리기를 답니다. 받을 수 없으면(방향 · 상한이 없는 종류, 이 세션에서 다른 표를 단 영역, 이미 맡은 종류) 오류를 남기고 false 이며 아무것도 바꾸지 않습니다. */
            [[nodiscard]] bool tryAdd( INetMessageHandler& handler );
            /** @brief 처리기를 뺍니다(같은 처리기가 여럿 올랐으면 먼저 것 하나). 주소로만 찾고 역참조하지 않습니다. */
            void             remove( INetMessageHandler* pHandler );
            void             clear();
            const TypeEntry& getType( uint8 type ) const { return _arrType[type]; }
            /** @brief 영역 @p rangeBase 를 쓰는 처리기의 표 판입니다. 없으면 `kNoMessageTable` 입니다. */
            uint32 findWireVersion( uint8 rangeBase ) const;
            /** @brief 영역마다의 표 판을 모읍니다. */
            void collectWireVersions( vector<RangeWireVersion>& outListVersion ) const;
            /** @brief 종류 @p type 를 역할 @p role 쪽이 받을 수 있으면 true 입니다(맡은 처리기의 방향 선언). */
            [[nodiscard]] bool isInboundAllowed( uint8 type, NetPeerRole role ) const;
            /** @brief 지난번 뒤에 단 처리기마다 이미 월드에 들어와 있는 연결 @p listConnection 을 알립니다. */
            void announceEnteredPeers( const vector<int32>& listConnection );
            bool hasNewHandler() const { return _listNewHandler.empty() == false; }
            /** @brief `poll` 하나를 시작합니다. 셈을 0 으로 채웁니다. */
            void resetPollCounts();
            /**
             * @brief 서버 — 이번 `poll` 에 연결 @p connectionID 가 보낸 종류 @p type 를 하나 세고, 상한을 넘었으면 true 입니다.
             * @details 처리기가 없는 종류의 신뢰 채널(@p channel) 메시지는 보류되므로 `kMissingHandlerMaxPerPoll` 칸에 센다. 처리기가 없는 비신뢰 · 엔진 영역은 버려질 뿐이라 세지 않는다.
             */
            [[nodiscard]] bool recordOverLimit( int32 connectionID, uint8 type, NetChannelType channel );
            /**
             * @brief 처리기마다 @p visit( handler ) 를 등록 순서대로 부릅니다.
             * @details 순회 중 해제 규칙은 `MulticastDelegate::broadcast` 와 같다. 알림 안에서 풀린 처리기는 그 자리에서 빠져 불리지 않고(칸만 nullptr),
             *          칸 정리는 가장 바깥 순회가 끝난 뒤에 한다. 순회 중 단 처리기는 이번 차례에 부르지 않는다(언리얼 `TMulticastDelegate` 와 같은 자리).
             */
            template <typename Visitor>
            void forEach( Visitor&& visit );

        private:
            void rebuildTypes();

        private:
            vector<INetMessageHandler*> _listHandler{};    ///< 등록 순서대로 보관한다. 사건만 받는 처리기는 등록마다 하나씩 오르므로(중복 허용) `RegistrationList` 가 아니다. 순회 중에 풀린 칸은 nullptr 다
            vector<INetMessageHandler*> _listNewHandler{}; ///< 지난 `poll` 뒤에 단 처리기 — 이미 들어와 있는 연결을 알려 줄 것
            TypeEntry                   _arrType[kTypeCount]{};
            vector<uint16>              _listPollCount{};                                              ///< 이번 `poll` 의 셈([연결 × (`_limitedTypeCount` + 2) + 칸 번호], 끝 두 칸은 처리기 없는 종류 · 라우터 종류)
            int32                       _limitedTypeCount{ 0 };                                        ///< 상한이 있는 종류 수
            uint32                      _arrSessionWireVersion[kTypeCount / NetMessageRange::kSize]{}; ///< 영역마다 이 세션에서 처음 단 표의 판(`kNoMessageTable` 이면 아직 없다). 처리기를 떼도 남는다
            uint32                      _visitDepth{ 0 };                                              ///< 겹친 `forEach` 깊이. 0 이 아니면 풀린 처리기 칸을 지우지 않고 nullptr 로 둔다
        };

        /** @brief 연결마다 상대가 알린 것입니다 — 메시지 표의 판과, 월드에 들고 남을 알린 수(서버). 같은 번호의 다음 연결이 물려받지 않게 연결 사건마다 지웁니다. */
        class PeerTable
        {
        public:
            /** @brief 들고 남 알림을 하나 셉니다. `kPresenceSpan` 안에 `kMaxPresencePerSpan` 을 넘었으면 false 입니다. */
            [[nodiscard]] bool tryRecordPresence( int32 connectionID, MonotonicNanoseconds now );
            void               setWireVersions( int32 connectionID, vector<RangeWireVersion>&& listVersion ) { _mapPeer[connectionID]._listWireVersion = std::move( listVersion ); }
            /** @brief 상대가 알린 판입니다. 아직 알리지 않았으면 nullptr 입니다. */
            const vector<RangeWireVersion>* findWireVersions( int32 connectionID ) const;
            void                            collectConnections( vector<int32>& outListConnection ) const;
            void                            remove( int32 connectionID ) { _mapPeer.erase( connectionID ); }
            void                            clear() { _mapPeer.clear(); }

        private:
            struct Peer
            {
                vector<RangeWireVersion> _listWireVersion{};
                MonotonicNanoseconds     _presenceWindowStart{};
                int32                    _presenceCount{ 0 };
            };

        private:
            unordered_map<int32, Peer> _mapPeer{};
        };

        /**
         * @class WorldLink
         * @brief 서버가 연 월드(세대 · 씬)와 이쪽에 선 월드, 그 월드의 서버 시계입니다. 메시지를 보내지 않습니다 — 알리는 일은 라우터가 합니다.
         * @details 세대는 1 ~ 255 를 돌고 0 은 "월드 없음" 이다. 시계는 세대와 수명이 같다.
         */
        class WorldLink
        {
        public:
            /** @brief 서버 — 씬 @p sceneID 의 새 월드를 열고 그 세대를 돌려줍니다. 이쪽 월드로 삼는 것은 `setGeneration` 이다. */
            uint8 open( uint64 sceneID );
            /** @brief 클라이언트 — 이쪽에 씬 @p sceneID 를 세웠습니다. */
            void setLocalScene( uint64 sceneID );
            /** @brief 클라이언트 — 서버가 연 월드를 알려 왔습니다. 둘 다 0 이면 서버를 모르는 처음으로 돌아갑니다. */
            void announce( uint8 generation, uint64 sceneID );
            /** @brief 클라이언트 — 이쪽 씬이 서버가 연 월드의 씬이면 그 세대, 아니면(아직 세우지 않았어도) 0 입니다. */
            uint8 computeLocalGeneration() const { return _localSceneID == _sceneID ? _announcedGeneration : uint8{ 0 }; }
            /** @brief 이쪽 월드의 세대를 바꾸고 시계를 처음부터 셉니다. */
            void setGeneration( uint8 generation, NetPeerRole role );
            /** @brief 시계를 흘립니다. 알릴 간격(`kClockSendTicks`)을 지났으면 true 입니다. */
            [[nodiscard]] bool advanceClock( GameSeconds frameTime );
            /** @brief 세대 @p generation 이 이쪽 월드보다 뒤(아직 서지 않은 월드)면 true 입니다. */
            bool isLater( uint8 generation ) const;
            /** @brief 세션이 닫혔습니다. 월드를 올린 횟수만 남깁니다. */
            void            close();
            uint32          getLinkSerial() const { return _linkSerial; }
            uint64          getSceneID() const { return _sceneID; }
            uint8           getAnnouncedGeneration() const { return _announcedGeneration; }
            uint8           getGeneration() const { return _generation; }
            NetClock&       getClock() { return _clock; }
            const NetClock& getClock() const { return _clock; }

        private:
            NetClock         _clock{};                  ///< 이쪽 월드의 서버 시계(세대가 바뀌면 처음부터)
            uint64           _sceneID{ 0 };             ///< 서버가 연 월드의 씬(서버는 연 것, 클라이언트는 알림)
            optional<uint64> _localSceneID{};           ///< 클라이언트: 이쪽에 선 씬. 아직 없으면 비어 있어 문서 없는 월드의 씬 번호(0)와 가른다
            uint32           _linkSerial{ 0 };          ///< 월드를 올린 횟수(`getWorldLinkSerial`)
            uint32           _sentClock{ 0 };           ///< 마지막으로 알릴 때가 된 시계(`kClockSendTicks` 단위)
            uint8            _announcedGeneration{ 0 }; ///< 서버가 연 월드의 세대. 0 이면 아직 없다
            uint8            _generation{ 0 };          ///< 이쪽 월드의 세대. 클라이언트의 씬이 다르면 0
        };

    private:
        /** @brief 보류한 메시지를 온 순서대로 다시 줍니다. 앞의 같은 열쇠가 남아 있으면 건너뛰고, 시한이 지난 것은 버립니다. */
        void retryHeldMessages( INetPeers& peers, NetPeerRole role );
        /** @brief 한 연결의 줄에서 떼어 낸 @p listRetry 를 다시 줍니다. 아직이면 그 연결 줄에 다시 세웁니다. */
        void retryConnectionHeldMessages( INetPeers& peers, NetPeerRole role, MonotonicNanoseconds now, vector<HeldMessage>& listRetry );
        /** @brief 메시지 하나를 처리기에 주거나 보류합니다. NotMine 이면 처리기도 보류도 아닙니다. */
        NetHandleResult deliverOrHold( INetPeers& peers, NetPeerRole role, const NetInboundMessage& message, const uint8* pData, MissingHandlerAction missingHandler );
        /** @brief 보류 줄에 세웁니다. 줄이 찼으면 전하지 못한 것으로 끝냅니다. */
        void deferMessage( INetPeers& peers, const NetInboundMessage& message, const uint8* pData, uint64 key, Duration hold, HoldReason reason );
        /** @brief 전하지 못한 메시지를 세고, 보류를 선언한 종류면 보낸 쪽에 알립니다. */
        void reportDeliveryFailed( INetPeers& peers, const HeldMessage& held, NetDeliveryFailure reason );
        /** @brief 라우터가 스스로 읽는 메시지 하나를 처리합니다. 빈 칸의 종류는 깨진 것입니다. */
        void receiveRouterMessage( INetPeers& peers, int32 connectionID, const uint8* pData, int32 size );
        /** @brief 상대가 알린 "전하지 못함" 을 그 영역의 처리기에 넘깁니다. 깨졌으면 연결을 끊습니다. */
        void receiveDeliveryFailed( INetPeers& peers, int32 connectionID, const uint8* pData, int32 size );
        /** @brief 알림과 이쪽 씬을 맞춰 이쪽 월드의 세대를 정합니다. */
        void updateClientWorld( INetPeers& peers );
        void setWorldGeneration( INetPeers& peers, uint8 generation );
        /** @brief 월드 범위 메시지가 다른 월드의 것이거나, 서버가 연 월드에 들지 않은 연결이 보낸 것이면 true 입니다. 세대 바이트가 없으면(깨진 메시지 — 처리기 앞에서 거른다) 같은 것으로 봅니다. */
        bool isFromOtherWorld( const INetPeers& peers, int32 connectionID, const INetMessageHandler& handler, const uint8* pData, int32 size ) const;
        /** @brief 새로 단 처리기에 이미 월드에 들어와 있는 연결을 알립니다(서버). */
        void announceEnteredPeers( INetPeers& peers );
        /** @brief 연결 @p connectionID 가 월드를 나간 것으로 하고 처리기에 알립니다. 들어와 있지 않았으면 할 일이 없습니다. */
        void removeFromWorld( INetPeers& peers, int32 connectionID );
        /** @brief 클라이언트 — 이쪽 월드의 세대를 서버에 알립니다(0 이면 나갔다). */
        void sendPresence( INetPeers& peers ) const;
        /** @brief 클라이언트가 알린 들고 남을 읽습니다. 서버의 지금 세대가 아니면 나간 것입니다. 깨졌거나 클라이언트가 받은 것이면 연결을 끊습니다. */
        void receivePresence( INetPeers& peers, int32 connectionID, const uint8* pData, int32 size );
        /** @brief 지금 월드 세대를 @p connectionID 에(-1 이면 상대 모두에게) 보냅니다. */
        void sendWorldGeneration( INetPeers& peers, int32 connectionID ) const;
        /** @brief 서버가 보낸 월드 세대를 읽어 들고 처리기에 알립니다. 깨졌거나 서버가 받은 것이면 연결을 끊습니다. */
        void receiveWorldGeneration( INetPeers& peers, int32 connectionID, const uint8* pData, int32 size );
        /** @brief 서버가 보낸 서버 시계를 읽습니다. 다른 월드의 것이면 버리고, 깨졌거나 서버가 받은 것이면 연결을 끊습니다. */
        void receiveWorldClock( INetPeers& peers, int32 connectionID, const uint8* pData, int32 size );
        /** @brief 깨진 라우터 메시지를 보낸 연결을 세고 끊습니다. */
        void rejectMalformed( INetPeers& peers, int32 connectionID, uint8 type );
        /** @brief 반대 방향 종류를 보낸 연결 @p connectionID 를 세고 끊습니다. 같은 `poll` 의 남은 메시지도 넘기지 않는다. */
        void rejectWrongDirection( INetPeers& peers, int32 connectionID, uint8 type, NetPeerRole role );
        /** @brief 상한을 넘은 메시지를 버립니다 — 비신뢰는 세고, 신뢰는 연결을 끊습니다. */
        void rejectOverLimit( INetPeers& peers, int32 connectionID, uint8 type, NetChannelType channel );
        /** @brief 들고 있는 상대 판과 이 쪽 판을 견주어 다른 연결을 끊습니다. */
        void disconnectOnWireVersionMismatch( INetPeers& peers, int32 connectionID );
        /** @brief 규칙을 어긴 연결을 바로 끊고, 이번 `poll` 의 남은 메시지를 넘기지 않게 적습니다. */
        void rejectConnection( INetPeers& peers, int32 connectionID );

    private:
        HandlerTable             _handlerTable;
        NetMessageTypeStatsTable _typeStats; ///< `poll` 가 메시지마다 더한다(꺼내는 반복 안의 덧셈 둘 — 따로 훑지 않는다).
        NetInbound               _inbound;   ///< `poll` 가 다시 쓰는 버퍼.
        PROPERTY( NoSave )
        SW_DEV_MEMBER( DevCounter )
        _malformedCount;
        PROPERTY( NoSave )
        SW_DEV_MEMBER( DevCounter )
        _overLimitCount; ///< 수신 상한을 넘어 버린 비신뢰 메시지 수
        PROPERTY( NoSave )
        SW_DEV_MEMBER( DevCounter )
        _otherWorldCount; ///< 앞 월드의 것이라 버린 메시지 수
        PROPERTY( NoSave )
        SW_DEV_MEMBER( DevCounter )
        _deliveryFailedCount; ///< 보류했다가 전하지 못한 메시지 수
        uint64        _unclaimedNotificationCount;
        PeerTable     _peerTable;
        vector<int32> _listRejectedConnection; ///< 이번 `poll` 에서 끊은 연결 — 남은 메시지를 넘기지 않는다
        PROPERTY( NoSave )
        HeldMessageQueue _heldQueue;
        ClockReference   _clock; ///< 보류 시한의 시계
        WorldLink        _world;
        uint32           _sessionSerial;        ///< 지금 세션의 번호(`closeSession` 이 올린다)
        uint8            _bWireVersionsChanged; ///< 등록이 바뀌었다 — 다음 `poll` 이 상대 모두에게 알리고 들고 있는 상대 판과 견준다
        /** @brief 이 객체가 내준 처리기 등록 구독입니다. 풀리면 `releaseHandler` 가 불린다. 맨 끝 멤버라 먼저 사라져 남은 구독을 무효화한다. */
        Subscription::Target<INetMessageHandler> _subscriptionTarget{ SW_DELEGATE_METHOD( Subscription::Target<INetMessageHandler>::ReleaseFunction, &NetMessageRouter::releaseHandler, this ) };
    };
} // namespace sw
