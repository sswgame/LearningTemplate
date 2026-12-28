/**
 * @file HubPickupReplication.h
 * @brief 허브 서버의 바닥에 놓인 것(버린 아이템)을 클라이언트에 보입니다. 서버는 플레이 중 생긴 픽업마다 복제 객체 칸을 주고, 클라이언트는 받은 프리팹으로 모습만 세웁니다.
 * @details 줍기는 클라이언트가 하지 않는다. 클라이언트의 모습은 빈 픽업이라 아무도 줍지 못하고, 주울 때는 서버 오브젝트의 이름을 `CharacterEquipmentComponent::pickUpItem` 으로 보내 서버가 거리와 자리를 본다.
 *          무엇이 들었는지(아이템 id · 수)는 보내지 않는다. 모습은 프리팹이 정하고 내용은 주운 사람의 가방 상태로 간다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/RemotePawnTable.h"
#include "Game/Samples/Hub/Network/HubNetIDs.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class HubPawnNetSession;
    class ReplicationClient;

    /** @brief 바닥에 놓인 것 하나의 복제 객체 상태입니다. 칸을 바꾸면 와이어 버전이 바뀐다(`HubGame::onRegisterReplicatedTypes`). */
    REFLECT()
    struct HubPickupState
    {
        REFLECT_BODY();

        PROPERTY( Replicated, Min = -32768, Max = 32768, Step = 0.01 )
        float3 _position{}; ///< 절대 자리(m, 1 cm 간격)

        PROPERTY( Replicated, MaxCount = 64 )
        string _name{}; ///< 서버 오브젝트의 이름. 줍기 명령이 이 이름을 되돌려 보낸다

        PROPERTY( Replicated, MaxCount = 160 )
        string _prefabPath{}; ///< 모습 프리팹(`PickupComponent::getSpawnPrefab`)

        PROPERTY( Replicated )
        uint8 _teleportCount{ 0 }; ///< 칸을 다시 쓴 번호. 다르면 같은 칸이라도 다른 물건이다
    };

    /**
     * @class HubPickupReplication
     * @brief 바닥에 놓인 것의 복제입니다. `HubPawnReplicationComponent` 가 들고, 서버 틱마다 `publish`, 클라이언트 프레임마다 `applyVisible` 을 부릅니다.
     */
    class HubPickupReplication
    {
    public:
        static constexpr NetObjectTypeID kTypeID = HubNetTypes::get<HubNetObjectType::HubPickup>();

        HubPickupReplication();

        /** @brief 서버 — 사라진 것의 칸을 비우고, 새로 놓인 것에 칸을 주고, 놓인 것을 모두 이번 틱에 올립니다. 칸이 모자라면 오류를 한 번 남기고, 넘은 것은 칸이 빌 때까지 보이지 않습니다. */
        void publish( GameObjectManager& manager, HubPawnNetSession& session );
        /** @brief 클라이언트 — 보이는 복제 객체 @p visibleNetObjectIDs(오름차순) 에 맞춰 모습을 세우고 거둡니다. */
        void applyVisible( GameObjectManager& manager, const ReplicationClient& client, const vector<uint32>& visibleNetObjectIDs );
        /** @brief 클라이언트 — 씬 자리 @p localPosition 에서 가장 가까운 것의 서버 이름입니다. 보이는 것이 없으면 nullptr 입니다. */
        const string* findNearestName( const GameObjectManager& manager, const float3& localPosition ) const;
        /** @brief 클라이언트가 세운 모습을 없애고 칸을 모두 비웁니다. */
        void stop( GameObjectManager& manager );
        /** @brief 씬이 끝날 때 칸만 비웁니다. 모습은 씬과 함께 사라집니다. */
        void clear();

    private:
        /** @brief 서버의 복제 객체 칸입니다. 칸 차례 + `kHubPickupIDs._first` 가 복제 객체 id 다. */
        struct ServerSlot
        {
            uint64 _objectID{ 0 };      ///< 0 이면 빈 칸
            uint8  _teleportCount{ 0 }; ///< 칸을 비울 때마다 오른다
        };

        /** @brief 클라이언트에 세운 모습입니다. */
        struct RemotePickup
        {
            string           _name{};
            GameObjectHandle _object{};
            uint32           _netObjectID{ 0 };
            uint8            _teleportCount{ 0 };
        };

        void assignSlots( GameObjectManager& manager );
        void spawnRemote( GameObjectManager& manager, const HubPickupState& state, RemotePickup& outRemote ) const;

    private:
        vector<ServerSlot>            _slots;
        RemotePawnTable<RemotePickup> _remoteTable;
        vector<uint8>                 _bytesScratch;
        uint8                         _bOverflowReported;
    };
} // namespace sw
