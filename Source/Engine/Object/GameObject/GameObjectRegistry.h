/**
 * @file GameObjectRegistry.h
 * @brief `GameObjectManager` 가 쓰는 오브젝트 레지스트리입니다. 오브젝트 생성, 이름 부여(번호 재사용), 조회, 순회, 지연 파괴와 잠금을 맡는다.
 *        id 테이블(`ObjectSlotTable`)도 여기 있다. 컴포넌트 풀은 `ComponentPoolTable`, 플레이 수명은 `ComponentBeginPlayQueue` 가 들고, 둘 다 레지스트리 잠금 아래에서 쓴다.
 * @details 언리얼의 `ULevel::Actors` 와 `FUObjectArray`, 유니티 DOTS 의 `EntityManager` 에 해당한다. `GameObjectManager` 가 소유하고, 게임이 부르는
 *          API(`createGameObject`, `resolveComponent`, `destroyGameObject` 등)는 매니저가 같은 이름으로 전달한다. 프레임 순서와 틱 중 규칙은 모르고,
 *          틱 중인지는 `StructuralChangeBuffer::isFrozen` 으로만 읽는다.
 *
 *          헤더 템플릿(`forEachGameObject`)은 이 타입의 멤버 위치를 부르는 모듈에 컴파일해 넣는다. 멤버를 바꾸면 모든 모듈(게임, 킷, 에디터, RHI)을
 *          함께 다시 빌드해야 한다. 스레드별 상태와 정적 상태(`IterationScope` 의 깊이, id 발급 카운터)는 Engine 의 TU 에 있다. 헤더의
 *          `inline thread_local` 로 옮기면 모듈마다 별도 변수가 생겨 모듈의 순회를 세지 못한다.
 *
 *          잠금 순서: `_mutex` → `ComponentBeginPlayQueue` 의 잠금 · `TickRegistry` 의 잠금(둘 다 가장 안쪽).
 */
#pragma once
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/PagedArray.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Memory/Memory.h"
#include "Core/Memory/PoolAllocator.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Foundation/ComponentHandle.h"
#include "Engine/Foundation/GameObjectHandle.h"
#include "Engine/Object/GameObject/GameObject.h"

namespace sw
{
    template <typename T>
    class span; // 선언에만 쓴다(`stageGameObjects`) — 정의는 .cpp 가 포함한다
    class Component;
    class GameObjectManager;
    class ObjectIDAllocatorSubsystem;
    class SceneTickScheduler;
    class StructuralChangeBuffer;
    class TickRegistry;

    /**
     * @struct ComponentPoolEntry
     * @brief 정확한 타입 하나의 컴포넌트 풀과 버킷(그 타입 인스턴스 목록)입니다. 저장소가 타입 FQN 마다 하나 가지며, 주소는 저장소가 죽을 때까지 그대로입니다.
     * @details 매니저 순회(`forEachComponentOfType`)는 오브젝트를 훑지 않고 이 버킷들을 돈다. 버킷마다 `_pType->isDerivedFrom( 찾는 타입 )` 을
     *          한 번 묻는다(언리얼 `GetObjectsOfClass` 의 정확한 클래스 버킷과 파생 열거). 풀과 같은 FQN 키라 맵을 하나 더 두지 않는다.
     *
     *          `_pType` 은 버킷이 비어 있지 않을 때만 값이 있다. 비면 nullptr 로 놓는다. 모듈 언로드 전에 `destroyComponentsOfModule` 이 그 모듈 타입의
     *          인스턴스를 모두 지우므로, 언로드된 모듈의 `TypeInfo` 를 가리키는 버킷이 구조적으로 생기지 않는다(묘비 처리를 따로 두지 않는다).
     *          풀과 버킷 벡터의 용량과 항목은 남긴다(같은 타입을 스폰하고 지우기를 거듭하는 게임이 매번 할당하지 않게).
     */
    struct ComponentPoolEntry
    {

        PoolAllocator      _pool;          ///< 그 타입의 블록 풀이다. 자체 잠금이 있어 반납은 저장소 잠금 밖에서 한다
        vector<Component*> _listComponent; ///< 버킷이다. 저장소 `_mutex` 아래에서만 바뀐다. 순서는 약속하지 않는다(제거가 마지막 원소를 빈 자리로 옮긴다)
        const TypeInfo*    _pType;         ///< 버킷의 타입이다. 버킷이 비면 nullptr 이다
        /** @brief 블록 크기 @p typeSize 의 풀로 만듭니다. 버킷은 비어 있습니다. */
        explicit ComponentPoolEntry( size_t typeSize )
            : _pool{ typeSize, 64u, true }
            , _listComponent{}
            , _pType{ nullptr }
        {
        }

        ComponentPoolEntry( const ComponentPoolEntry& )            = delete;
        ComponentPoolEntry& operator=( const ComponentPoolEntry& ) = delete;
    };

