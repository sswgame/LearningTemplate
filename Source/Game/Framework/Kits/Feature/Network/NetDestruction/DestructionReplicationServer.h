/**
 * @file DestructionReplicationServer.h
 * @brief 권위 서버가 만든 파괴 피해 이벤트를 클라이언트에 복제합니다.
 * @details 서버는 피해 이벤트를 신뢰성 있고 순서 없는 채널로 보내고, 덩어리 자세를 낮은 빈도로 보낸다.
 *          클라이언트는 덩어리 자세를 보간하고, 늦은 참가나 상태 불일치는 상태 스냅숏 하나로 맞춘다.
 *          이 기능은 키트 `Game_NetDestruction` 이 제공하며 자기 메시지 영역(`NetKitMessageRange::kDestruction`)을 쓴다.
 *          파괴를 쓰지 않는 게임은 링크하지 않는다. 복제 서버, 리슨 서버, MMO 같은 권위 방식과 상관없이 `NetEndpoint` 위에서 동작한다.
 *
 *          파괴의 설계를 그대로 따른다.
 *          - 구조 변경은 이벤트로 보낸다. 같은 그래프, 테이블, 앵커에 같은 순서로 이벤트를 적용하면 같은 상태가 된다(`DestructionState::computeStateHash`).
 *            그래서 변환 결과가 아니라 메시 공간의 이벤트(`DestructionDamageEvent`, 실수는 비트 그대로)를 보낸다.
 *            이벤트마다 서버 상태의 이벤트 수를 번호로 붙이고, 클라이언트는 번호 순서로만 적용한다.
 *            스냅숏이 이미 담은 앞 번호는 버리고, 아직 오지 않은 앞 번호가 있으면 뒤 번호를 기다린다.
 *            이벤트는 순서 없는 채널로 가므로 앞 이벤트를 잃어도 뒤 이벤트가 기다리지 않는다. 순서 채널로 가는 스냅숏과도 도착 순서가 바뀔 수 있다.
 *            그래서 요청한 스냅숏을 기다리는 동안은 이벤트를 모두 쌓아 두었다가 스냅숏을 적용한 뒤 번호 순서로 이어서 적용한다.
 *          - 권한. 충돌 이벤트는 서버 물리에서만 나온다. 클라이언트 컴포넌트는 `setAuthority( false )` 로 둔다.
 *          - 크기로 나눈다. 기준은 `DestructionProfile` 테이블의 `keepCollisionVolume` 이다.
 *            덩어리(기준 이상)는 서버가 자세를 `<Network poseRate>` 빈도로 비신뢰 전송하고, 받는 쪽이 틱으로 순서를 맞춘다.
 *            클라이언트는 보간 지연만큼 과거 시점을 그려 그 바디를 키네마틱으로 옮긴다. 멈추면 마지막 자세를 비트 그대로 신뢰 채널로 한 번 확정한다.
 *            파편(기준 미만)은 클라이언트가 각자 시뮬레이션하는 장식이다. Debris 레이어(`physics_settings.xml`)라서 캐릭터와 부딪히지 않는다.
 *          - 늦은 참가. 연결되면 이벤트가 하나라도 있는 오브젝트마다 스냅숏을 보낸다(`FractureBaseComponent::makeNetworkSnapshot`).
 *            스냅숏에는 끊긴 노드, 연결, 앵커 비트, 0이 아닌 변형, 그룹, 떨어진 그룹의 자세가 들어간다.
 *            신뢰 순서 메시지 하나로 보내며 Core 가 64 KB까지 조각으로 나눠 전송한다. 이를 넘으면 오류를 로그로 남긴다. 신뢰 창이 차 있으면 다음 `update` 에서 다시 보낸다.
 *          - 불일치 복구. 서버가 주기적으로 (이벤트 수, 해시)를 보내고, 클라이언트는 같은 이벤트 수에서 해시를 비교한다. 다르면 스냅숏을 요청해 바로잡는다.
 *
 *          파편의 물리 자세는 기계마다 다르다. 장식이므로 롤백(상태 저장과 되돌리기)은 하지 않는다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/RigidTransform.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Network/Session/NetMessageBodyCodec.h"
#include "Engine/World/Destruction/DestructionDamageEvent.h"
#include "Engine/World/Destruction/Fracture/FractureBaseComponent.h"

#include "Game/Framework/Kits/Feature/Network/NetKitMessageRange.h"

#include "Foundation/Base/ComponentHandle.h"
#include "Foundation/Network/Connection/NetConnection.h"
#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Network/NetProtocol.h"
#include "Foundation/Network/Replication/InterpolationBuffer.h"
#include "Foundation/Network/Replication/NetClock.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class INetPeers;

    /** @brief 오브젝트 하나의 상태 스냅숏(서버 → 클라이언트) 본문입니다. 필드 순서가 와이어 형식이다. */
    REFLECT()
    struct DestructionSnapshotBody
    {
        REFLECT_BODY();
        PROPERTY()
        NetObjectID _netID{ 0 };
        PROPERTY()
        uint32 _eventCount{ 0 }; ///< 스냅숏이 담은 이벤트 수 — 다음 이벤트 번호다
        PROPERTY( MaxCount = NetConnection::kMaxReliableMessageSize, Min = 0, Max = 255 )
        vector<uint8> _bytes{}; ///< `FractureBaseComponent::makeNetworkSnapshot`. 비면 서버가 보낼 상태가 없다는 답이다(물은 클라이언트가 기다림을 푼다)
    };

    /** @brief (이벤트 수, 상태 해시)(서버 → 클라이언트) 본문입니다. */
    REFLECT()
    struct DestructionHashBody
    {
        REFLECT_BODY();
        PROPERTY()
        NetObjectID _netID{ 0 };
        PROPERTY()
        uint32 _eventCount{ 0 };
        PROPERTY()
        uint64 _hash{ 0 };
    };

    /** @brief 스냅숏 요청(클라이언트 → 서버) 본문입니다. */
    REFLECT()
    struct DestructionSnapshotRequestBody
    {
        REFLECT_BODY();
        PROPERTY()
        NetObjectID _netID{ 0 };
    };

    /** @brief 파괴 선 형식의 상한입니다. */
    struct NetDestructionLimit
    {
        static constexpr int32 kMaxPoseCount = 64; ///< 자세 메시지 하나의 덩어리 수. 자세 하나가 16 바이트를 넘어 메시지 예산(900 바이트)이 먼저 찬다
    };

    /**
     * @brief 피해 이벤트(`NetDestructionMessage::Event`) 하나의 값입니다.
     * @details 실수는 범위만 적고 양자화하지 않는다(비트 그대로) — 같은 이벤트열이 같은 상태를 만들어야 한다(`DestructionState::computeStateHash`).
     *          범위는 NaN · 무한대를 거절하는 경계다.
     */
    REFLECT()
    struct DestructionEventPayload
    {
        REFLECT_BODY();

        PROPERTY( Min = 0, Max = 2 )
        uint8 _kind{ 0 }; ///< `DestructionDamageKind`(Point ~ Impact). 끝 값은 cpp 의 static_assert 가 열거와 맞춘다

        PROPERTY()
        int32 _leafHint{ DestructionDamageEvent::kNoLeafHint };

        PROPERTY()
        uint32 _groupID{ 0 };

        PROPERTY( Min = -1000000000, Max = 1000000000 )
        float3 _position{ 0.0f, 0.0f, 0.0f }; ///< 메시 공간

        PROPERTY( Min = -1000000000, Max = 1000000000 )
        float3 _direction{ 0.0f, 0.0f, 0.0f };

        PROPERTY( Min = -1000000000, Max = 1000000000 )
        float32 _strain{ 0.0f };

        PROPERTY( Min = -1000000000, Max = 1000000000 )
        float32 _radius{ 0.0f };

        PROPERTY( Min = -1000000000, Max = 1000000000 )
        float32 _impulse{ 0.0f };
    };

    /**
     * @brief 덩어리 자세를 비트 그대로 싣는 바이트입니다 — 멈춤 확정 · 멈춤 반복 자세와 떨어진 덩어리를 맞힌 이벤트의 자세. 범위는 NaN · 무한대를 거절하는 경계다.
     * @details 회전 성분은 정규화한 값이라 ±1 안이지만 반올림으로 1 을 조금 넘을 수 있어 ±2 로 둔다. 단위 회전인지는 받는 쪽이 본다.
     */
    REFLECT()
    struct DestructionExactPoseNetState
    {
        REFLECT_BODY();

        PROPERTY( Min = -1000000000, Max = 1000000000 )
        float3 _position{ 0.0f, 0.0f, 0.0f }; ///< 질량 중심(절대)

        PROPERTY( Min = -2, Max = 2 )
        quaternion _rotation{};
    };

    /**
     * @brief 움직이는 덩어리 자세의 바이트입니다 — 범위 + 간격(`Step`)으로 양자화한다(위치 1 mm, 회전 성분 1/32767).
     * @details 양자화는 범위 밖 값을 경계로 자르므로, 보내는 쪽이 `kPositionRange` 로 먼저 거른다(밖이면 멈출 때까지 보내지 않는다).
     *          `kPositionRange` 는 `_position` 의 `Min` · `Max` 와 같은 값이다 — 테스트(`DestructionNetStateTest`)가 경계 왕복으로 맞춘다.
     */
    REFLECT()
    struct DestructionMovingPoseNetState
    {
        REFLECT_BODY();

        static constexpr float32 kPositionRange = 1024.0f; ///< 위치 범위(±미터) — `_position` 의 선언 범위

        PROPERTY( Min = -1024, Max = 1024, Step = 0.001 )
        float3 _position{ 0.0f, 0.0f, 0.0f };

        PROPERTY( Min = -1, Max = 1, Step = 0.0000305185 )
        quaternion _rotation{};
    };

    /** @brief 피해 이벤트(서버 → 클라이언트) 본문입니다. */
    REFLECT()
    struct DestructionEventBody
    {
        REFLECT_BODY();
        PROPERTY()
        NetObjectID _netID{ 0 };
        PROPERTY()
        uint32 _serverTick{ 0 };
        PROPERTY()
        uint32 _eventIndex{ 0 };
        PROPERTY()
        DestructionEventPayload _event{};
        PROPERTY( MaxCount = 1 )
        vector<DestructionExactPoseNetState> _listGroupPose{}; ///< 떨어진 덩어리를 맞힌 이벤트면 맞기 직전의 그 덩어리 자세 하나
    };

    /** @brief 멈춘 덩어리 하나의 자세입니다. */
    REFLECT()
    struct DestructionRestPose
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _groupID{ 0 };
        PROPERTY()
        DestructionExactPoseNetState _pose{};
    };

    /** @brief 움직이는 덩어리 하나의 자세입니다. */
    REFLECT()
    struct DestructionMovingPose
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _groupID{ 0 };
        PROPERTY()
        DestructionMovingPoseNetState _pose{};
    };

    /** @brief 덩어리 자세 묶음(서버 → 클라이언트) 본문입니다. 메시지 하나는 멈춘 자세나 움직이는 자세 한쪽만 싣는다. */
    REFLECT()
    struct DestructionPoseBody
    {
        REFLECT_BODY();
        PROPERTY()
        NetObjectID _netID{ 0 };
        PROPERTY()
        uint32 _serverTick{ 0 };
        PROPERTY( MaxCount = NetDestructionLimit::kMaxPoseCount )
        vector<DestructionRestPose> _listRest{};
        PROPERTY( MaxCount = NetDestructionLimit::kMaxPoseCount )
        vector<DestructionMovingPose> _listMoving{};
    };

    /** @brief 파괴 키트의 메시지 표입니다. 종류 · 마스크 · 와이어 버전은 표에서 나온다(`NetMessageTable`). */
    struct NetDestructionMessage
    {
        using Event           = NetMessageBodyDesc<0, NetMessageDirection::ToClient, NetChannelKind::ReliableUnordered, DestructionEventBody>;  ///< 이벤트 하나. 받는 쪽이 번호로 순서를 맞춘다
        using Snapshot        = NetMessageBodyDesc<1, NetMessageDirection::ToClient, NetChannelKind::ReliableOrdered, DestructionSnapshotBody>; ///< 오브젝트 하나의 상태 스냅숏(64 KB 까지, 조각이 아니라 메시지 하나)
        using Pose            = NetSenderChannelBodyDesc<2, NetMessageDirection::ToClient, NetChannelKind::Unreliable, DestructionPoseBody>;    ///< 움직이는 중에는 비신뢰, 멈추면 신뢰 순서로 보낸다
        using Hash            = NetMessageBodyDesc<3, NetMessageDirection::ToClient, NetChannelKind::ReliableOrdered, DestructionHashBody>;
        using SnapshotRequest = NetLimitedMessageDesc<NetMessageBodyDesc<4, NetMessageDirection::ToServer, NetChannelKind::ReliableOrdered, DestructionSnapshotRequestBody>, NetRequestLimit::kBurst>;
        using Table           = NetWorldMessageTable<NetKitMessageRange::kDestruction, Event, Snapshot, Pose, Hash, SnapshotRequest>;

        static constexpr uint8 kEvent           = Table::getKindOf<Event>();
        static constexpr uint8 kSnapshot        = Table::getKindOf<Snapshot>();
        static constexpr uint8 kPose            = Table::getKindOf<Pose>();
        static constexpr uint8 kHash            = Table::getKindOf<Hash>();
        static constexpr uint8 kSnapshotRequest = Table::getKindOf<SnapshotRequest>();
    };

    /** @brief 파괴 복제 설정입니다. */
    struct DestructionReplicationDesc
    {
        Duration _hashInterval{ Duration::fromSeconds( 1.0 ) };       ///< 서버가 상태 해시를 보내는 간격
        Duration _interpolationDelay{ Duration::fromSeconds( 0.1 ) }; ///< 클라이언트가 덩어리 자세를 그리는 과거 시점의 최솟값. 실제 값은 이 값과 (가장 긴 자세 간격 × `NetRenderClock::kSampleIntervalsBehind`) 중 큰 쪽이다
        Duration _snapshotInterval{ Duration::fromSeconds( 1.0 ) };   ///< 한 연결에 같은 오브젝트의 스냅숏(최대 64 KB)을 다시 보내기까지의 최소 간격. 그 사이 요청은 줄에서 기다린다
    };

    /** @brief 보낸 양, 받은 양, 일어난 일의 횟수입니다. 대역폭 확인과 테스트에 씁니다. */
    struct DestructionReplicationStats
    {
        uint64 _eventMessageCount{ 0 };
        uint64 _poseMessageCount{ 0 };
        uint64 _restPoseCount{ 0 }; ///< 멈춤을 확정한 자세(신뢰)
        uint64 _snapshotCount{ 0 };
        uint64 _hashMessageCount{ 0 };
        uint64 _sentBytes{ 0 };         ///< 메시지 본문 바이트. 호스트 헤더와 확인 응답은 제외한다
        uint32 _hashMatchCount{ 0 };    ///< 클라이언트가 해시를 비교해 같았던 횟수
        uint32 _hashMismatchCount{ 0 }; ///< 클라이언트가 해시가 달라 스냅숏을 요청한 횟수
        uint32 _snapshotAppliedCount{ 0 };
        uint32 _staleEventCount{ 0 };     ///< 클라이언트가 버린 이벤트 수. 스냅숏이 이미 담은 앞 번호의 이벤트이다
        uint32 _sendRejectedCount{ 0 };   ///< 서버의 메시지를 연결이 거절한 횟수. 신뢰 창이 찼거나 스냅숏이 64 KB를 넘은 경우이다. 이벤트는 해시 비교와 스냅숏으로 복구하고, 스냅숏은 다음 update 에서 다시 보낸다
        uint32 _outOfRangePoseCount{ 0 }; ///< 자세가 선언 범위 밖이라 보내지 않은 횟수 — 움직이는 자세는 양자화 범위(`DestructionMovingPoseNetState::kPositionRange`, 멈추면 비트 그대로 보낸다), 멈춘 자세는 유한하지 않은 값
        uint32 _overflowCount{ 0 };       ///< 클라이언트가 상한(앞선 사건 · 해시 · 덩어리 트랙)에 걸려 버린 수. 앞선 사건이 넘치면 스냅숏으로 맞춘다
    };

    /**
     * @class DestructionReplicationServer
     * @brief 서버 쪽에서 등록한 파괴 오브젝트의 새 이벤트, 덩어리 자세, 해시를 틱마다 보내고, 요청받거나 늦게 들어온 클라이언트에는 스냅숏을 보냅니다.
     * @code
     *     server.initialize( &host, &manager, settings );
     *     server.registerObject( netID, *pFracture );           // 서버와 클라이언트가 같은 번호를 쓴다(씬 복제 객체 순서 등)
     *     _subscription = router.registerHandler( &server );         // 라우터가 월드에 들고 남도 넘겨 준다(늦은 참가 스냅숏). 구독이 사라지면 뗀다
     *     server.update( serverTick );                          // 월드 틱 뒤에 부른다
     * @endcode
     */
    class SW_KIT_API DestructionReplicationServer : public NetTableHandler<DestructionReplicationServer, NetDestructionMessage::Table, NetDestructionMessage::SnapshotRequest>
    {
    public:
        DestructionReplicationServer();

        void initialize( INetPeers* pHost, GameObjectManager* pManager, const DestructionReplicationDesc& settings );
        /** @brief 파괴 오브젝트를 번호로 등록합니다. 서버 쪽은 권한을 켜며, 같은 번호가 이미 있으면 교체합니다. */
        void registerObject( NetObjectID netID, FractureBaseComponent& component );
        /** @brief 월드 틱 뒤에 부릅니다. 새 이벤트, 스냅숏, 자세, 해시 순서로 보냅니다. @p serverTick 은 월드의 서버 시계입니다(`NetClock::getWholeTick`). */
        void update( uint32 serverTick );

        NetHandleResult receive( NetDestructionMessage::SnapshotRequest, const NetMessageContext& context, const DestructionSnapshotRequestBody& body );
        /** @brief 클라이언트가 월드에 들어오면 호출합니다. 이벤트가 있는 오브젝트마다 다음 `update` 에서 스냅숏을 보냅니다. */
        void onPeerEnteredWorld( int32 connectionID ) override;
        /** @brief 그 연결에 쌓인 스냅숏 요청을 지웁니다. */
        void onPeerLeftWorld( int32 connectionID ) override;

        const DestructionReplicationStats& getStats() const { return _stats; }

    private:
        /** @brief 덩어리 하나에 대해 마지막으로 보낸 상태입니다. */
        struct ChunkSendState
        {
            uint32 _groupID{ 0 };
            uint8  _bRestSent{ SW_FALSE };
            uint8  _restRepeatLeft{ 0 }; ///< 멈춘 뒤에도 비신뢰 자세를 몇 번 더 보낸다. 신뢰 확정이 밀리는 회선에서도 클라이언트가 같은 위치를 먼저 받게 하려는 것이다
        };

        struct Entry
        {
            vector<ChunkSendState>                  _listChunk{};
            TComponentHandle<FractureBaseComponent> _component{};
            NetObjectID                             _netID{ 0 };
            uint32                                  _sentEventCount{ 0 };
            float32                                 _poseTime{ 0.0f };
            float32                                 _hashTime{ 0.0f }; ///< 마지막 해시 뒤 흐른 시간(등록 순서로 위상을 흩는다)
        };

        struct Request
        {
            int32       _connectionID{ constant::invalid_index::kInt32 };
            NetObjectID _netID{ 0 };
            uint8       _bAnswer{ SW_FALSE }; ///< 클라이언트가 물었다 — 기다리므로 보낼 상태가 없어도 "없음" 으로 답한다(늦은 참가 줄은 묻지 않았다)
        };

        FractureBaseComponent* resolve( const Entry& entry ) const;
        /** @brief 그 (연결, 오브젝트)에 간격 안에 스냅숏을 보냈으면 true 입니다. */
        bool isSnapshotCoolingDown( const Request& request, uint32 serverTick ) const;
        void recordSnapshotSent( const Request& request, uint32 serverTick );
        /** @brief 스냅숏 요청을 줄에 넣습니다. 같은 (연결, netID) 가 이미 있으면 넣지 않고, 묻는 요청이면 그 줄을 묻는 요청으로 올린다. */
        void   queueRequest( int32 connectionID, NetObjectID netID, uint8 bAnswer );
        Entry* findEntry( NetObjectID netID );
        void   sendEvents( Entry& entry, FractureBaseComponent& component, uint32 serverTick );
        /**
         * @brief 스냅숏 메시지 하나를 보냅니다. 신뢰 창이 찼거나 묻는 요청인데 상태가 아직 서지 않았으면 false 를 반환하고, 호출한 쪽이 요청을 다음 `update` 로 미룹니다.
         * @details 묻는 요청은 이벤트가 없어도 처음 상태를 보내고, 메시지 상한을 넘는 스냅숏이면 "없음"(`sendUnavailable`)으로 답한다. 기다리는 클라이언트를 답 없이 두지 않는다.
         */
        [[nodiscard]] bool sendSnapshot( Entry& entry, FractureBaseComponent& component, const Request& request );
        /** @brief 이 오브젝트의 상태를 보낼 수 없다는 답(바이트 없는 스냅숏, 이벤트 수 @p eventCount)을 보냅니다. 신뢰 창이 찼으면 false 입니다. */
        [[nodiscard]] bool sendUnavailable( int32 connectionID, NetObjectID netID, uint32 eventCount );
        void               sendPoses( Entry& entry, FractureBaseComponent& component, uint32 serverTick, float32 elapsedSeconds );
        /**
         * @brief 자세 목록 하나를 메시지 예산(`kPoseMessageBudget`)에서 끊어 보냅니다.
         * @details 멈춘 자세(@p bRest)는 비트 그대로, 움직이는 자세는 양자화해서 쓴다. 예산(`NetBodyBudget`)에 들지 않는 자세는 다음 메시지로 넘긴다.
         *          실을 수 없는 자세(선언 범위 밖)는 빼고 `_outOfRangePoseCount` 에 센다.
         */
        void sendPoseList( const Entry& entry, const vector<const FractureGroupPose*>& listPose, bool bRest, bool bReliable, uint32 serverTick );
        void sendHash( const Entry& entry, const FractureBaseComponent& component );
        /** @brief 쓴 메시지를 서술자에 묶인 채널(시작에서 정했다)로 모두에게 보내고 보낸 수를 통계에 더합니다. 신뢰 창이 찬 연결은 거절로 센다. */
        int32 broadcastMessage();

    private:
        vector<Entry>                                            _listEntry;
        vector<Request>                                          _listRequest;     ///< 보낼 스냅숏 요청 — (연결, netID) 하나에 하나(`queueRequest`)
        unordered_map<NetObjectID, size_t>                       _mapEntryIndex;   ///< netID → `_listEntry` 칸(사라진 오브젝트를 지우면 다시 적는다)
        unordered_map<int32, unordered_map<NetObjectID, size_t>> _mapRequestIndex; ///< 연결 → netID → `_listRequest` 칸. 보내는 차례는 목록이 지킨다
        /** @brief 연결 → netID → 스냅숏을 마지막으로 보낸 서버 틱입니다. 작은 요청 하나가 64 KB 를 부르므로 간격(`_snapshotInterval`)을 둔다. 연결이 월드를 떠나면 지운다 */
        unordered_map<int32, unordered_map<NetObjectID, uint32>> _mapSentSnapshotTick;
        unordered_map<NetObjectID, vector<uint8>>                _mapTickSnapshot; ///< 이번 `update` 에 만든 스냅숏 바이트(오브젝트마다 한 번). `update` 가 요청을 다 보낸 뒤 비운다
        // `sendPoses` 가 틱 · 오브젝트마다 쓰는 목록 — 용량을 틱 사이에 재사용한다(게임 스레드 하나만 쓴다). `_listKeepScratch` 는 끝에서 `Entry::_listChunk` 와 맞바꿔 버퍼가 오브젝트 사이를 돈다
        vector<FractureGroupPose>        _listPoseScratch;
        vector<const FractureGroupPose*> _listMovingScratch;
        vector<const FractureGroupPose*> _listRestScratch;
        vector<const FractureGroupPose*> _listRestRepeatScratch;
        vector<ChunkSendState>           _listKeepScratch;
        DestructionReplicationDesc       _settings;
        DestructionReplicationStats      _stats;
        NetMessageWriter                 _writer;
        INetPeers*                       _pHost;
        GameObjectManager*               _pManager;
        uint32                           _lastTick; ///< 지난 `update` 의 서버 틱
    };

    /**
     * @class DestructionReplicationClient
     * @brief 클라이언트 쪽에서 이벤트를 번호 순서로 컴포넌트에 적용하고, 스냅숏을 적용하고, 덩어리 자세를 보간하며, 해시가 어긋나면 스냅숏을 요청합니다.
     * @code
     *     client.initialize( &host, &manager, worldClock, settings );
     *     client.registerObject( netID, *pFracture );          // 권한을 끈다
     *     _subscription = router.registerHandler( &client );
     *     client.update();                                     // 월드 틱 앞에 부른다(받은 메시지를 분배한 뒤)
     * @endcode
     */
    class SW_KIT_API DestructionReplicationClient : public NetTableHandler<DestructionReplicationClient, NetDestructionMessage::Table, NetDestructionMessage::Event, NetDestructionMessage::Snapshot, NetDestructionMessage::Pose, NetDestructionMessage::Hash>
    {
    public:
        // 서버가 보낸 값마다 쌓이는 목록의 상한이다. 손실 · 어긋남 · 조작된 서버에서 끝없이 늘지 않게 한다.
        static constexpr size_t kMaxFutureEventCount = 256;  ///< 넘치면 쌓인 사건을 버리고 스냅숏으로 맞춘다
        static constexpr size_t kMaxHashCheckCount   = 8;    ///< 넘치면 가장 오래된 비교를 버린다
        static constexpr size_t kMaxChunkTrackCount  = 4096; ///< 넘는 새 그룹의 자세는 버린다. 쇼케이스 잎 312 개보다 넉넉하다

        DestructionReplicationClient();

        /** @brief @p worldClock 은 월드의 서버 시계입니다(`SceneNetContextSubsystem::getServerClock`) — 사건 · 자세의 틱을 알리고 덩어리를 그리는 시각이 따라간다. */
        void initialize( INetPeers* pHost, GameObjectManager* pManager, NetClock& worldClock, const DestructionReplicationDesc& settings );
        /** @brief 파괴 오브젝트를 번호로 등록합니다. 권한을 끄므로 충돌이 이벤트를 만들지 않습니다. */
        void registerObject( NetObjectID netID, FractureBaseComponent& component );
        /** @brief 월드 틱 앞에 부릅니다. 지난 틱에 적용된 상태로 해시를 비교하고, 렌더 틱을 월드의 시계에 맞춰 덩어리 자세를 보간합니다. */
        void update();
        /** @brief 서버의 새 월드(새 연결 포함)에 들어왔습니다 — 앞 월드의 이벤트 번호 · 그리던 시각을 버리고, 앞 월드의 이벤트가 쌓인 오브젝트는 스냅숏을 요청합니다. */
        void onWorldOpened( uint32 generation ) override;

        // 표의 메시지 — 이벤트, 스냅숏, 자세, 해시를 받는다. 같은 영역의 스냅숏 요청은 서버가 받는다
        NetHandleResult receive( NetDestructionMessage::Event, const NetMessageContext& context, const DestructionEventBody& body );
        NetHandleResult receive( NetDestructionMessage::Snapshot, const NetMessageContext& context, const DestructionSnapshotBody& body );
        NetHandleResult receive( NetDestructionMessage::Pose, const NetMessageContext& context, const DestructionPoseBody& body );
        NetHandleResult receive( NetDestructionMessage::Hash, const NetMessageContext& context, const DestructionHashBody& body );

        /** @brief 덩어리를 그리는 서버 틱입니다. 보간 지연만큼 과거이며 소수입니다. 자세를 하나도 받지 않았으면 음수입니다. */
        float64                            getRenderTick() const { return _renderClock.getRenderTick(); }
        const DestructionReplicationStats& getStats() const { return _stats; }

    private:
        struct ChunkTrack
        {
            InterpolationBuffer<RigidTransform> _poseBuffer{}; ///< 덩어리 자세 표본(틱은 버퍼가 든다). 틱 오름차순이다. 같은 틱이면 멈춤 확정 자세가 이긴다
            uint32                              _groupID{ 0 };
        };

        struct HashCheck
        {
            uint64 _hash{ 0 };
            uint32 _eventCount{ 0 };
        };

        struct BufferedEvent
        {
            FractureGroupPose      _groupPose{}; ///< 맞은 떨어진 덩어리의 서버 자세. `_bHasPose` 가 true 일 때만 유효하다
            DestructionDamageEvent _event{};
            uint32                 _index{ 0 };
            uint8                  _bHasPose{ SW_FALSE };
        };

        struct Entry
        {
            vector<BufferedEvent>                   _listFutureEvent{}; ///< 번호가 앞서 도착한 이벤트와 스냅숏을 기다리는 동안 도착한 이벤트(번호 오름차순). 번호 순서로 이어서 적용한다
            vector<HashCheck>                       _listHashCheck{};
            vector<ChunkTrack>                      _listChunk{};
            TComponentHandle<FractureBaseComponent> _component{};
            NetObjectID                             _netID{ 0 };
            uint32                                  _nextEventIndex{ 0 };
            uint8                                   _bAwaitingSnapshot{ SW_FALSE };
            uint8                                   _bRequestPending{ SW_FALSE }; ///< 신뢰 창이 차서 요청을 보내지 못했다 — `update` 가 다시 보낸다
        };

        FractureBaseComponent* resolve( const Entry& entry ) const;
        Entry*                 findEntry( NetObjectID netID );
        void                   handleEvent( Entry& entry, const BufferedEvent& received );
        /** @brief 번호가 앞선 이벤트를 쌓아 둡니다. 같은 번호는 한 번만 보관하고, 상한(`kMaxFutureEventCount`)이면 쌓인 것을 버리고 스냅숏을 요청합니다. */
        void        bufferEvent( Entry& entry, const BufferedEvent& received );
        static void applyToComponent( FractureBaseComponent& component, const BufferedEvent& buffered );
        /** @brief 스냅숏 하나를 적용합니다. 바이트가 없으면 서버가 보낼 상태가 없다는 답이라 기다림만 풀고 그 이벤트 수부터 잇는다. */
        void handleSnapshot( Entry& entry, const DestructionSnapshotBody& body );
        /** @brief 사건 · 자세가 실은 서버 틱을 월드의 시계와 그리는 시각에 알립니다. */
        void observeTick( uint32 serverTick );
        /** @brief 받은 자세 하나를 덩어리 트랙에 끼웁니다. 서버가 덩어리를 트랙과 같은 순서로 실으므로 @p inoutTrackCursor(앞 트랙의 다음 칸)부터 봅니다. */
        void insertPose( Entry& entry, size_t& inoutTrackCursor, uint32 serverTick, uint32 groupID, const RigidTransform& pose, bool bRest );
        void compareHashes( Entry& entry, FractureBaseComponent& component );
        void driveChunks( Entry& entry, FractureBaseComponent& component );
        void requestSnapshot( Entry& entry );
        /** @brief 요청 메시지를 보냅니다. 신뢰 창이 차서 보내지 못하면 false 입니다(호스트가 없으면 보낼 곳이 없어 true). */
        [[nodiscard]] bool sendSnapshotRequest( const Entry& entry );

    private:
        vector<Entry>                      _listEntry;
        unordered_map<NetObjectID, size_t> _mapEntryIndex; ///< netID → `_listEntry` 칸(메시지마다 목록을 훑지 않는다)
        DestructionReplicationDesc         _settings;
        DestructionReplicationStats        _stats;
        NetMessageWriter                   _writer;
        INetPeers*                         _pHost;
        GameObjectManager*                 _pManager;
        NetClock*                          _pWorldClock; ///< 월드의 서버 시계(빌린 것)
        NetRenderClock                     _renderClock; ///< 덩어리를 그리는 서버 틱의 시계. 흐른 시간으로 서버 틱을 추정하고(받은 가장 새 틱 + 지연까지) 보간 지연을 뺀 값이며 뒤로 가지 않는다. 표본 간격은 등록한 오브젝트 중 가장 긴 자세 간격이다
    };
} // namespace sw
