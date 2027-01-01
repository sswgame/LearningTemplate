/**
 * @file HubTameableReplication.h
 * @brief 허브 서버의 길들일 수 있는 생물을 클라이언트에 보입니다. 야생의 자리 · 걸음 · 굴린 크기 · 입은 장비뿐 아니라 길든 사실 · 주인 · 충성도 · 명령 · 체력 · 성장(경험치)이 접속한 모두에게 같게 보입니다.
 * @details 생물은 서버만 세우고 굴리고 움직이고 판정한다. 클라이언트는 같은 목록의 캐릭터로 모습을 세우고 받은 상태를 `TameableComponent::applyReplicated` 로 적는다(언리얼의 복제된 폰과 `OnRep_` 자리).
 *          누구를 어디에 둘지는 씬의 목록(`HubPawnReplicationComponent::_listWildCreature`) 하나이고, 그 차례가 복제 객체 id 다. 그래서 카탈로그 · 캐릭터 이름을 보내지 않는다.
 *          복제 객체 id 는 생물이 아니라 칸의 번호다: 죽거나 떠난 칸에 다시 세운 개체는 id 가 같고 `_teleportCount` 가 다르다. 실행 중에 놓는 생물도 목록 뒤의 빈 칸을 이 규칙으로 쓴다(id 를 새로 발급하지 않는다).
 *          혼자 하는 허브에는 세우지 않는다(복제기가 서지 않는다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/RemotePawnTable.h"
#include "Game/Framework/Runtime/Gameplay/Character/CharacterLookState.h"
#include "Game/Framework/Runtime/Gameplay/Taming/TameableComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct CharacterDef;
    struct CharacterRecord;

    class CharacterCatalog;
    class Component;
    class GameObjectManager;
    class PawnNetSession;
    class ReplicationClient;

    /** @brief 허브에 사는 길들일 수 있는 생물 하나입니다. */
    REFLECT()
    struct HubWildCreatureDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Character id in the creature catalog; it needs a <Tame> role and a body with a Character Movement component" )
        CatalogKey<CharacterDef> _character{};
        PROPERTY( Units = m, Tooltip = "Where the wild creature stands, and stands again after it died or its owner left", Meta = "Shape=Point, ShapeOrigin=Scene" )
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
        CharacterLookState _look{}; ///< 서버가 굴린 크기 · 씨앗과 입은 장비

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
         * @brief 서버 — 빈 칸에 생물을 굴려 세우고 모두 이번 틱에 올립니다.
         * @details 주인의 몸이 @p listBody 에 없으면(접속이 끝났다) 그 생물을 거두고 야생을 다시 세운다.
         *          shortcut: 길든 생물은 접속이 끝나면 사라진다. 보관함(`TamingRosterComponent`)을 계정 진행에 실을 때 거두는 자리에서 보관으로 바꾼다.
         * @param world 이 월드의 컴포넌트입니다. 개체 씨앗(`WorldSeed`)을 여기서 얻습니다.
         * @param catalog @p listCreature 의 캐릭터가 있는 카탈로그입니다.
         */
        void publish( const Component& world, GameObjectManager& manager, PawnNetSession& session, const AssetRef<CharacterCatalog>& catalog, const vector<HubWildCreatureDef>& listCreature,
                      const vector<HubAvatarBody>& listBody );
        /** @brief 클라이언트 — 보이는 복제 객체 @p listVisibleNetObjectID(오름차순) 에 맞춰 모습을 세우고 거두고, 자리 · 장비 · 길든 상태를 적습니다. */
        void applyVisible( GameObjectManager& manager, const ReplicationClient& client, const AssetRef<CharacterCatalog>& catalog, const vector<HubWildCreatureDef>& listCreature,
                           const vector<HubAvatarBody>& listBody, const vector<uint32>& listVisibleNetObjectID );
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
            uint8            _bRefused{ SW_FALSE }; ///< 그 캐릭터를 세우지 못했다. 틱마다 다시 시도하지 않는다
        };

        /** @brief 클라이언트에 세운 모습입니다. */
        struct RemoteCreature
        {
            GameObjectHandle                    _object{};
            optional<vector<CharacterWornItem>> _appliedWorn{}; ///< 마지막으로 입힌 차림. 비었으면 아직 입히지 못했다(장비 컴포넌트가 시작하기 전)
            uint32                              _netObjectID{ 0 };
            uint8                               _teleportCount{ 0 };
        };

        /** @brief 기록 @p record 의 생물을 씬 자리 @p localPosition 에 세웁니다. 필요한 부품이 없으면 오류를 남기고 빈 핸들입니다. */
        [[nodiscard]] static GameObjectHandle spawnBody( GameObjectManager& manager, const CharacterRecord& record, const utf8* pName, const float3& localPosition, bool bNetDriven );

    private:
        vector<ServerSlot>              _listSlot{};
        RemotePawnTable<RemoteCreature> _remoteTable{};
    };
} // namespace sw