    /**
     * @class ComponentPoolTable
     * @brief 타입 FQN 마다 하나인 컴포넌트 항목(`ComponentPoolEntry`)의 표와, 항목의 버킷에 컴포넌트를 넣고 빼는 일입니다. `GameObjectRegistry` 가 하나 가진다.
     * @details 잠금을 모른다. 레지스트리가 `SW_GUARDED_BY( _mutex )` 로 들고 있어 고치는 메서드는 배타 잠금, const 메서드는 공유 잠금 아래에서만 부를 수 있다(스레드 안전 분석).
     *          항목은 한 번 만들면 표가 죽을 때까지 같은 주소에 있다. 컴포넌트가 `_pPoolEntry` 로 자기 항목을 들고 있어 반납은 표를 찾지 않는다.
     *          언리얼 `GetObjectsOfClass` 의 클래스별 버킷 · 유니티 DOTS 의 아키타입 청크 목록 자리다.
     */
    class SW_API ComponentPoolTable
    {
    public:
        ComponentPoolTable()                                       = default;
        ComponentPoolTable( const ComponentPoolTable& )            = delete;
        ComponentPoolTable& operator=( const ComponentPoolTable& ) = delete;

        /**
         * @brief 타입별 항목(풀과 버킷)을 얻거나 만듭니다. 타입이 없거나 FQN 이 비었으면 nullptr 입니다.
         * @details 키는 FQN 이고 TypeInfo 포인터가 아니다. 재등록은 같은 객체에 덮어써서 주소가 고정이지만 레지스트리 밖 사본도
         *          있을 수 있으므로, 재등록에도 변하지 않는 FQN 을 쓴다. 포인터로 키를 잡아 한 클래스에 `TypeInfo` 가 둘이 되면
         *          생성할 때와 해제할 때가 서로 다른 풀을 가리켜 `PoolAllocator::free` 의 "Pointer does not belong to any allocated chunk"
         *          단언이 걸린다. 같은 이유로 버킷도 같은 항목에 둔다(한 클래스의 인스턴스가 두 버킷으로 갈리지 않는다).
         */
        ComponentPoolEntry* getOrCreate( const TypeInfo* pTypeInfo, size_t typeSize );
        /** @brief 항목이 있는 컴포넌트를 자기 항목의 버킷 끝에 넣습니다. 버킷이 비어 있었으면 `_pType` 을 그 컴포넌트의 타입으로 채웁니다. */
        void addToBucket( Component* pComp );
        /** @brief 버킷에 든 컴포넌트를 뺍니다(마지막 원소를 빈 자리로 옮긴다). 버킷이 비면 `_pType` 을 놓아 언로드된 모듈의 `TypeInfo` 를 가리키지 않게 합니다. */
        void removeFromBucket( Component* pComp );
        /** @brief 항목을 처음 나온 순서로 돌려줍니다. 타입별 순회(`forEachComponentOfType`)가 이 목록을 돈다. */
        const vector<ComponentPoolEntry*>& getEntries() const { return _listEntry; }
        /** @brief 버킷이 비어 있지 않은 항목 수입니다. 진단과 회귀 테스트(묘비)용입니다. */
        uint32 getTypedBucketCount() const;
        /** @brief 모든 항목의 풀을 비웁니다. 항목 · 버킷 용량은 남긴다(같은 타입을 다시 스폰할 때 할당하지 않게). 버킷은 이미 비어 있어야 합니다. */
        void clearPools();

    private:
        unordered_map<hashed_string, unique_ptr<ComponentPoolEntry>> _mapEntry;  ///< 키는 타입 FQN 이다(`getOrCreate` 설명 참고)
        vector<ComponentPoolEntry*>                                  _listEntry; ///< 항목을 처음 나온 순서로 둔다
    };
} // namespace sw

namespace sw
{
    class GameObjectRegistry;

    /**
     * @class ComponentBeginPlayQueue
     * @brief "플레이 중" 표시와, 플레이 중에 붙어 onBeginPlay 를 기다리는 컴포넌트 대기열입니다. `GameObjectRegistry` 가 하나 가진다.
     * @details 비동기 씬 로드는 워커에서 컴포넌트를 붙이므로 대기열은 자기 잠금으로 지킨다. 핸들로 보관해 기다리는 사이에 해체돼도 안전하다.
     *          이 잠금을 쥔 채 바깥 코드를 부르지 않으므로 늘 가장 안쪽 잠금이다(레지스트리 `_mutex` 를 쥔 채 `clear` 를 불러도 순서가 뒤집히지 않는다).
     */
    class SW_API ComponentBeginPlayQueue
    {
    public:
        /** @brief 플레이 중(`start` 뒤, `stop` 전)이면 true 입니다. */
        bool hasBegunPlay() const { return _bHasBegunPlay.load( std::memory_order_acquire ); }
        /** @brief 플레이 중으로 표시합니다. 이 뒤에 붙는 컴포넌트는 대기열에 든다. */
        void start() { _bHasBegunPlay.store( true, std::memory_order_release ); }
        /** @brief 플레이를 끝내고 대기열을 비웁니다. */
        void stop();
        /** @brief 컴포넌트 하나를 대기열에 넣습니다. 어느 스레드에서나 됩니다. */
        void push( ComponentHandle handle );
        /** @brief 대기열을 비웁니다(플레이 표시는 그대로). */
        void clear();
        /**
         * @brief 대기열의 컴포넌트를 @p store 에서 핸들로 다시 찾아 onBeginPlay 를 부릅니다(게임 스레드, 틱 밖). 도는 동안 들어온 것은 다음 번에 부릅니다.
         * @details 대기열에 선 뒤 분리되었거나 오브젝트째 지워졌으면 건너뛴다. 나눠 짓는 셀의 컴포넌트(`isStaged`)는 다 지어 드러날 때까지 대기열에 남긴다.
         */
        void dispatch( const GameObjectRegistry& store );

