/**
 * @file SequenceNetSessionComponent.h
 * @brief 게임 인스턴스의 네트워크 세션(월드의 넷 링크 `SceneNetContextSubsystem`)이 열려 있으면 그 씬의 컷씬 재생(시퀀스 트리거)을 복제합니다.
 * @details 씬에 오브젝트 하나로 둔다. 역할은 넷 링크가 정한다: 서버면 `SequenceReplicationServer`, 클라이언트면 `SequenceNetSessionComponent::ReplicationClient`, 링크가 없으면(혼자 하는 게임) 아무것도 하지 않는다.
 *          오브젝트 번호표는 플레이 시작 때 만들고 디렉터 · 폰과 같은 씬 문서에 둔다. 서버는 마지막 틱 그룹(`PostUpdate`)에서 보낸다 — 트리거가 이번 프레임에 튼 재생을
 *          같은 프레임에 보낸다. 클라이언트는 메시지를 게임 프레임 앞에서 받아 바로 틀고, 로컬 건너뛰기 요청은 틱 뒤에 보낸다.
 *          `Game_NetPairedAnimation` 의 세션 컴포넌트와 같은 꼴이다.
 *
 *          이 기능은 키트 `Game_NetSequence` 가 제공하며 자기 메시지 영역(`NetKitMessageRange::kSequence`)을 쓴다. 시작 · 늦은 참가 · 끝의 차례는 `NetLiveItemList` 가 정한다(`Game_NetPairedAnimation` 과 같은 부품).
 *
 *          - 판정은 서버가 한다. 트리거 계약의 진입은 모든 월드가 내지만 시퀀스 트리거는 클라이언트 월드에서 틀지 않는다(`SequenceTriggerComponent` 머리말 — 언리얼 `HasAuthority`).
 *            서버는 갱신마다 트리거 등록 칸에서 발동 수가 오른 트리거를 찾아 시작 메시지(재생 번호, 디렉터 · 활성자 오브젝트 번호, 대상, 서버의 지금 프레임)를 보낸다.
 *          - 대상. `Everyone` 은 연결된 모두, `Activator` 는 활성자 폰을 가진 연결 하나(`PawnComponent::findInputConnection` — 언리얼 `Client` RPC 의 소유 연결)다.
 *            가진 연결이 없는 폰(리슨 서버 호스트의 폰)이면 원격에 보낼 곳이 없다. 여러 플레이어의 `Activator` 재생은 함께 돈다 — 서버는 플레이어마다 시간만 재는 디렉터를 두고
 *            (`SequenceTriggerComponent::getPlays`), 클라이언트에는 씬의 디렉터 번호를 보내 자기 월드의 디렉터 하나로 튼다.
 *          - 시각. 시작은 서버 틱을 싣고, 받은 클라이언트는 그 뒤 흐른 시간만큼 바로 진행한다(`SequencePlayerComponent::advance` — 그 사이 이벤트도 쏜다). 지연 · 재전송만큼 늦게
 *            시작하면 지연이 다른 클라이언트끼리, 그리고 서버의 판(문 · 입력 막기)과 어긋난다.
 *          - 늦은 참가. 클라이언트가 월드에 들어오면 다음 갱신에서 재생 중인 `Everyone` 재생마다 그때의 프레임으로 시작을 그 연결에만 보낸다 — 클라이언트는 그 프레임부터 튼다
 *            (`SequencePlayerComponent::playFromFrame`, 지난 이벤트는 쏘지 않는다).
 *          - 끝. 서버의 디렉터가 재생을 멈추면(정상 끝 · 건너뛰기 · 멈춤) 끝 메시지를 대상에게 보내고, 클라이언트는 아직 재생 중이면 끝으로 건너뛴다(`skipToEnd`).
 *          - 건너뛰기는 서버가 검증한다. 클라이언트의 로컬 건너뛰기(`Cutscene.Skip`)는 그 클라이언트에서 바로 끝나고, `Activator` 재생이면 요청(재생 번호)을 서버에 보낸다.
 *            서버는 그 재생이 살아 있고 대상이 `Activator` 이며 요청한 연결이 그 폰을 가진 연결일 때만 서버의 재생을 끝낸다 — 다른 연결 · 모르는 번호 · `Everyone` 재생의 요청은
 *            셈만 하고 버린다(클라이언트가 보낸 값을 믿지 않는다). 클라이언트가 재생을 시작하게 하는 메시지는 없다.
 *          - 오브젝트 번호. 씬의 번호표(`NetObjectTableSubsystem`)다 — 디렉터 · 활성자에 번호가 없으면 서버가 오류를 남기고 보내지 않는다(다른 오브젝트에 조용히 묶지 않는다).
 *          - 진행 플래그. 서버만 적는다(트리거의 `_audience` 가 판 상태 · 플레이어 상태를 고른다). 클라이언트 월드는 틀기만 하고 플래그를 적지 않는다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Identity/IDAllocator.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Network/Session/NetMessageBodyCodec.h"
#include "Engine/World/Object/GameObject/ComponentHandle.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Kits/Feature/Network/NetKitMessageRange.h"
#include "Game/Framework/Runtime/Base/Network/NetSessionComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/SequenceTriggerComponent.h"

#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetLiveItemList.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Network/NetProtocol.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class INetPeers;
    class SceneIterationKey;
    class SequencePlayerComponent;

    /** @brief 재생 시작(서버 → 클라이언트) 본문입니다. 서버가 튼 재생 하나와 서버의 지금 프레임입니다. */
    REFLECT()
    struct SequenceNetStartBody
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _playID{ 0 }; ///< 서버가 매긴 재생 번호. 서버가 씬마다 1 부터 하나씩 올린다(앞 씬의 것은 라우터가 월드 세대로 가른다)
        PROPERTY()
        uint32 _frame{ 0 }; ///< 서버의 지금 프레임 — 늦은 참가는 여기부터 튼다
        PROPERTY()
        NetObjectID _director{ 0 }; ///< 시퀀스 플레이어를 가진 오브젝트
        PROPERTY()
        NetObjectID _activator{ 0 }; ///< 틀게 한 활성자(폰)
        PROPERTY()
        uint32 _serverTick{ 0 }; ///< `_frame` 이던 서버 틱(`SceneNetContextSubsystem::getServerTick`) — 받는 쪽이 그 뒤 흐른 만큼 따라잡는다
        PROPERTY( Min = 0, Max = 1 )
        uint8 _audience{ 0 }; ///< `SequenceTriggerAudience`
    };

    /** @brief 재생 끝(서버 → 클라이언트) 본문입니다. */
    REFLECT()
    struct SequenceNetEndBody
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _playID{ 0 };
    };

    /** @brief 건너뛰기 요청(클라이언트 → 서버) 본문입니다. 서버가 요청한 연결로 검증한다. */
    REFLECT()
    struct SequenceNetSkipRequestBody
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _playID{ 0 };
    };

    /** @brief 컷씬 재생 키트의 메시지 표입니다. 종류 · 마스크 · 와이어 버전은 표에서 나온다(`NetMessageTable`). 본문은 모두 스키마 결합형이다. */
    struct SW_KIT_API NetSequenceMessage
    {
        using Table = NetWorldMessageTable<NetKitMessageRange::kSequence,
                                           NetMessageBodyDesc<struct NetSequenceStartMessage, 0, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, SequenceNetStartBody>,
                                           // 시작 뒤에 닿아야 한다(같은 순서 채널)
                                           NetMessageBodyDesc<struct NetSequenceEndMessage, 1, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, SequenceNetEndBody>,
                                           NetLimitedMessageDesc<NetMessageBodyDesc<struct NetSequenceSkipRequestMessage, 2, NetMessageDirection::ToServer, NetChannelType::ReliableOrdered, SequenceNetSkipRequestBody>, NetRequestLimit::kCommand>>;

        /** @brief 메시지가 가리키는 감독 오브젝트 @p director 의 시퀀스 플레이어입니다. 오브젝트나 플레이어가 없으면 nullptr 입니다(서버 · 클라이언트가 같이 쓴다). */
        static SequencePlayerComponent* findDirectorPlayer( GameObjectManager& manager, const GameObjectHandle& director );
    };

    /**
     * @class SequenceReplicationServer
     * @brief 서버 쪽 — 새로 튼 재생의 시작을 대상에게, 끝난 재생의 끝을, 들어온 연결에는 재생 중인 전원 재생을 보내고, 건너뛰기 요청을 검증합니다.
     * @code
     *     server.initialize( &peers, &manager, key );         // key: 넷 세션 컴포넌트의 시작 훅이 넘긴 열쇠
     *     _subscription = router.registerHandler( &server ); // 연결 사건 · 건너뛰기 요청
     *     server.update();                                   // 트리거 · 디렉터 틱 뒤(마지막 틱 그룹) — 같은 프레임에 보낸다
     * @endcode
     */
    REFLECT( DevReflect )
    class SW_KIT_API SequenceReplicationServer : public NetTableHandler<SequenceReplicationServer, NetSequenceMessage::Table, NetMessageDirection::ToServer>
    {
    public:
        /** @brief 보낸 · 받은 횟수입니다. 테스트 · 확인 · 감시 값에 씁니다. */
        struct Stats
        {
            uint32 _startSentCount{ 0 };     ///< 서버 — 보낸 시작(연결 하나에 하나로 센다)
            uint32 _endSentCount{ 0 };       ///< 서버 — 보낸 끝(연결 하나에 하나로 센다)
            uint32 _unreplicableCount{ 0 };  ///< 서버 — 번호가 없어 보내지 않은 재생
            uint32 _sendRejectedCount{ 0 };  ///< 서버 — 연결이 메시지를 거절한 횟수
            uint32 _skipAcceptedCount{ 0 };  ///< 서버 — 검증을 지나 서버 재생을 끝낸 건너뛰기 요청
            uint32 _skipRejectedCount{ 0 };  ///< 서버 — 버린 건너뛰기 요청(모르는 번호 · 다른 연결 · 전원 재생)
            uint32 _startAppliedCount{ 0 };  ///< 클라이언트 — 튼 재생
            uint32 _startRejectedCount{ 0 }; ///< 클라이언트 — 틀지 못한 시작(번호 · 플레이어 없음, 로컬 폰이 아닌 활성자)
            uint32 _endAppliedCount{ 0 };    ///< 클라이언트 — 끝 메시지로 끝낸 재생
            uint32 _skipRequestCount{ 0 };   ///< 클라이언트 — 서버에 보낸 건너뛰기 요청
        };

        REFLECT_BODY( DevReflect );

        /** @brief 서버가 보낸 재생 하나입니다(테스트가 `_livePlay` 칸의 형식으로 쓴다). */
        struct Play
        {
            uint32                  _playID{ 0 };
            GameObjectHandle        _director{}; ///< 서버에서 이 재생을 도는 디렉터(플레이어만의 디렉터일 수 있다)
            GameObjectHandle        _activator{};
            NetObjectID             _directorNetID{ 0 }; ///< 클라이언트가 틀 씬 디렉터의 번호(트리거의 `getSequence`)
            NetObjectID             _activatorNetID{ 0 };
            int32                   _targetConnection{ constant::InvalidIndex::kInt32 }; ///< `Activator` 재생의 대상 연결(없으면 원격에 보낼 곳이 없다)
            SequenceTriggerAudience _audience{ SequenceTriggerAudience::Everyone };
        };

        SequenceReplicationServer();

        /** @brief @p pManager 의 씬 오브젝트를 번호표에 잡고, 지금 트리거들의 발동 수를 기준으로 시작합니다. 보낸 기록은 비웁니다. */
        void initialize( INetPeers* pHost, GameObjectManager* pManager, const SceneIterationKey& key );
        /** @brief 끝난 재생의 끝, 들어온 연결의 시작, 새 재생의 시작 순서로 보냅니다(게임 스레드, `NetLiveItemList::update`). */
        void update();

        NetHandleResult receive( NetMessageKey<NetSequenceSkipRequestMessage>, const NetMessageContext& context, const SequenceNetSkipRequestBody& body );
        /** @brief 다음 `update` 에서 재생 중인 전원 재생마다 시작을 그 연결에 보냅니다. */
        void onPeerEnteredWorld( int32 connectionID ) override;
        void onPeerLeftWorld( int32 connectionID ) override;

        const Stats& getStats() const { return _stats; }

    private:
        /** @brief 트리거 하나의 마지막으로 본 발동 수입니다. */
        struct SeenTrigger
        {
            TComponentHandle<SequenceTriggerComponent> _trigger{};
            uint32                                     _activationCount{ 0 };
        };

        /** @brief 디렉터가 멈춘 재생의 끝을 대상에게 보냅니다. */
        void sendEnd( const Play& play );
        void sendNewPlays();
        /** @brief 트리거의 새 재생 @p triggerPlay 를 보낼 재생으로 만듭니다. 디렉터 · 활성자에 번호가 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool tryMakePlay( const SequenceTriggerComponent& trigger, const SequenceTriggerPlay& triggerPlay, Play& outPlay );
        /** @brief 새 재생 하나의 시작을 대상에게 보내고 살아 있는 재생에 더합니다. */
        void startPlay( const SequenceTriggerComponent& trigger, const SequenceTriggerPlay& triggerPlay );
        /** @brief 재생의 시작 메시지를 씁니다(프레임은 서버 디렉터의 지금 프레임). 디렉터가 재생 중이 아니면 false 입니다. */
        [[nodiscard]] bool writeStart( const Play& play );
        /** @brief 쓴 메시지를 재생의 대상에게 보냅니다. 보낸 연결 수를 돌려줍니다. */
        uint32      sendToAudience( const Play& play );
        const Play* findPlay( uint32 playID ) const;

    private:
        PROPERTY( NoSave )
        NetLiveItemList<Play> _livePlay; ///< 시작을 보냈고 끝을 보내지 않은 재생과 늦게 들어온 연결
        vector<SeenTrigger>   _listSeenTrigger;
        Stats                 _stats;
        NetMessageWriter      _writer;
        INetPeers*            _pHost;
        GameObjectManager*    _pManager;
        IDAllocator<uint32>   _playIDAllocator;
    };

    /**
     * @class SequenceNetSessionComponent
     * @brief 씬 하나의 컷씬 재생 복제를 넷 링크에 잇습니다. 자세한 계약은 파일 머리말을 보세요.
     */
    REFLECT( Category = "Network", DisplayName = "Sequence Net Session", Tooltip = "Replicates the cutscenes this scene's sequence triggers play on the server over the world's network link" )
    class SW_KIT_API SequenceNetSessionComponent : public NetSessionComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate; ///< 트리거 · 디렉터의 틱 뒤에 보낸다 — 마지막 그룹에서 돈다.

        explicit SequenceNetSessionComponent( GameObject& owner );
        ~SequenceNetSessionComponent() override = default;

        const SequenceReplicationServer& getServer() const { return _server; }

    protected:
        void onNetSessionBegin( const SceneNetContext& link, GameObjectManager& manager, const SceneIterationKey& key ) override;
        void updateNetSession( GameObjectManager& manager ) override;

    private:
        /**
         * @class ReplicationClient
         * @brief 클라이언트 쪽입니다. 시작을 받아 그 프레임부터 원격 재생(`SequencePlayerComponent::playRemote`)으로 틀고, 끝을 받으면 끝으로 건너뛰며,
         *        로컬 건너뛰기 입력은 `Activator` 재생일 때 서버에 요청합니다.
         * @details 로컬 입력은 재생 상태를 직접 바꾸지 않는다. 서버가 검증해 끝을 보내야 끝난다(언리얼 컷씬 스킵의 서버 RPC 와 같은 자리). 메시지는 게임 프레임 앞(`NetSessionSubsystem::update`, 게임 스레드 · 틱 밖)에서 받는다. `update` 는 세션 컴포넌트의 틱 뒤 작업이 부른다.
         */
        class SW_KIT_API ReplicationClient : public NetTableHandler<ReplicationClient, NetSequenceMessage::Table, NetMessageDirection::ToClient>
        {
        public:
            ReplicationClient();

            void initialize( INetPeers* pHost, GameObjectManager* pManager, const SceneIterationKey& key );
            /** @brief 디렉터에 쌓인 건너뛰기 요청을 꺼내 `Activator` 재생마다 서버에 한 번 보냅니다(게임 스레드, 틱 밖). 전원 재생의 요청은 버린다. */
            void update();

            /** @brief 서버의 새 월드에 들어왔습니다 — 앞 월드의 재생 번호를 잊습니다(서버는 씬마다 1 부터 매긴다). */
            void            onWorldOpened( uint32 generation ) override;
            NetHandleResult receive( NetMessageKey<NetSequenceStartMessage>, const NetMessageContext& context, const SequenceNetStartBody& body );
            NetHandleResult receive( NetMessageKey<NetSequenceEndMessage>, const NetMessageContext& context, const SequenceNetEndBody& body );

        private:
            struct Play
            {
                GameObjectHandle        _director{};
                SequenceTriggerAudience _audience{ SequenceTriggerAudience::Everyone };
                uint8                   _bSkipRequested{ SW_FALSE }; ///< 서버에 건너뛰기 요청을 보냈다
                uint32                  _playID{ 0 };
            };

        private:
            vector<Play>       _listPlay;
            NetMessageWriter   _writer;
            INetPeers*         _pHost;
            GameObjectManager* _pManager;
        };

        PROPERTY( NoSave )
        SequenceReplicationServer _server;
        PROPERTY( NoSave )
        ReplicationClient _client;
    };
} // namespace sw
