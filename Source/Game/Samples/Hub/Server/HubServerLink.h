/**
 * @file HubServerLink.h
 * @brief 허브의 서버 쪽 망 잇기입니다 — 허브 규칙 · 원격 호출 · MMO 복제 · 진행 저장을 묶습니다. 서버 전용 코드라 이 폴더(`Server/`)에 둔다.
 * @details 공유 쪽(`IHubServer.h`)은 창구(`IHubServer` · `IHubServerFactory`)만 알고, 공장은 모듈 부분으로 공개한다(`HubServerFactory` — `HubServerLink.cpp` 끝).
 *          진행 저장소는 전용 서버의 온라인 조립 저장소다(`HubProfileStore` — 저장소 계약 `ServiceStore`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Memory/Memory.h"
#include "Core/Memory/WeakRef.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Network/Session/NetStatePiece.h"
#include "Engine/World/Scene/Streaming/StreamingCellGrid.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/RemoteCallServer.h"
#include "Game/Framework/Kits/Feature/Network/NetMMO/MMOReplicator.h"
#include "Game/Framework/Runtime/Online/Moderation/SessionKickServer.h"
#include "Game/Samples/Hub/Network/HubNetMessage.h"
#include "Game/Samples/Hub/Network/IHubServer.h"
#include "Game/Samples/Hub/Server/HubGroundItems.h"
#include "Game/Samples/Hub/Server/HubProfileStore.h"
#include "Game/Samples/Hub/Simulation/HubSimulation.h"

#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 서버 링크의 셈입니다(진단 · 테스트). */
    struct HubServerStats
    {
        uint64 _admittedCount{ 0 }; ///< 들인 접속
        uint64 _refusedCount{ 0 };  ///< 주체가 없거나 진행을 읽지 못해 받지 않은 접속
        uint64 _replacedCount{ 0 }; ///< 같은 계정이 다시 붙어 끊은 앞 접속
        uint64 _actionCount{ 0 };   ///< 판정한 행동
        uint64 _publishCount{ 0 };  ///< 복제기에 올린 복제 객체 갱신(`setNetObject`) — 바뀐 복제 객체만 센다
    };

    /**
     * @class HubServerLink
     * @brief 서버 쪽입니다. 허브 규칙 · 원격 호출 · MMO 복제 · 진행 저장을 묶습니다. 라우터에는 사건만 받는 처리기로 달린다(게임 영역, 마스크 0).
     */
    REFLECT( DevReflect )
    class HubServerLink final : public IHubServer
    {
    public:
        REFLECT_BODY( DevReflect );
        HubServerLink();
        ~HubServerLink() override;

        HubServerLink( const HubServerLink& )            = delete;
        HubServerLink& operator=( const HubServerLink& ) = delete;

        /**
         * @brief 허브를 세우고 라우터에 답니다. @p storeSource 는 진행 저장소를 찾는 곳이다(맡길 때마다 묻는다 — 온라인 조립은 리로드 · 종료마다 다시 선다).
         * @details 바닥의 아이템은 @p manager 의 씬에 선다 — 씬에 남은 떨군 것은 거두고 저장소의 것을 다시 세운다.
         * @return 규칙 · 관심 격자 · 복제 설정이 틀렸거나 라우터 등록이 겹치면 오류를 남기고 false 입니다(링크는 서지 않는다)
         */
        [[nodiscard]] bool initialize( INetPeers& peers, NetMessageRouter& router, const HubRules& rules, const StreamingCellGridDef& gridDef, HubServiceStoreSource storeSource, GameObjectManager& manager );
        /** @brief 접속한 모두의 진행을 저장소에 닿을 때까지 맡기고(`flushProfiles`) 라우터에서 뗍니다. 두 번 불러도 됩니다. */
        void shutdown() override;
        /**
         * @brief 접속한 모두의 진행을 맡기고 저장소에 모두 닿을 때까지 기다립니다 — 진행 저장소(온라인 조립)가 내려가기 직전에 부른다(`IServerKitLocator::subscribeBeforeWithdraw`).
         * @details 서버 종료는 조립을 링크보다 먼저 내린다. 그때의 저장은 갈 곳이 없어 마지막 진행을 잃으므로 여기서 미리 맡긴다. 모듈 리로드는 거꾸로 링크가 먼저 내려가
         *          `shutdown` 이 부른다(조립은 모듈이 내려가기 직전에 내린다). 한도(`ServiceStore::kStopDrain`)를 넘으면 오류를 남긴다.
         */
        void flushProfiles();
        /** @brief 저장소가 내려가기 직전의 알림 구독을 맡깁니다(`shutdown` 이 푼다). */
        void holdBeforeWithdraw( Subscription beforeWithdraw ) { _beforeWithdraw = std::move( beforeWithdraw ); }
        /** @brief 세션 추방의 설정입니다(`GameSettings::_minSessionKickVote`). `initialize` 앞에 부릅니다 — 부르지 않으면 추방을 쓰지 않습니다. */
        void setSessionKickPolicy( int32 minVoteCount, int32 maxBanCount )
        {
            _minSessionKickVote = minVoteCount;
            _maxSessionKickBan  = maxBanCount;
        }
        /** @brief 규칙 · 저장 · 복제를 한 틱 돌립니다. */
        void                       update( float32 deltaSeconds ) override;
        void                       collectAvatars( vector<HubAvatarSession>& outListSession ) const override;
        HubActionResult            moveAvatar( uint32 avatarID, const AbsolutePosition& position, StepSeconds stepSeconds, bool bRiding ) override { return _world.moveAvatar( avatarID, position, stepSeconds, bRiding ); }
        [[nodiscard]] Subscription registerEquipment( uint32 avatarID, int32 connectionID, CharacterEquipmentComponent& equipment ) override;
        void                       updateGroundItems() override;

    private:
        /** @brief 복제기에 마지막으로 올린 복제 객체 값입니다. 같으면 다시 올리지 않습니다(언리얼 Push Model · Iris 의 더티 표시 자리). */
        struct PublishedNetObject
        {
            AbsolutePosition _position{};
            int32            _stateValue{ 0 };
            NetObjectTypeID  _typeID; ///< 기본값이 없다 — 집합체 초기화의 셋째 값으로 받는다

            bool operator==( const PublishedNetObject& other ) const { return _position._value == other._position._value && _stateValue == other._stateValue && _typeID == other._typeID; }
            bool operator!=( const PublishedNetObject& other ) const { return ( *this == other ) == false; }
        };

        /** @brief 라우터에 다는 사건 처리기입니다 — 링크가 창구를 함께 상속하지 않고 멤버로 든다(기반은 하나). 게임 영역 마스크 0 으로 연결 사건만 받는다. */
        class NetEvents final : public INetMessageHandler
        {
        public:
            explicit NetEvents( HubServerLink& owner )
                : _owner{ owner }
            {
            }
            uint8                   getMessageRangeBase() const override { return NetMessageRange::kGame; }
            uint16                  getMessageTypeMask() const override { return 0; }
            NetMessageDirectionMask getMessageDirectionMask() const override { return NetMessageDirectionMask{}; }
            uint32                  getWireVersion() const override { return kNoMessageTable; } // 연결 사건만 받는다 — 게임 메시지는 키트 표(RemoteCall · MMO)가 싣는다
            void                    onConnectionOpened( int32 connectionID ) override { _owner.onConnectionOpened( connectionID ); }
            void                    onConnectionClosed( int32 connectionID, NetDisconnectReason reason ) override { _owner.onConnectionClosed( connectionID, reason ); }

        protected:
            NetHandleResult handleNetMessage( const NetMessageContext& context, BitReader& body ) override;

        private:
            HubServerLink& _owner;
        };

        /** @brief 허브 월드에 들어온 연결을 받는 처리기입니다. 월드 범위 표의 처리기는 연결 사건을 받지 못해 `NetEvents` 와 따로 둔다. 가방 메시지는 보내기만 한다. */
        class BagEvents final : public NetTableHandler<BagEvents, HubNetMessage::Table, NetMessageDirection::ToServer>
        {
        public:
            explicit BagEvents( HubServerLink& owner )
                : _owner{ owner }
            {
            }
            void onPeerEnteredWorld( int32 connectionID ) override { _owner.markBagPending( connectionID ); }

        private:
            HubServerLink& _owner;
        };

        /** @brief 접속 하나의 폰 가방과, 마지막으로 진행에 적고 보낸 때의 번호입니다. */
        struct PlayerBag
        {
            WeakRef<CharacterEquipmentComponent> _equipment{};
            uint32                               _bagRevision{ 0 };
            uint32                               _equipmentRevision{ 0 };
            uint32                               _savedReportCount{ 0 };
            uint32                               _sentReportCount{ 0 };
            uint8                                _bOpened{ SW_FALSE };       ///< 저장된 가방을 읽었는지 확인했다
            uint8                                _bStatePending{ SW_FALSE }; ///< 주인이 아직 지금 가방을 받지 못했다
            uint8                                _bUnreadable{ SW_FALSE };   ///< 저장된 가방을 읽지 못했다 — 다음 갱신이 접속을 끊는다
        };

    public:
        /** @brief 들인 접속 하나 — 세션 객체와 그 세션 대상 등록입니다. 등록이 뒤 멤버라 대상보다 먼저 내린다. */
        struct AdmittedPlayer
        {
            unique_ptr<HubPlayerController> _pAgent;
            Subscription                    _sessionTarget;
            PlayerBag                       _bag{};
            uint8                           _bBagChanged{ SW_FALSE }; ///< 지난 바닥 맞춤 뒤에 가방이 바뀌었다 — 바닥이 바뀌었으면 함께 저장한다
        };

    private:
        /** @brief 읽힌 진행으로 아바타를 세우고 세션 대상으로 등록합니다. 그 사이 연결이 닫혔으면 버립니다. */
        void completeAdmission( const HubProfileLoad& load );
        /** @brief 계정 @p accountID 의 진행을 읽는 중인 연결입니다. 없으면 음수입니다. */
        int32 findPendingConnection( uint64 accountID ) const;
        /** @brief 들이지 않을 연결을 끊고 그 계정을 놓습니다(들인 계정은 `releaseAgent` 가 놓는다). */
        void rejectAdmission( int32 connectionID, uint64 accountID );
        /** @brief 진행을 쓰고 아바타를 내보냅니다. */
        void releaseAgent( int32 connectionID );
        void sendProgress( const HubPlayerController& agent );
        /**
         * @brief 폰의 가방이 바뀌었으면 아바타의 진행에 적고, 바뀐 상태와 명령 결과를 주인에게 보냅니다. 폰이 없거나 시작 전이면 마지막으로 적은 가방이 남습니다.
         * @details 저장된 가방을 읽지 못했으면 오류를 남기고 진행의 가방을 그대로 둔다. 그 접속은 `update` 가 끊는다.
         */
        void syncBag( int32 connectionID, AdmittedPlayer& player );
        /** @brief 줄 선 가방 소식을 신뢰 창이 받는 만큼 보냅니다. */
        void flushBagQueue();
        /**
         * @brief 들인 모두의 가방과 바닥을 맞춥니다. 바닥이 바뀌었으면 그 사이 가방이 바뀐 사람들의 진행과 함께 저장을 맡깁니다.
         * @details 진행을 저장하는 길은 모두 이것을 먼저 부른다. 한 사람만 맞추면 그가 버린 것이 바닥 레코드에 들기 전에 진행만 저장된다.
         */
        void syncBags();
        /** @brief 들인 접속 가운데 계정 @p accountID 의 연결입니다. 없으면 음수입니다. */
        int32 findConnection( uint64 accountID ) const;
        /** @brief 들인 접속을 저장하고 끊습니다. */
        void disconnectPlayer( int32 connectionID, NetLinger linger );
        /** @brief 그 연결이 월드에 새로 들어왔습니다 — 다음 맞춤이 가방을 처음부터 보냅니다. */
        void markBagPending( int32 connectionID );
        void saveAll();
        /** @brief 끝난 저장소 일을 거두고 읽힌 진행의 연결을 들입니다. 진 교환의 접속은 끊고 바닥을 다시 읽습니다. */
        void pollProfiles();
        /** @brief 규칙의 전리품 카탈로그를 읽습니다. 놓을 것이 적은 표가 없거나 아이템을 놓을 프리팹이 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool loadLoot();
        /** @brief 쓰러지거나 캐인 것의 표를 굴려 줍니다. 버섯은 캔 사람의 가방에 들고(자리가 없으면 바닥), 짐승의 것은 바닥에 떨어집니다. */
        void giveLoot();
        /** @brief 아바타 @p avatarID 의 시작한 폰 가방입니다. 없으면 nullptr 입니다. */
        CharacterEquipmentComponent* findBag( uint32 avatarID ) const;
        /** @brief 씬의 바닥을 거두고 저장소의 것을 다시 읽게 합니다. 읽은 것은 `updateGroundItems` 가 세운다. */
        void reloadGround();
        /** @brief 복제 객체(아바타 · 놓인 것) 가운데 지난번 올린 값과 다른 것만 이번 틱 상태로 올립니다. */
        void publishNetObjects();
        /** @brief 복제 객체 하나를 올립니다. 지난번 올린 값과 같으면 아무것도 하지 않습니다. */
        void publishNetObject( uint32 netObjectID, const PublishedNetObject& value, float32 importance );
        /** @brief 복제 객체를 복제기에서 내립니다. 올린 적이 없으면 아무것도 하지 않습니다. */
        void removePublishedNetObject( uint32 netObjectID );
        /** @brief 아바타 행동 하나의 판정을 알립니다(`HubPlayerController` 의 `Server` 함수 몸이 부른다). */
        void reportAction( HubPlayerController& agent, HubActionResult result );
        /** @brief 아바타의 공격 재사용 대기가 끝나는 월드 서버 틱입니다(대기가 없으면 지금 틱). */
        uint32 computeAttackReadyTick( uint32 avatarID ) const;
        /** @brief 연결이 열렸습니다 — 주체(계정)로 들입니다(라우터 사건 · 핫 리로드 뒤 붙어 있는 연결). */
        void onConnectionOpened( int32 connectionID );
        /**
         * @brief 연결을 계정 @p accountID 로 들입니다 — 진행 읽기를 맡기고, 읽히면 아바타를 세운다. 계정이 0 이면 받지 않고 끊습니다.
         * @details 연결 열림(`onConnectionOpened`)이 주체로 부른다. 테스트는 주체 없는 루프백 연결에 계정을 직접 넘긴다.
         */
        FUNCTION( TestCallable )
        void acceptConnection( int32 connectionID, uint64 accountID );
        /** @brief 연결이 닫혔습니다 — 읽는 중이면 버리고, 들인 아바타는 진행 쓰기를 맡기고 내보냅니다. */
        FUNCTION( TestCallable )
        void onConnectionClosed( int32 connectionID, NetDisconnectReason reason );

    private:
        PROPERTY( NoSave )
        HubSimulation _world;
        PROPERTY( NoSave )
        HubProfileStore _profiles;
        NetEvents       _netEvents;
        BagEvents       _bagEvents;
        PROPERTY( NoSave )
        RemoteCallServer  _remoteCalls; ///< 테스트가 개발 구성 칸으로 호출 통계를 읽는다
        StreamingCellGrid _grid;        ///< 복제기보다 먼저 선언한다 — 복제기가 빌려 쓴다
        MMOReplicator     _replicator;
        PROPERTY( NoSave )
        unordered_map<int32, AdmittedPlayer>      _mapAgent;          ///< 연결 → 들인 접속
        unordered_map<int32, uint64>              _mapPendingAccount; ///< 진행을 읽는 중인 연결 → 계정
        vector<HubProfileLoad>                    _listLoadScratch;
        vector<uint8>                             _listStateScratch;
        NetMessageWriter                          _bagWriter;
        NetStateSendQueue                         _bagQueue; ///< 아직 다 보내지 못한 가방 소식(`HubBagBody` 바이트)
        HubGroundItems                            _groundItems;
        SharedAssetRef<LootCatalog>               _pLoot; ///< 놓을 것이 표를 적었을 때만 있다
        DeterministicRandom32                     _lootRandom;
        optional<HubGroundRecord>                 _loadedGround;     ///< 읽혔고 아직 세우지 않은 바닥
        unordered_map<uint32, PublishedNetObject> _mapPublished;     ///< 복제 객체 id → 복제기에 마지막으로 올린 값
        vector<Subscription>                      _listSubscription; ///< 라우터 등록. 처리기들보다 뒤에 선언한다 — 먼저 풀린다
        PROPERTY( NoSave )
        HubServerStats          _stats;
        Subscription            _beforeWithdraw; ///< 저장소가 내려가기 직전의 알림(`flushProfiles`)
        SessionKickServer       _sessionKick;    ///< 투표 추방 · 세션 재입장 차단(허브 서버에는 방장이 없다)
        int32                   _minSessionKickVote;
        int32                   _maxSessionKickBan;
        INetPeers*              _pPeers;
        const NetMessageRouter* _pRouter; ///< 월드의 서버 시계(`getWorldClock`)를 읽는다. 서 있는 동안만 있다
        Countdown               _autosaveTimer;
        uint8                   _bGroundReady;   ///< 저장소의 바닥이 씬에 섰다 — 그 뒤부터 바닥의 변화를 저장한다
        uint8                   _bGroundLoadDue; ///< 저장소가 서면 바닥 읽기를 맡긴다
    };
} // namespace sw