    private:
        atomic<bool>                         _bHasBegunPlay{ false };
        mutex                                _mutex;
        vector<ComponentHandle> _listPending SW_GUARDED_BY( _mutex );
        vector<ComponentHandle>              _listProcessing; ///< `dispatch` 가 도는 목록이다(게임 스레드만, 할당 재사용)
    };
} // namespace sw

namespace sw
{
    /** @class GameObjectRegistry @brief 씬 하나의 오브젝트 레지스트리입니다. 자세한 내용은 파일 머리말을 참고하십시오. */
    class SW_API GameObjectRegistry
    {
    public:
        /**
         * @brief 잠금 없는 id 테이블의 슬롯 수입니다. 슬롯은 id 의 아래 비트(`id % kObjectSlotCount`)로 정합니다.
         * @details 이 값만큼 떨어진 id 둘이 함께 살아 있을 때만 나중에 온 것이 맵(잠금과 해시)으로 간다. `getOverflowObjectCount` 를 참고한다.
         */
        static constexpr uint64 kObjectSlotCount = 1ull << 22;

        /**
         * @struct IterationScope
         * @brief `forEachGameObject` 가 공유 잠금을 쥔 동안을 표시합니다(스레드별 깊이). 그 안에서 구조를 바꾸는 호출은 Debug 에서 단언합니다.
         * @details `_mutex` 는 재진입하지 않는다. 순회 콜백이 오브젝트를 만들거나(배타 잠금) 컴포넌트를 붙이면(풀 맵의 배타 잠금) 같은
         *          스레드가 자기 공유 잠금을 기다리며 멈춘다. 예를 들어 beginPlay → onBeginPlay → addTag → addComponent 경로에서 에디터 Play 가 멈춘다.
         *          멈추는 대신 단언으로 알린다. 깊이는 엔진 쪽 변수 하나라서 모듈이 순회를 인스턴스화해도 같은 변수를 센다.
         */
        struct SW_API IterationScope
        {
            IterationScope();
            ~IterationScope();
            IterationScope( const IterationScope& )            = delete;
            IterationScope& operator=( const IterationScope& ) = delete;
            /** @brief 지금 스레드가 `forEachGameObject` 안에 있으면 true 입니다. */
            static bool isIterating();
        };
        /**
         * @brief 매니저의 다른 단위를 받아 만듭니다. 받은 참조는 매니저가 함께 소유하므로 이 타입보다 오래 삽니다.
         * @param manager 만든 오브젝트의 소유 매니저이자, 컴포넌트 등록 해제(`onUnregister`)가 받는 매니저
         * @param tickScheduler 지운 컴포넌트와 오브젝트를 알릴 틱 레지스트리의 주인(이미 만들어져 있어야 한다)
         * @param idSpace 오브젝트 id 를 내는 번호 공간(엔진 범위 또는 엔진 없는 매니저의 것 — 매니저가 이 저장소보다 먼저 만든다)
         */
        GameObjectRegistry( GameObjectManager& manager, SceneTickScheduler& tickScheduler, const StructuralChangeBuffer& structuralChangeBuffer, ObjectIDAllocatorSubsystem& idSpace );
        /** @brief 남은 오브젝트는 매니저의 `clear` 가 이미 지웠으므로 여기서는 아무것도 하지 않습니다. */
        ~GameObjectRegistry() = default;

        GameObjectRegistry( const GameObjectRegistry& )            = delete;
        GameObjectRegistry& operator=( const GameObjectRegistry& ) = delete;

        /** @brief 새 GameObject 를 만들고 등록합니다(`GameObjectManager::createGameObject`). */
        GameObject* createGameObject( hashed_string name );
        /** @brief 앞서 발급한 objectID 를 그대로 써서 오브젝트를 다시 만듭니다(`GameObjectManager::createGameObjectWithID`). */
        GameObject* createGameObjectWithID( hashed_string name, uint64 objectID );
        /** @brief 등록된 GameObject 의 이름이 바뀐 것을 이름 맵에 반영합니다(`GameObject::setName`). */
        void notifyNameChanged( GameObject* pTarget, hashed_string oldName, hashed_string newName );

        /** @brief 이름으로 GameObject 를 찾습니다. */
        GameObject* findGameObjectByName( hashed_string name ) const;
        /** @brief 오브젝트 ID 로 GameObject 를 찾습니다. 잠금을 쓰지 않으며, 슬롯이 그 id 를 가지고 있을 때 찾습니다. */
        GameObject* findGameObjectByID( uint64 objectID ) const;
        /** @brief 핸들이 가리키는 오브젝트를 찾습니다. 파괴됐거나 삭제 대기 중이면 nullptr 입니다. */
        GameObject* resolveGameObject( GameObjectHandle handle ) const
        {
            GameObject* const pObject = findGameObjectByID( handle.objectID() );
            return pObject != nullptr && pObject->getHandle() == handle ? pObject : nullptr; // 다른 생을 가리키면 없는 대상이다
        }
        /** @brief 핸들이 가리키는 컴포넌트를 찾습니다. 파괴됐으면 nullptr 이고, 삭제 대기 중이어도 돌려주므로 호출부가 `isPendingDestroy()` 를 봅니다. */
        Component* resolveComponent( ComponentHandle handle ) const;
        /** @brief 테이블의 슬롯을 다른 오브젝트가 써서 맵에 들어간 오브젝트 수입니다. 진단과 회귀 테스트용이며, 보통 0 입니다. */
        uint32 getOverflowObjectCount() const { return _overflowObjectCount.load( std::memory_order_relaxed ); }

