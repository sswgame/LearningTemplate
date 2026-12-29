/**
 * @file SpawnedChildRegistry.h
 * @brief 주인 컴포넌트가 세운 파생 오브젝트의 장부(누가 · 어떤 열쇠로 세웠나)와, 상태 복원이 읽고 아직 입히지 않은 파생 몸 상태입니다.
 * @details 스냅숏은 파생을 싣지 않고 (주인, 열쇠)를 실행과 무관한 정체로 적는다. 복원은 주인이 상태로 다시 세운 것과 이 정체로 짝짓는다.
 *          언리얼이 스폰 액터에 Owner 와 NetGUID 를 스폰 경로에서 주는 자리다. 씬(`GameObjectManager`)이 하나 들고 읽기만 내준다(`getSpawnedChildren`). 적는 길은 `Component::recordSpawnedChild` 하나다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/span.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"

#include "Engine/World/Object/GameObject/SpawnedChildKey.h"

namespace sw
{
    class GameObject;
    class GameObjectRegistry;

    /** @brief 파생 장부입니다. 틱 중 스폰(구조 변경 큐)도 적어 잠금 하나가 지킵니다. */
    class SW_API SpawnedChildRegistry final
    {
    public:
        /** @brief 주인이 다시 세워 짝지은 몸 상태입니다(`takeMatchedStates`). */
        struct MatchedState
        {
            GameObjectHandle  _object{};
            SpawnedChildState _state{};
        };

        explicit SpawnedChildRegistry( const GameObjectRegistry& registry );

        SpawnedChildRegistry( const SpawnedChildRegistry& )            = delete;
        SpawnedChildRegistry& operator=( const SpawnedChildRegistry& ) = delete;

        /** @brief @p derived 를 @p spawner 가 @p key 로 세운 파생으로 적고 파생 표시(`GameObject::setTransient`)를 겁니다. 이미 적힌 것이면 주인과 열쇠를 새로 적습니다(풀에서 다시 꺼냄). */
        void record( GameObject& derived, ComponentHandle spawner, SpawnedChildKey key );
        /** @brief 살아 있고(삭제 대기 아님) 켜졌고 주인도 사는 기록을 @p outListRecord 에 채웁니다(먼저 비운다, 차례는 약속하지 않는다). 꺼 둔 것은 풀에서 쉬는 인스턴스라 복원이 세우지 않는다. */
        void collectAll( vector<SpawnedChildRecord>& outListRecord ) const;
        /** @brief @p spawner 가 세운 것 가운데 살아 있고 켜진 기록을 열쇠 순으로 @p outListRecord 에 채웁니다(먼저 비운다). */
        void collectOf( ComponentHandle spawner, vector<SpawnedChildRecord>& outListRecord ) const;
        /** @brief @p spawner 가 세운 파생이 아직 놓이지 않았거나 읽고 아직 입히지 않은 몸 상태가 있으면 true 입니다. 상태를 뜨는 쪽이 코덱 없는 주인을 거르지 않게 묻는다. */
        [[nodiscard]] bool hasStateOf( ComponentHandle spawner ) const;
        /** @brief 상태 복원이 읽은 @p spawner 의 몸 상태를 둡니다(앞에 둔 그 주인의 것은 버린다). */
        void restoreStates( ComponentHandle spawner, vector<SpawnedChildState> listState );
        /** @brief 읽고 아직 입히지 않은 @p spawner 의 열쇠 @p key 상태가 있으면 true 입니다. */
        [[nodiscard]] bool hasRestoredState( ComponentHandle spawner, SpawnedChildKey key ) const;
        /** @brief 읽고 아직 입히지 않은 @p spawner 의 상태를 @p outListState 뒤에 붙입니다. 상태를 뜨는 쪽이 같은 열쇠의 산 몸 대신 쓴다. */
        void collectRestoredStates( ComponentHandle spawner, vector<SpawnedChildState>& outListState ) const;
        /**
         * @brief 주인이 다시 세워 짝지은 상태를 @p outListMatched 로 꺼냅니다. 짝이 없는데 주인이 사라졌거나 이미 시작한 상태는 버립니다(그 열쇠를 다시 세우지 않았다).
         * @details 시작 단계 머리(`GameObjectManager::dispatchPendingBeginPlay`)가 부른다.
         */
        void takeMatchedStates( vector<MatchedState>& outListMatched );
        /** @brief 지연 파괴가 놓은 오브젝트 @p listObjectID 의 기록을 지웁니다(`GameObjectManager::processDeferredDestruction` 의 소멸 알림). */
        void removeObjects( span<const uint64> listObjectID );
        /** @brief 기록과 읽고 아직 입히지 않은 몸 상태를 모두 버립니다(씬 비우기). */
        void clear();

    private:
        /** @brief 읽고 아직 입히지 않은 파생 몸 상태 하나입니다. `_object` 가 있으면 주인이 그 열쇠로 다시 세웠다. */
        struct RestoredState
        {
            ComponentHandle   _spawner{};
            GameObjectHandle  _object{};
            SpawnedChildState _state{};
        };

        /** @brief 기록이 가리키는 파생이 살아 있고(삭제 대기 아님) 켜졌으면 그 오브젝트를, 아니면 nullptr 를 돌려줍니다. 꺼 둔 것은 풀에서 쉬는 인스턴스다. */
        const GameObject* findLiveSpawnedChild( const SpawnedChildRecord& record ) const;
        /** @brief @p spawner 의 목록에서 @p objectID 를 뺍니다. 잠금을 쥐고 부릅니다. */
        void removeFromSpawnerLocked( ComponentHandle spawner, uint64 objectID ) SW_REQUIRES_LOCK( _mutex );

    private:
        const GameObjectRegistry&                 _registry;
        unordered_map<uint64, SpawnedChildRecord> _mapDerivedSpawn;   ///< 파생 오브젝트 id → 기록. 오브젝트마다 칸을 두면 풀 블록이 커져 파생만 따로 든다. 놓인 것은 소멸 알림(`removeObjects`)이 지운다
        unordered_map<uint64, vector<uint64>>     _mapSpawnerDerived; ///< 주인 컴포넌트 id → 그 주인이 세운 파생 오브젝트 id. 다른 주인이 꺼내면 `record` 가, 놓이면 `removeObjects` 가 뺀다
        vector<RestoredState>                     _listRestored;
        mutable mutex                             _mutex;
    };
} // namespace sw
