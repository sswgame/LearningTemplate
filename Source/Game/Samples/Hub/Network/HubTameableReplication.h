/**
 * @file HubTameableReplication.h
 * @brief 허브 서버의 길들일 수 있는 생물을 클라이언트에 보입니다. 야생의 자리 · 걸음뿐 아니라 길든 사실 · 주인 · 충성도 · 명령 · 체력 · 성장(경험치)이 접속한 모두에게 같게 보입니다.
 * @details 생물은 서버만 세우고 움직이고 판정한다. 클라이언트는 같은 목록의 프리팹으로 모습을 세우고 받은 상태를 `TameableComponent::applyReplicated` 로 적는다(언리얼의 복제된 폰과 `OnRep_` 자리).
 *          무엇을 어디에 둘지는 씬의 목록(`HubPawnReplicationComponent::_listWildCreature`) 하나이고, 그 차례가 복제 객체 id 다. 그래서 프리팹 경로를 보내지 않는다.
 *          혼자 하는 허브에는 세우지 않는다(복제기가 서지 않는다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/RemotePawnTable.h"
#include "Game/Framework/Runtime/Gameplay/Taming/TameableComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    class PawnNetSession;
    class ReplicationClient;

    /** @brief 허브에 사는 길들일 수 있는 생물 하나입니다. */
    REFLECT()
    struct HubWildCreatureDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Prefab of the creature; it needs a scene root, a Character Movement and a Tameable component" )
        AssetRef<PrefabAsset> _prefab;
        PROPERTY( Units = m, Tooltip = "Where the wild creature stands, and stands again after it died or its owner left" )
        float3 _position{};
    };

    /** @brief 아바타 하나와 이 월드에서 그 몸입니다. 서버는 접속마다 세운 폰, 클라이언트는 자기 폰과 남의 모습이다. */
    struct HubAvatarBody
    {
        GameObjectHandle _object{};
        uint32           _avatarID{ 0 };
    };

    /** @brief 생물 하나의 복제 객체 상태입니다. 칸을 바꾸면 와이어 버전이 바뀐다(`HubGame::onRegisterReplicatedTypes`). */
    REFLECT()
    struct HubTameableState
    {
        REFLECT_BODY();

        PROPERTY( Replicated, Min = -32768, Max = 32768, Step = 0.01 )
        float3 _position{}; ///< 절대 자리(m, 1 cm 간격)

        PROPERTY( Replicated, Min = -3.2, Max = 3.2, Step = 0.001 )
        float32 _yaw{ 0.0f }; ///< 라디안, [-π, π] 로 감은 값

        PROPERTY( Replicated )
        TamedCreatureState _tamed{};

        PROPERTY( Replicated )
        uint32 _ownerAvatarID{ 0 }; ///< 0 이면 야생이다

        PROPERTY( Replicated )
        uint8 _teleportCount{ 0 }; ///< 자리에 다시 세운 번호. 다르면 같은 칸이라도 다른 생물이다
    };

    /**
     * @class HubTameableReplication
     * @brief 길들일 수 있는 생물의 복제입니다. `HubPawnReplicationComponent` 가 들고, 서버 틱마다 `publish`, 클라이언트 프레임마다 `applyVisible` 을 부릅니다.
     */
    class HubTameableReplication
    {
    public:
        /**
         * @brief 서버 — 빈 자리에 생물을 세우고 모두 이번 틱에 올립니다.
         * @details 주인의 몸이 @p listBody 에 없으면(접속이 끝났다) 그 생물을 거두고 야생을 다시 세운다.
         *          shortcut: 길든 생물은 접속이 끝나면 사라진다. 보관함(`TamingRosterComponent`)을 계정 진행에 실을 때 거두는 자리에서 보관으로 바꾼다.
         */
        void publish( GameObjectManager& manager, PawnNetSession& session, const vector<HubWildCreatureDef>& listCreature, const vector<HubAvatarBody>& listBody );
        /** @brief 클라이언트 — 보이는 복제 객체 @p listVisibleNetObjectID(오름차순) 에 맞춰 모습을 세우고 거두고, 자리와 길든 상태를 적습니다. */
        void applyVisible( GameObjectManager& manager, const ReplicationClient& client, const vector<HubWildCreatureDef>& listCreature, const vector<HubAvatarBody>& listBody,
                           const vector<uint32>& listVisibleNetObjectID );
        /** @brief 서버의 생물과 클라이언트의 모습을 없애고 칸을 모두 비웁니다. */
        void stop( GameObjectManager& manager );
        /** @brief 씬이 끝날 때 칸만 비웁니다. 몸은 씬과 함께 사라집니다. */
        void clear();

    private:
        /** @brief 서버의 생물 하나입니다. 칸 차례 + `kHubNetIDRanges._tameables._first` 가 복제 객체 id 다. */
        struct ServerSlot
        {
            GameObjectHandle _object{};
            uint8            _teleportCount{ 0 };
            uint8            _bRefused{ SW_FALSE }; ///< 프리팹이 생물을 세우지 못했다. 틱마다 다시 시도하지 않는다
        };

        /** @brief 클라이언트에 세운 모습입니다. */
        struct RemoteCreature
        {
            GameObjectHandle _object{};
            uint32           _netObjectID{ 0 };
            uint8            _teleportCount{ 0 };
        };

        /** @brief @p def 의 생물을 씬 자리 @p localPosition 에 세웁니다. 필요한 부품이 없으면 오류를 남기고 빈 핸들입니다. */
        [[nodiscard]] static GameObjectHandle spawnBody( GameObjectManager& manager, const HubWildCreatureDef& def, const utf8* pName, const float3& localPosition, bool bNetDriven );

    private:
        vector<ServerSlot>              _listSlot{};
        RemotePawnTable<RemoteCreature> _remoteTable{};
        vector<uint8>                   _bytesScratch{};
    };
} // namespace sw