        /** @brief 살아 있는 오브젝트를 outList 에 채웁니다(부르는 쪽 버퍼 재사용). */
        void getAllGameObjects( vector<GameObject*>& outListGameObject ) const;
        /**
         * @brief 밑 이름이 @p baseName 인 살아 있는 오브젝트(`Tree` · `Tree_2` · `Tree_7` …)를 @p outListGameObject 에 채웁니다(먼저 비운다, 순서는 약속하지 않는다).
         * @details 밑 이름 색인(`_mapBaseNameToObject`)을 찾으므로 비용은 그 밑의 오브젝트 수다 — 씬을 돌지 않는다(틱에서도 부를 수 있는 좁은 질의).
         */
        void findGameObjectsByBaseName( hashed_string baseName, vector<GameObject*>& outListGameObject ) const;
        void findGameObjectsByBaseName( hashed_string baseName, vector<const GameObject*>& outListGameObject ) const;
        /** @brief @p name 의 밑 이름입니다. 끝이 `_` + 0 으로 시작하지 않는 숫자면 그것을 뗀다(`Tree_3` → `Tree`, `Tree_03` · `Tree_` 는 그대로). */
        static string_view computeBaseName( string_view name );
        /** @brief 병합된 오브젝트가 하나라도 있으면 true 입니다. 틱이 컴포넌트 단계를 건너뛸지 판단할 때 씁니다(게임 스레드). */
        bool hasMergedObjects() const { return _listGameObject.empty() == false; }

        /**
         * @brief 구조 세대입니다(`GameObjectManager::getStructureGeneration`). 읽기는 잠금이 없습니다.
         * @details 시작 값은 저장소마다 한 번 받는 오브젝트 id 를 위 비트(`kStructureGenerationShift`)에 둔 값이다. id 는 번호 공간(`ObjectIDAllocatorSubsystem` — 엔진 범위)에서 한 번만 나오므로
         *          같은 엔진의 저장소끼리 세대가 겹치지 않는다(카운터를 새로 두지 않는다). 한 저장소가 2^24 번 넘게 올려야 다른 저장소의 범위에 닿고,
         *          그래도 캐시가 틀리려면 그 저장소가 같은 주소에 있어야 한다.
         */
        uint64 getStructureGeneration() const { return _structureGeneration.load( std::memory_order_relaxed ); }
        /** @brief 구조 세대를 올립니다(`GameObjectManager::notifyStructureChanged`). 어느 스레드에서나 됩니다. */
        void notifyStructureChanged() { _structureGeneration.fetch_add( 1, std::memory_order_relaxed ); }

        /**
         * @brief 힙 할당 없이 등록된 모든 유효한 GameObject 를 순회합니다.
         * @note 공유 잠금을 쥔 채 콜백을 부릅니다(콜백이 남긴 로그는 잠금을 놓은 뒤에 쓴다 — 잎 잠금). 콜백 안에서 오브젝트를 만들거나 지우거나 컴포넌트를 붙이면 안 됩니다(`IterationScope`).
         */
        template <typename Func>
        void forEachGameObject( Func&& func ) const
        {
            visitGameObjects( []( void* pContext, GameObject* pTarget )
            { ( *static_cast<std::remove_reference_t<Func>*>( pContext ) )( pTarget ); }, const_cast<void*>( static_cast<const void*>( std::addressof( func ) ) ) );
        }

        /**
         * @brief @p pToType 이나 그 파생 타입의 컴포넌트를 모두 방문합니다. 오브젝트를 훑지 않고 타입별 버킷(`ComponentPoolEntry`)을 돕니다.
         * @details 비용은 씬에 있는 정확한 타입 수 K 와 맞는 컴포넌트 수의 합이다. 삭제 대기 컴포넌트와 삭제 대기 오브젝트의 컴포넌트는 건너뛴다(오브젝트 순회와 같은 결과).
         *          컴포넌트의 표시 하나만 본다. 삭제 대기 오브젝트의 컴포넌트는 항상 삭제 대기라서(`GameObject::isPendingDestroy` 의 불변식) 소유 오브젝트를
         *          읽지 않는다. 그 읽기는 컴포넌트 풀과 다른 메모리를 건드려, 빼기 전에는 오브젝트 10만 · 말단 질의가 2.8 배 느렸다(8.3 → 3.0 µs).
         *          병렬 틱의 `destroyGameObject` 는 저장소 잠금 밖에서 표시하므로 이 순회와 겹칠 수 있다. 그때 표시 전에 읽은 컴포넌트는 방문하는데, 그것은
         *          파괴가 방문 뒤에 일어난 것과 같은 답이다(옛 이중 검사도 같은 창이 있었다). 해체는 틱 뒤 게임 스레드의 지연 파괴에서 배타 잠금으로 하므로
         *          방문한 포인터는 콜백 동안 유효하다.
         *          순서는 약속하지 않는다. 버킷은 타입이 처음 나온 순서, 버킷 안은 추가 순서지만 제거가 마지막 원소를 빈 자리로 옮긴다.
         *          런타임 `TypeInfo` 로 부를 수 있으므로 타입을 템플릿으로 모르는 곳(인스펙터 선택기)도 쓴다. @p pToType 이 nullptr 이면 아무것도 방문하지 않는다.
         * @note `forEachGameObject` 와 같이 공유 잠금과 `IterationScope` 안에서 콜백을 부른다. 콜백 안에서 구조를 바꾸면 안 된다.
         */
        template <typename Func>
        void forEachComponentOfType( const TypeInfo* pToType, Func&& func ) const
        {
            visitComponentsOfType( pToType, []( void* pContext, Component* pComp )
            { ( *static_cast<std::remove_reference_t<Func>*>( pContext ) )( pComp ); }, const_cast<void*>( static_cast<const void*>( std::addressof( func ) ) ) );
        }

