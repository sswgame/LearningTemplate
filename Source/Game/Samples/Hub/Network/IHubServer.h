/**
 * @file IHubServer.h
 * @brief 허브의 서버 · 클라이언트 망 잇기입니다 — 반사 함수 호출(`RemoteCall`)로 행동을 서버에 청하고, MMO 복제(`MMOReplicator`)로 근처의 짐승 · 버섯 · 아바타를 받습니다.
 * @details - 세션 대상: 연결마다 `HubPlayerController` 하나가 양쪽의 id 0 이다(언리얼 PlayerController 자리). 클라이언트는 `Server` 함수(공격 · 채집 · 파티)를 부르고,
 *            서버는 그 결과와 진행을 `Client` 함수로 알린다. 행동의 판정은 서버의 `HubSimulation` 가 한다 — 클라이언트는 결과를 보여 줄 뿐이다.
 *          - 검증 짝(`validate*`)은 지어낸 번호 · 자기 초대 같은 조작만 거른다(실패하면 연결을 끊는다). 사거리 · 재사용 대기 같은 게임 규칙은 결과로 알린다.
 *          - 계정: 접속 인증기의 주체(`INetPeers::getConnectionPrincipal`, 게임 접속 티켓의 계정)만 쓴다. 주체가 없는 연결(자격 없이 붙은)은 경고하고 끊는다.
 *            클라이언트가 보낸 이름으로 계정을 고르면 남의 진행을 가져갈 수 있다. 같은 계정이 다시 붙으면 앞 연결을 저장한 뒤 끊는다(재접속이 옛 연결을 기다리지 않는다).
 *          - 저장: 접속 끝 · 주기(`HubRules::_autosave`) · 서버 내림에 쓴다. 읽기는 접속 때 한 번이다(서버 전용 `Server/HubProfileStore`).
 *          - 서버 링크(`Server/HubServerLink`)는 서버 전용 코드라 여기에는 공유 창구(`IHubServer` · `IHubServerFactory`)만 둔다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Delegate/WeakRef.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/WorldOrigin.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/RemoteCallClient.h"
#include "Game/Framework/Kits/Feature/Network/NetMMO/MMOReplicator.h"
#include "Game/Samples/Hub/Network/HubBagMessage.h"
#include "Game/Samples/Hub/Network/HubNetIDs.h"
#include "Game/Samples/Hub/Simulation/HubSimulation.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class CharacterEquipmentComponent;
    class NetMessageRouter;
    struct StreamingCellGridDef;

    /**
     * @brief 연결 하나의 세션 객체입니다. 서버에서는 그 연결의 아바타를 움직이고, 클라이언트에서는 서버가 알린 진행을 들고 있습니다.
     * @details 같은 형식이 양쪽에 있다(언리얼 PlayerController 처럼). `Server` 함수 몸은 서버에서만, `Client` 함수 몸은 클라이언트에서만 불린다(`RemoteCall` 이 역할로 막는다).
     */
    REFLECT()
    struct HubPlayerController
    {
        REFLECT_BODY();

        // 서버가 알린 값(클라이언트). 감시 값과 개발 명령이 읽는다
        PROPERTY()
        uint32 _avatarID{ 0 };
        PROPERTY()
        int32 _shownLevel{ 0 };
        PROPERTY()
        int32 _shownExperience{ 0 };
        PROPERTY()
        int32 _shownCoins{ 0 };
        PROPERTY()
        int32 _shownHerbCount{ 0 };
        PROPERTY()
        int32 _shownDefeatCount{ 0 };
        PROPERTY()
        int32 _shownPartySize{ 0 };
        PROPERTY()
        uint32 _pendingInviteFromID{ 0 };
        PROPERTY()
        HubActionResult _lastResult{ HubActionResult::Ok };
        PROPERTY()
        int32 _resultCount{ 0 };
        PROPERTY()
        uint32 _attackReadyTick{ 0 }; ///< 다음 공격을 받아 주는 월드 서버 틱(`SceneNetContextSubsystem::getServerClock`)

        HubSimulation*                                          _pWorld{ nullptr };                               ///< 서버 — 판정하는 허브. 클라이언트는 비어 있다
        Delegate<void( HubPlayerController&, HubActionResult )> _onAction{};                                      ///< 서버 — 판정을 알릴 곳(서버 링크)
        int32                                                   _connectionID{ constant::invalid_index::kInt32 }; ///< 서버 — 이 객체의 연결

        /** @brief 짐승 하나를 칩니다. */
        FUNCTION( Server, Reliable, Validate )
        void attackCreature( uint32 creatureID );
        /** @brief 짐승 번호가 허브의 짐승 번호인지 봅니다(지어낸 번호는 조작이다). */
        FUNCTION()
        bool validateAttackCreature( uint32 creatureID ) const;

        /** @brief 버섯 하나를 캡니다. */
        FUNCTION( Server, Reliable, Validate )
        void gatherHerb( uint32 herbID );
        FUNCTION()
        bool validateGatherHerb( uint32 herbID ) const;

        /** @brief 다른 아바타를 파티에 부릅니다. */
        FUNCTION( Server, Reliable, Validate )
        void inviteToParty( uint32 avatarID );
        /** @brief 아바타 번호 꼴이고 자기가 아닌지 봅니다. */
        FUNCTION()
        bool validateInviteToParty( uint32 avatarID ) const;

        /** @brief 받은 초대를 받아들입니다. */
        FUNCTION( Server, Reliable, Validate )
        void acceptPartyInvite( uint32 leaderAvatarID );
        /** @brief 파티장 번호가 아바타 번호 꼴이고 자기가 아닌지 봅니다(초대가 있는지는 게임 규칙이라 몸이 답한다). */
        FUNCTION()
        bool validateAcceptPartyInvite( uint32 leaderAvatarID ) const;
        /** @brief 파티를 떠납니다. */
        FUNCTION( Server, Reliable )
        void leaveParty();

        /** @brief 서버가 알린 진행과 파티입니다. */
        FUNCTION( Client, Reliable )
        void receiveProgress( uint32 avatarID, int32 level, int32 experience, int32 coins, int32 herbCount, int32 defeatCount, int32 partySize, uint32 inviteFromID );
        /** @brief 서버가 판정한 행동 결과와, 공격 재사용 대기가 끝나는 월드 서버 틱입니다(대기가 없으면 지금 틱). */
        FUNCTION( Client, Reliable )
        void receiveActionResult( HubActionResult result, uint32 attackReadyTick );
    };

    /** @brief 복제 객체의 종류 번호입니다(서버가 올리고 클라이언트 보기가 가른다). */
    struct HubNetObjectTypeID
    {
        static constexpr NetObjectTypeID kAvatar   = HubNetTypes::get<HubNetObjectType::HubAvatar>();
        static constexpr NetObjectTypeID kCreature = HubNetTypes::get<HubNetObjectType::HubCreature>();
        static constexpr NetObjectTypeID kHerb     = HubNetTypes::get<HubNetObjectType::HubHerb>();
        /** @brief 허브 클라이언트의 MMO 보기(`MMOClientView`)가 받는 타입 번호입니다. 폰 · 사격장 번호는 같은 표에 있어도 MMO 새로 보임으로는 받지 않는다. */
        static constexpr NetObjectTypeSet kMMOTypes{ kAvatar, kCreature, kHerb };
    };

    /**
     * @brief 복제 객체 하나의 상태 바이트입니다. 칸 선언(`Replicated`)이 곧 바이트다(`ReplicatedLayout`). 칸을 바꾸면 와이어 버전이 바뀐다(`HubGame::onRegisterReplicatedTypes`).
     * @details 위치와 종류 번호는 MMO 복제 객체 칸(`MMONetObject::_position` · `_typeID`)이 싣는다. 종류를 여기 또 실으면 받는 쪽이 검증하지 않은 둘째 번호를 견주게 된다.
     */
    REFLECT()
    struct HubNetObjectState
    {
        REFLECT_BODY();

        PROPERTY( Replicated )
        int32 _stateValue{ 0 }; ///< 아바타는 레벨, 짐승은 체력, 버섯은 1
    };

    /** @brief 들인 접속 하나의 아바타입니다(`IHubServer::collectAvatars`) — 서버의 폰이 접속마다 서고 거두어지는 기준이다. */
    struct HubAvatarSession
    {
        AbsolutePosition _position{};                                      ///< 아바타의 지금 자리(들일 때는 저장된 자리)
        uint32           _avatarID{ 0 };                                   ///< 복제 객체 id 로도 쓴다
        int32            _connectionID{ constant::invalid_index::kInt32 }; ///< 그 아바타를 조종하는 연결
    };

    /**
     * @class IHubServer
     * @brief 서버 쪽 허브(서버 링크)의 공유 창구입니다. 구현은 서버 전용 폴더(`Server/HubServerLink`)에 있고, 씬 오브젝트는 공장(`IHubServerFactory`)으로만 만든다 —
     *        클라이언트 구성에는 서버 코드가 없다(키트의 `Server/` 와 같은 갈림, 언리얼 `WITH_SERVER_CODE` 자리).
     */
    class IHubServer
    {
    public:
        virtual ~IHubServer() = default;
        /** @brief 규칙 · 저장 · 복제를 한 틱 돌립니다. */
        virtual void update( float32 deltaSeconds ) = 0;
        /** @brief 접속한 모두의 진행 쓰기를 맡기고 라우터에서 뗍니다. 두 번 불러도 됩니다. */
        virtual void shutdown() = 0;
        /** @brief 들인 접속의 아바타를 아바타 번호 차례로 채웁니다(먼저 비운다). */
        virtual void collectAvatars( vector<HubAvatarSession>& outSessions ) const = 0;
        /** @brief 서버가 움직인 폰의 자리를 아바타에 옮깁니다(`HubSimulation::moveAvatar`). 규칙이 받지 않으면 부르는 쪽이 폰을 되돌린다. */
        virtual HubActionResult moveAvatar( uint32 avatarID, const AbsolutePosition& position, StepSeconds stepSeconds, bool bRiding ) = 0;
        /**
         * @brief 서버 폰의 장비를 원격 대상으로 올리고 저장된 가방을 넣습니다. 대상 id 는 아바타 번호 @p avatarID 이고, 연결 @p connectionID 만 그 가방 명령을 부를 수 있습니다.
         * @details 그 뒤 가방이 바뀌면 링크가 진행에 적고 주인에게 보낸다. 저장된 가방을 읽지 못하면 덮어쓰지 않고 그 접속을 끊는다.
         * @return 등록을 소유하는 구독입니다. 올리지 못하면 오류를 남기고 비어 있습니다
         */
        [[nodiscard]] virtual Subscription registerEquipment( uint32 avatarID, int32 connectionID, CharacterEquipmentComponent& equipment ) = 0;
    };

    /** @class IHubServerFactory @brief 서버 링크를 만드는 쪽입니다(서버 코드의 모듈 부분 — 클라이언트 구성에는 없다). */
    class IHubServerFactory
    {
    public:
        virtual ~IHubServerFactory() = default;
        /** @brief 허브를 세우고 라우터에 답니다. 진행 저장소는 전용 서버의 온라인 조립 저장소다. 세우지 못하면 오류를 남기고 비어 있습니다. */
        [[nodiscard]] virtual unique_ptr<IHubServer> createServer( INetPeers& peers, NetMessageRouter& router, const HubRules& rules, const StreamingCellGridDef& gridDef ) = 0;
    };

    /**
     * @class HubClientLink
     * @brief 클라이언트 쪽입니다. 세션 대상(id 0)에 서버가 알린 진행이 쌓이고, 행동은 `Server` 함수 호출로 청합니다.
     */
    class HubClientLink final
    {
    public:
        HubClientLink();

        HubClientLink( const HubClientLink& )            = delete;
        HubClientLink& operator=( const HubClientLink& ) = delete;

        [[nodiscard]] bool initialize( INetPeers& peers, NetMessageRouter& router );
        void               shutdown();
        /** @brief 서버의 거절 알림을 로그로 남깁니다. */
        void update();

        /** @brief 세션 대상의 `Server` 함수를 부릅니다. 보내지 못하면 0 입니다(`RemoteCallClient::callServer`). */
        uint32 callServerFunction( string_view functionName, const vector<ReflectedValue>& arguments );
        /** @brief 서버에 선 자기 폰의 장비(`CharacterEquipmentComponent`)에서 가방 명령을 부릅니다. 아바타를 아직 받지 못했거나 보내지 못하면 0 입니다. */
        uint32 callEquipmentFunction( string_view functionName, const vector<ReflectedValue>& arguments );
        /** @brief 이 클라이언트에서 서버의 자기 가방을 비출 장비 @p bag 을 겁니다. 링크가 서 있는 동안 그 가방 명령은 서버로 가고, 서버가 보낸 상태 · 결과가 그 가방에 적힙니다. */
        void bindBag( CharacterEquipmentComponent& bag );

        bool                       isActive() const { return _bActive != SW_FALSE; }
        const HubPlayerController& getPlayerController() const { return _agent; }
        const MMOClientView&       getView() const { return _view; }

    private:
        /** @brief 서버가 보낸 가방 소식을 건 장비에 적는 처리기입니다. */
        class BagUpdates final : public NetTableHandler<BagUpdates, HubBagMessage::Table, HubBagMessage::Update>
        {
        public:
            explicit BagUpdates( HubClientLink& owner )
                : _owner{ owner }
            {
            }
            NetHandleResult receive( HubBagMessage::Update, const NetMessageContext& context, const HubBagBody& body );

        private:
            HubClientLink& _owner;
        };

        /** @brief 건 장비의 명령을 서버로 보냅니다(`CharacterEquipmentComponent::setRemoteSender`). */
        bool sendBagCommand( string_view functionName, const vector<ReflectedValue>& arguments );

    private:
        HubPlayerController                  _agent;
        RemoteCallClient                     _remoteCalls;
        MMOClientView                        _view;
        BagUpdates                           _bagUpdates;
        WeakRef<CharacterEquipmentComponent> _bag; ///< 서버의 가방을 비추는 장비(`bindBag`)
        vector<RemoteCallRejectedBody>       _rejectScratchList;
        vector<MMOClientEvent>               _eventScratchList;
        vector<Subscription>                 _subscriptions;
        Subscription                         _targetSubscription;  ///< 원격 호출 대상 `_agent` 의 등록
        uint32                               _lastBagCallSequence; ///< 마지막 가방 명령의 호출 순번. 호출 층의 거절이 이 명령의 것인지 가른다
        uint8                                _bActive;
    };
} // namespace sw