        /** @brief 버킷의 타입 포인터를 가진 항목 수(비어 있지 않은 버킷 수)입니다. 진단과 회귀 테스트(묘비)용입니다. */
        uint32 getTypedComponentBucketCount() const;

        /** @brief 플레이를 시작합니다(`GameObjectManager::beginPlay`). */
        void beginPlay();
        /** @brief 플레이를 끝냅니다(`GameObjectManager::endPlay`). */
        void endPlay();
        /** @brief 플레이 중(`beginPlay` 뒤, `endPlay` 전)이면 true 입니다. */
        bool hasBegunPlay() const { return _beginPlayQueue.hasBegunPlay(); }
        /** @brief 플레이 중에 붙은 컴포넌트를 시작 대기열에 넣습니다(`GameObject::attachCreatedComponent`). */
        void queueBeginPlay( ComponentHandle handle ) { _beginPlayQueue.push( handle ); }
        /** @brief 시작 대기열의 컴포넌트에 onBeginPlay 를 부릅니다(`ComponentBeginPlayQueue::dispatch`). */
        void dispatchPendingBeginPlay() { _beginPlayQueue.dispatch( *this ); }

        /** @brief GameObject 를 지연 삭제 큐에 넣습니다(`GameObjectManager::destroyGameObject`). */
        void destroyGameObject( GameObject* pTarget );
        /** @brief Component 를 지연 삭제 큐에 넣습니다. 처리할 때 핸들로 다시 찾으므로, 그 사이에 다른 경로가 먼저 해제해도 안전합니다. */
        void destroyComponent( Component* pComp );
        /**
         * @brief 목록에서 이미 뺀 컴포넌트를 해체합니다. `onUnregister`(정확히 한 번), `onDestroy`, 소유자 연결 해제, 소멸, 풀 또는 힙 반납 순서로 진행합니다.
         * @details 컴포넌트 해체는 이 함수 하나를 거친다. 목록에서 빼는 일은 `GameObject::removeComponent` 와 `clearComponents` 가 한다.
         */
        void destroyComponentInstance( Component* pComp );
        /** @brief 지연 삭제 큐에 있는 오브젝트와 컴포넌트를 실제로 해제합니다. */
        void processDeferredDestruction();
        /** @brief 이번 프레임에 추가된 GameObject 를 활성 목록에 합칩니다. */
        void mergePendingAdds();
        /**
         * @brief 아직 병합되지 않은 오브젝트(@p listObjectID)를 대기 목록에서 빼 드러나지 않게 둡니다(언리얼 레벨 스트리밍의 AddToWorld 중인 액터). 컴포넌트에 `isStaged` 를 켭니다.
         * @details 병합 · 오브젝트 순회 · 틱 · 시작 · 타입별 순회에 들지 않고 id 로만 찾힌다(셀의 배치가 잇는다). 지우면 파괴가 이 목록에서도 빼고, 비우기(`clear`)는 함께 해체한다.
         *          대기 목록에 없는 id(이미 병합됨 · 없음)는 건너뛴다.
         */
        void stageGameObjects( span<const uint64> listObjectID );
        /** @brief `stageGameObjects` 로 둔 오브젝트를 대기 목록으로 되돌리고 `isStaged` 를 끕니다. 되돌린 오브젝트를 @p outListObject 에 담습니다(틱 항목을 다시 만들게). */
        void releaseStagedGameObjects( span<const uint64> listObjectID, vector<GameObject*>& outListObject );
        /** @brief 오브젝트, 대기 목록, 시작 대기열을 모두 비우고 풀을 해제합니다. 다른 단위(계층, 레지스트리, 물리)는 매니저가 비웁니다. */
        void clear();

        /** @brief 모듈을 언로드하기 전에, 그 모듈이 정의한 컴포넌트 타입의 살아 있는 인스턴스를 모두 지웁니다(`GameObjectManager::destroyComponentsOfModule`). */
        uint32 destroyComponentsOfModule( string_view moduleName );

        /** @brief 타입별 컴포넌트 항목(풀과 버킷)을 얻거나 만듭니다(`ComponentPoolTable::getOrCreate`). 타입이 없거나 FQN 이 비었으면 nullptr 입니다. */
        ComponentPoolEntry* getOrCreateComponentPoolEntry( const TypeInfo* pTypeInfo, size_t typeSize );
        /**
         * @brief 막 붙인 컴포넌트를 자기 항목의 버킷에 넣습니다(`GameObject::attachCreatedComponent`, 오브젝트 목록에 넣는 바로 그 시점).
         * @details 항목은 컴포넌트가 가진 `_pPoolEntry` 라 맵을 다시 찾지 않는다. 버킷이 비어 있었으면 `_pType` 을 그 컴포넌트의 타입으로 채운다.
         *          항목이 없는 컴포넌트(타입 정보가 없어 힙에서 잡은 것)는 버킷에 들어가지 않는다. 타입이 없으면 순회의 `isDerivedFrom` 도 맞추지 못한다.
         */
        void registerTypedComponent( Component* pComp );

    private:
        /** @brief `forEachGameObject` 의 몸체입니다(잠금 · 로그 미루기를 헤더에 두지 않는다). */
        void visitGameObjects( void ( *pVisit )( void* pContext, GameObject* pTarget ), void* pContext ) const;
        /** @brief `forEachComponentOfType` 의 몸체입니다. */
        void visitComponentsOfType( const TypeInfo* pToType, void ( *pVisit )( void* pContext, Component* pComp ), void* pContext ) const;

        /**
         * @struct NameEntry
         * @brief 이름 테이블의 값입니다. 오브젝트와, 번호를 붙여 만든 이름이면 그 밑 이름과 번호를 담습니다.
         */
        struct NameEntry
        {
            GameObject*   _pObject{ nullptr };
            hashed_string _baseName{};  ///< 번호를 붙인 밑 이름이다(`Bullet_7` 이면 `Bullet`). 번호를 붙이지 않았으면 비어 있다
            uint32        _suffix{ 0 }; ///< 붙인 번호다. 0 이면 번호를 붙이지 않은 이름이다
        };

        /**
         * @struct NameSuffixState
         * @brief 밑 이름 하나의 번호 상태입니다. 다음 새 번호와, 지운 오브젝트가 반납한 번호들을 담습니다.
         * @details 번호를 계속 올리기만 하면 안 된다. 번호마다 `hashed_string` 을 새로 intern 하는데 intern 풀은 전역 65,536 슬롯이고
         *          한번 들어간 문자열은 나가지 않는다. 같은 이름으로 스폰과 파괴를 거듭하는 게임(총알)은 결국 풀을 채우고, 그 뒤로 엔진의
         *          모든 새 `hashed_string`(에셋 경로, 태그, 프로퍼티 이름)이 None 이 된다. 번호를 재사용하면 번호 수는 같은 이름으로
         *          동시에 살아 있던 오브젝트 수를 넘지 않는다. 재사용도 O(1) 이다(맨 뒤에서 꺼낸다).
         */
        struct NameSuffixState
        {
            uint32         _nextSuffix{ 2 };  ///< 빈 번호가 없을 때 쓸 다음 새 번호다. 첫 중복은 `_2` 이다
            vector<uint32> _listFreeSuffix{}; ///< 지운 오브젝트가 반납한 번호 목록이다
        };

        /**
         * @struct ObjectSlotTable
         * @brief `objectID → GameObject*` 를 잠금 없이 읽는 밀집 테이블입니다.
         *
         * @details 핸들 해석(`resolveComponent`)이 프레임당 오브젝트 수만큼 일어난다. 매번 `_mutex` 를 공유 잠금하고
         *          해시 맵을 조회하면 큐브 20,000 개 벤치에서 호출당 110ns, 프레임당 2.2ms 가 든다.
         *
         *          id 는 단조 증가 카운터라 밀집하므로 배열이면 된다. 다만 배열을 늘리면 주소가
         *          옮겨져 읽는 쪽과 부딪히므로, 절대 재배치되지 않는 청크 배열(`PagedArray`)에 둔다.
         *          쓰기는 모두 저장소 잠금 안에서 일어나고, 읽기는 청크 포인터 하나와 슬롯 하나의 원자적 로드다.
         *
         * @note 슬롯은 id 의 아래 비트로 정한다(`kObjectSlotCount` 로 나눈 나머지). id 를 그대로 슬롯 번호로 쓰면 약 420 만을 넘는 id 가 모두
         *       맵(잠금과 해시, 호출당 110 ns)으로 가서, 스폰이 잦은 게임은 몇 시간 뒤 모든 핸들 해석이 그 경로를 탄다. 슬롯을 **다른 살아 있는
         *       오브젝트**가 쓰고 있을 때만(이만큼 떨어진 id 둘이 함께 살아 있을 때, 예를 들어 오래 사는 오브젝트와 420 만 번 뒤의 스폰)
         *       나중에 온 것이 맵으로 간다. 슬롯의 오브젝트가 다른 id 면 "여기 없음"이므로, 읽는 쪽이 id 를 비교한다.
         *       묻는 id 가 `_compareFromID` 이상일 때만 비교한다. 이 값은 슬롯 수이고, 슬롯 수를 넘는 id 가 한 번이라도 들어오면
         *       0 이 된다. 그 전에는 슬롯 번호가 곧 id 라 작은 id 는 비교할 것이 없다(항상 비교하면 오브젝트의 `_objectID` 를 한 번 더 읽어
         *       조회가 0.8 ns 느려진다. Release 에서 FindByID 를 번갈아 5 회 측정하면 5.6 ns 에서 6.4 ns).
         *       청크는 항상 1024 개 이하다(32 MB 상한). id 범위를
         *       넓히면(2 단 디렉터리) 지나간 id 범위마다 청크가 남아 메모리가 스폰 수에 비례해 늘어난다. 언리얼의 `FUObjectArray` 는 슬롯을
         *       재사용하고 약한 포인터가 일련번호로 비교한다. 여기서는 id 자체가 일련번호다.
         *       `SlotHandleTable` 위에 올리지 않는다. 그 표는 칸 번호를 스스로 내지만 여기 키는 바깥이 정한 영속 id(엔진 범위 번호 공간 · 세이브 · 씬 이동 · 편집 → 플레이 복사)라,
         *       표가 낸 칸 번호로 바꾸려면 id → 칸 맵이 하나 더 들어 조회가 해시가 된다. 언리얼도 `FUObjectArray` 칸 번호와 영속 정체성(경로 · GUID)을 따로 둔다.
         */
        struct ObjectSlotTable
        {
            /** @brief 청크 하나가 담는 슬롯 수입니다. */
            static constexpr uint32 kChunkSize = 4096;
            /** @brief 청크 테이블의 슬롯 수입니다. `kChunkSize` 와 곱하면 전체 슬롯 수(`kObjectSlotCount`)입니다. */
            static constexpr uint32 kMaxChunk = 1024;
            static_assert( static_cast<uint64>( kChunkSize ) * kMaxChunk == kObjectSlotCount, "ObjectSlotTable must cover kObjectSlotCount slots" );

            using SlotArray = PagedArray<atomic<GameObject*>, PagedArrayIndexed<kChunkSize, kMaxChunk>>;

            /** @brief id 에 해당하는 슬롯 번호를 반환합니다. */
            static constexpr uint64 getSlotIndex( uint64 objectID ) { return objectID & ( kObjectSlotCount - 1 ); }
            /** @brief 슬롯이 비어 있으면 씁니다. 다른 오브젝트가 쓰고 있으면 false 를 반환하며, 이때는 부르는 쪽이 맵에 넣습니다. 저장소 잠금을 쥔 채 부르십시오. */
            [[nodiscard]] bool tryStore( uint64 objectID, GameObject* pObject );
            /** @brief 슬롯이 이 오브젝트를 가지고 있으면 비웁니다. 아니면 false 를 반환하며, 이때는 맵에 있는 것입니다. 저장소 잠금을 쥔 채 부르십시오. */
            [[nodiscard]] bool tryRemove( uint64 objectID, const GameObject* pObject );
            /** @brief 슬롯이 그 id 의 오브젝트를 가지고 있으면 반환합니다. 잠금이 필요 없습니다. 비어 있거나 다른 id 면 nullptr 입니다. */
            GameObject* load( uint64 objectID ) const;
            /** @brief 모든 슬롯을 비웁니다. 잠금 없이 읽는 쪽이 있을 수 있으므로 청크는 그대로 둡니다. */
            void clear();

        private:
            SlotArray      _listSlot;
            atomic<uint64> _compareFromID{ kObjectSlotCount }; ///< 이 값 이상의 id 를 물으면 슬롯의 오브젝트 id 와 비교한다. 슬롯 수를 넘은 id 가 들어오면 0 이 되고, `clear` 가 되돌린다
        };
        /** @brief 구조 세대의 시작 값에서 오브젝트 id 를 올려 둘 비트 수입니다(`getStructureGeneration`). */
        static constexpr uint32 kStructureGenerationShift = 24;

        /** @brief 새 ObjectID 를 발급합니다(번호 공간 `ObjectIDAllocatorSubsystem` — 씬을 넘어 옮긴 오브젝트가 같은 id 를 유지하도록 엔진의 매니저들이 한 공간을 나눈다). */
        uint64 allocateID();
        /** @brief `_mutex` 를 쥔 채 @p objectID 로 오브젝트를 만들어 이름 맵, id 테이블, 병합 대기 목록에 올립니다. */
        GameObject* createGameObjectUnlocked( hashed_string name, uint64 objectID ) SW_REQUIRES_LOCK( _mutex );
        /**
         * @brief 잠금 없이 고유 이름을 만듭니다. 번호를 붙였으면 그 밑 이름과 번호를 @p outEntry 에 적습니다(`_pObject` 는 건드리지 않습니다).
         * @details 번호는 밑 이름마다 지운 것부터 재사용한다(`NameSuffixState`). 그래서 intern 되는 이름 수는 같은 이름으로 동시에 살아 있던
         *          오브젝트 수의 최댓값으로 제한된다.
         */
        hashed_string makeUniqueNameUnlocked( hashed_string requested, NameEntry& outEntry ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 잠금 없이, 지울 이름 테이블 항목이 번호를 붙여 만든 이름이면 그 번호를 밑 이름의 빈 번호로 반납합니다. 항목은 부르는 쪽이 지웁니다. */
        void releaseNameSuffixUnlocked( const NameEntry& nameEntry ) SW_REQUIRES_LOCK( _mutex );
        /**
         * @brief 잠금 없이 id 로 등록된 오브젝트(삭제 대기 포함)를 찾습니다. 슬롯 테이블을 보고, 범위 밖이면 맵을 봅니다.
         * @details `findGameObjectByID` 와 달리 삭제 대기 오브젝트도 반환하고 잠그지 않는다. 이미 `_mutex` 를 쥔 곳에서 쓴다.
         */
        GameObject* findRegisteredUnlocked( uint64 objectID ) const SW_REQUIRES_LOCK( _mutex );
        /**
         * @brief 잠금 없이 이름이 살아 있는 오브젝트에 쓰이고 있는지 확인합니다.
         * @details 지연 파괴 대기(pending destroy) 오브젝트는 이름 맵에 남아 있지만 이름으로 찾을 수 없다. 그 이름은 비어 있는
         *          것으로 본다. 모듈 리로드나 RHI 교체 때 새 인스턴스가 옛 오브젝트가 아직 사라지기 전에 같은 이름을 만들기
         *          때문이다. 대신 파괴 쪽은 맵 항목이 자기 것일 때만 지운다.
         */
        bool isNameTakenUnlocked( hashed_string name ) const SW_REQUIRES_LOCK( _mutex );
        /** @brief 잠금 안에서 @p pTarget 를 이름 @p name 의 밑 이름 색인에 올립니다. */
        void addBaseNameUnlocked( hashed_string name, GameObject* pTarget ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 잠금 안에서 @p pTarget 를 이름 @p name 의 밑 이름 색인에서 뺍니다. 없으면 할 일이 없습니다. */
        void removeBaseNameUnlocked( hashed_string name, GameObject* pTarget ) SW_REQUIRES_LOCK( _mutex );

    private:
        GameObjectManager*                             _pManager;                ///< 만든 오브젝트의 소유 매니저(`GameObject::_pOwnerManager`)
        ObjectIDAllocatorSubsystem*                    _pIDSpace;                ///< 오브젝트 id 를 내는 번호 공간(매니저가 든다 — 엔진 범위 또는 자기 것)
        TickRegistry*                                  _pTickRegistry;           ///< 지운 컴포넌트와 오브젝트를 틱 레지스트리에 알린다
        [[maybe_unused]] const StructuralChangeBuffer* _pStructuralChangeBuffer; ///< 틱 중인지만 읽는다. 해체 단언에 쓰며, 단언이 빠지는 Release 와 Shipping 에서는 읽는 곳이 없다

        TypedPoolAllocator<GameObject>         _poolGameObject;
        ComponentPoolTable _componentPoolTable SW_GUARDED_BY( _mutex );

        vector<GameObject*>                               _listGameObject;
        unordered_map<hashed_string, NameEntry>           _mapNameToObject;
        unordered_map<hashed_string, NameSuffixState>     _mapNameSuffix;       ///< 밑 이름마다 번호 상태다. 중복 이름을 만드는 비용이 O(1) 이다(언리얼의 MakeUniqueObjectName 에 해당)
        unordered_map<hashed_string, vector<GameObject*>> _mapBaseNameToObject; ///< 밑 이름(`computeBaseName`)마다 그 이름을 가진 오브젝트(삭제 대기 포함 — 찾기가 거른다). 이름으로 고르는 질의가 씬을 돌지 않게 한다
        uint32                                            _nameFallbackSerial;  ///< 번호 붙인 이름이 1024 번 겹쳤을 때의 `_x<번호>` 뒷번호(저장소 잠금 안에서만 올린다 — 이름은 이 저장소 안에서만 겹치지 않으면 된다)
        /**
         * @brief id → 오브젝트 맵입니다. 슬롯 테이블의 슬롯을 다른 살아 있는 오브젝트가 쓰는 id 만 보관합니다(보통 비어 있습니다).
         * @details 모든 오브젝트를 넣지 않는다. 테이블과 같은 정보를 두 번 보관하게 되고, 스폰마다 노드 할당 하나와 파괴마다 해제 하나가 붙는다.
         */
        unordered_map<uint64, GameObject*> _mapIDToObject;
        /** @brief id → 오브젝트의 빠른 읽기 경로입니다. 슬롯이 막힌 id 만 위 맵으로 갑니다. */
        ObjectSlotTable                                      _objectSlotTable;
        atomic<uint32>                                       _overflowObjectCount; ///< `_mapIDToObject` 의 크기다. 0 이면 읽는 쪽이 테이블에서 못 찾은 id 로 잠금을 잡지 않는다
        vector<GameObject*>                                  _listPendingAdd;
        vector<GameObject*>                                  _listStagedObject; ///< 나눠 짓는 셀의 아직 드러나지 않은 오브젝트(`stageGameObjects`). 병합하지 않는다
        vector<GameObject*> _listPendingDestroyObject        SW_GUARDED_BY( _mutex );
        vector<ComponentHandle> _listPendingDestroyComponent SW_GUARDED_BY( _mutex ); ///< 핸들로 보관한다(`destroyComponent` 설명 참고)
        vector<GameObject*>                                  _listProcessingDestroyObject;
        vector<ComponentHandle>                              _listProcessingDestroyComponent;

        mutable shared_mutex _mutex;

        uint8                   _bProcessingDestruction : 1; ///< 지연 파괴를 처리하는 중이다. 소멸자에서 다시 들어오면 단언한다
        vector<GameObject*>     _listPlayIteration;          ///< beginPlay 와 endPlay 가 잠금 없이 순회할 오브젝트 목록이다(할당 재사용)
        ComponentBeginPlayQueue _beginPlayQueue;
        atomic<uint64>          _structureGeneration; ///< 구조 세대(`getStructureGeneration`)
    };
} // namespace sw
