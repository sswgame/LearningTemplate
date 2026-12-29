/**
 * @file GameObjectRegistry.h
 * @brief `GameObjectManager` 가 쓰는 오브젝트 레지스트리입니다. 오브젝트 생성, 이름 부여(번호 재사용), 조회, 순회, 지연 파괴와 잠금을 맡는다.
 *        id 표는 내부 클래스 `ObjectIDTable` 이다. 컴포넌트 풀은 `ComponentPoolTable`, 플레이 수명은 `ComponentBeginPlayQueue` 가 들고, 둘 다 레지스트리 잠금 아래에서 쓴다.
 * @details 언리얼의 `ULevel::Actors` 와 `FUObjectArray`, 유니티 DOTS 의 `EntityManager` 에 해당한다. `GameObjectManager` 가 소유하고, 게임이 부르는
 *          API(`createGameObject`, `resolveComponent`, `destroyGameObject` 등)는 매니저가 같은 이름으로 전달한다. 프레임 순서와 틱 중 규칙은 모르고,
 *          틱 중인지는 `StructuralChangeBuffer::isComponentDestroyDeferred` 로만 읽는다.
 *
 *          스레드별 상태와 정적 상태(`ScopedIteration` 의 깊이, id 발급 카운터)는 Engine 의 TU 에 있다. 헤더의
 *          `inline thread_local` 로 옮기면 모듈마다 별도 변수가 생겨 모듈의 순회를 세지 못한다.
 *
 *          잠금 순서: `_mutex` → `ComponentBeginPlayQueue` 의 잠금 · `TickRegistry` 의 잠금(둘 다 가장 안쪽).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/PagedArray.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Memory/PoolAllocator.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Base/ComponentHandle.h"

namespace sw
{
    class GameObjectHandle;

    template <typename T>
    class span; // 선언에만 쓴다(`stageGameObjects`) — 정의는 .cpp 가 포함한다
    class Component;
    class GameObject; // 포인터로만 든다(풀 · 표도 포인터 칸) — 몸체가 필요한 일은 .cpp 에 둔다
    class GameObjectManager;
    class ObjectIDAllocatorSubsystem;
    class SceneTickScheduler;
    class StructuralChangeBuffer;
    class TickRegistry;
    struct TypeInfo;
    struct ObjectPoolUsage;

    /**
     * @struct ComponentPoolEntry
     * @brief 정확한 타입 하나의 컴포넌트 풀과 버킷(그 타입 인스턴스 목록)입니다. 저장소가 타입 정규 이름마다 하나 가지며, 주소는 저장소가 죽을 때까지 그대로입니다.
     * @details 매니저의 타입별 순회(`forEachComponentOfType`)는 오브젝트를 훑지 않고 이 버킷들을 돈다. 버킷마다 `_pType->isDerivedFrom( 찾는 타입 )` 을
     *          한 번 묻는다(언리얼 `GetObjectsOfClass` 의 정확한 클래스 버킷과 파생 열거). 풀과 같은 정규 이름 키라 맵을 하나 더 두지 않는다.
     *
     *          `_pType` 은 버킷이 비어 있지 않을 때만 값이 있다. 비면 nullptr 로 놓는다. 모듈 언로드 전에 `destroyComponentsOfModule` 이 그 모듈 타입의
     *          인스턴스를 모두 지우므로, 언로드된 모듈의 `TypeInfo` 를 가리키는 버킷이 구조적으로 생기지 않는다(묘비 처리를 따로 두지 않는다).
     *          풀과 버킷 벡터의 용량과 항목은 남긴다(같은 타입을 스폰하고 지우기를 거듭하는 게임이 매번 할당하지 않게).
     */
    struct ComponentPoolEntry
    {
        /** @brief 오브젝트 · 컴포넌트 풀의 청크를 세는 용도입니다(`GameObjectRegistry` 의 오브젝트 풀도 이 값). 청크는 스폰한 쪽(게임 · 에디터 · 씬 로드)이 함께 쓴다. */
        static constexpr MemoryTag kMemoryTag = MemoryTag::Scene;

        PoolAllocator      _pool;          ///< 그 타입의 블록 풀이다. 자체 잠금이 있어 반납은 저장소 잠금 밖에서 한다
        vector<Component*> _listComponent; ///< 버킷이다. 저장소 `_mutex` 아래에서만 바뀐다. 순서는 약속하지 않는다(제거가 마지막 원소를 빈 자리로 옮긴다)
        const TypeInfo*    _pType;         ///< 버킷의 타입이다. 버킷이 비면 nullptr 이다
        /** @brief 블록 크기 @p typeSize · 정렬 @p alignment 의 풀로 만듭니다(`alignas( 32 )` 컴포넌트가 어긋난 주소에 지어지지 않게). 버킷은 비어 있습니다. */
        ComponentPoolEntry( size_t typeSize, size_t alignment )
            : _pool{ typeSize, kMemoryTag, 64u, alignment }
            , _listComponent{}
            , _pType{ nullptr }
        {
        }

        ComponentPoolEntry( const ComponentPoolEntry& )            = delete;
        ComponentPoolEntry& operator=( const ComponentPoolEntry& ) = delete;
    };

    /**
     * @class ComponentPoolTable
     * @brief 타입 정규 이름마다 하나인 컴포넌트 항목(`ComponentPoolEntry`)의 표와, 항목의 버킷에 컴포넌트를 넣고 빼는 일입니다. `GameObjectRegistry` 가 하나 가진다.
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
         * @brief 타입별 항목(풀과 버킷)을 얻거나 만듭니다. 타입이 없거나 정규 이름이 비었으면 nullptr 입니다.
         * @details 키는 정규 이름이고 TypeInfo 포인터가 아니다. 재등록은 같은 객체에 덮어써서 주소가 고정이지만 레지스트리 밖 사본도
         *          있을 수 있으므로, 재등록에도 변하지 않는 정규 이름을 쓴다. 포인터로 키를 잡아 한 클래스에 `TypeInfo` 가 둘이 되면
         *          생성할 때와 해제할 때가 서로 다른 풀을 가리켜 `PoolAllocator::free` 의 "Pointer does not belong to any allocated chunk"
         *          단언이 걸린다. 같은 이유로 버킷도 같은 항목에 둔다(한 클래스의 인스턴스가 두 버킷으로 갈리지 않는다).
         */
        ComponentPoolEntry* getOrCreate( const TypeInfo* pTypeInfo, size_t typeSize, size_t alignment );
        /** @brief 항목이 있는 컴포넌트를 자기 항목의 버킷 끝에 넣습니다. 버킷이 비어 있었으면 `_pType` 을 그 컴포넌트의 타입으로 채웁니다. */
        void addToBucket( Component* pComp );
        /** @brief 버킷에 든 컴포넌트를 뺍니다(마지막 원소를 빈 자리로 옮긴다). 버킷이 비면 `_pType` 을 놓아 언로드된 모듈의 `TypeInfo` 를 가리키지 않게 합니다. */
        void removeFromBucket( Component* pComp );
        /** @brief 항목을 처음 나온 순서로 돌려줍니다. 타입별 순회(`visitComponentsOfType`)가 이 목록을 돈다. */
        const vector<ComponentPoolEntry*>& getEntries() const { return _listEntry; }
#if defined( SW_DO_CHECKS )
        /** @brief 타입(정규 이름)마다 풀 사용량을 @p outListUsage 뒤에 더합니다. */
        void appendPoolUsage( vector<ObjectPoolUsage>& outListUsage ) const;
#endif
        /** @brief 모든 항목의 풀을 비웁니다. 항목 · 버킷 용량은 남긴다(같은 타입을 다시 스폰할 때 할당하지 않게). 버킷은 이미 비어 있어야 합니다. */
        void clearPools();

    private:
        unordered_map<hashed_string, unique_ptr<ComponentPoolEntry>> _mapEntry;  ///< 키는 타입 정규 이름이다(`getOrCreate` 설명 참고)
        vector<ComponentPoolEntry*>                                  _listEntry; ///< 항목을 처음 나온 순서로 둔다
    };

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
        bool dispatch( const GameObjectRegistry& store );

    private:
        atomic<bool>                         _bHasBegunPlay{ false };
        mutex                                _mutex;
        vector<ComponentHandle> _listPending SW_GUARDED_BY( _mutex );
        vector<ComponentHandle>              _listProcessing; ///< `dispatch` 가 도는 목록이다(게임 스레드만, 할당 재사용)
    };

    /** @class GameObjectRegistry @brief 씬 하나의 오브젝트 레지스트리입니다. 자세한 내용은 파일 머리말을 참고하십시오. */
    class SW_API GameObjectRegistry
    {
    public:
        /** @brief 번호를 붙일 밑 이름의 최대 바이트 수입니다. `_` 와 번호(10 자리)를 더해도 이름 버퍼(128)에 든다. 글자 경계에서 자른다. */
        static constexpr size_t kMaxBaseNameBytes = 96;

        struct ScopedIteration;
        /**
         * @class ObjectIDTable
         * @brief 오브젝트 id → `GameObject*` 표입니다. 칸은 id 의 아래 비트이고, 칸을 다른 살아 있는 오브젝트가 쓰고 있을 때만 넘침 맵에 둡니다.
         * @details 핸들 해석(`resolveComponent`)이 프레임당 오브젝트 수만큼 일어난다. 매번 `_mutex` 를 공유 잠금하고 해시 맵을 찾으면
         *          큐브 20,000 개 벤치에서 호출당 110 ns, 프레임당 2.2 ms 가 들어 잠금 없는 칸 표에 둔다.
         *          id 는 세이브 · 씬 이동 · 편집 → 플레이 복사를 넘어 같아야 해서 표가 칸 번호를 내는 `SlotHandleTable` 을 쓸 수 없다. 칸 번호를 따로 내면
         *          id → 칸 맵이 하나 더 들어 찾기가 해시가 된다. 언리얼 `FUObjectArray` 는 칸을 재사용하고 약한 포인터가 일련번호를 견주는데, 여기서는 id 가 일련번호다.
         *
         *          잠금: 고치기(`insert` · `erase` · `clear`)와 넘침까지 보는 찾기(`find`)는 레지스트리 잠금 아래에서 부른다.
         *          칸만 보는 찾기(`findInSlot`)와 넘침 수(`getOverflowCount`)는 잠금 없이 어느 스레드에서나 부른다. 칸은 원자 포인터 하나(8 바이트)이고,
         *          칸 배열은 늘어나도 주소가 옮겨지지 않는 청크(`PagedArray`)라 읽는 쪽과 부딪히지 않는다. 청크는 `kMaxChunk` 개(32 MB)를 넘지 않는다.
         *
         *          id 를 그대로 칸 번호로 쓰지 않는 까닭: 칸 수를 넘는 id 가 모두 넘침 맵(잠금과 해시)으로 가서, 스폰이 잦은 게임은 몇 시간 뒤 모든 찾기가 그 길을 탄다.
         *          id 범위를 넓히면(2 단 디렉터리) 지나간 id 범위마다 청크가 남아 메모리가 스폰 수에 비례해 늘어난다.
         *          아래 비트로 고르면 칸 수만큼 떨어진 id 둘이 함께 살아 있을 때만 나중 것이 맵으로 간다(보통 비어 있다).
         *          칸의 오브젝트가 다른 id 일 수 있으므로 찾기가 오브젝트의 id 를 견준다. 다만 칸 수를 넘는 id 가 한 번도 들어오지 않았으면 칸 번호가 곧 id 라 견주지 않는다
         *          (늘 견주면 id 를 한 번 더 읽어 Release 찾기가 5.6 ns 에서 6.4 ns 로 느려졌다).
         *          테스트가 표를 직접 짓고 칸 수를 손으로 적지 않게 공개다.
         */
        class SW_API ObjectIDTable
        {
            static constexpr uint32 kChunkSize = 4096;
            static constexpr uint32 kMaxChunk  = 1024;

        public:
            /** @brief 칸 수(2^22)입니다. 이만큼 떨어진 id 둘이 함께 살아 있을 때만 나중 것이 넘침 맵으로 갑니다. */
            static constexpr uint64 kSlotCount = static_cast<uint64>( kChunkSize ) * kMaxChunk;
            static_assert( ( kSlotCount & ( kSlotCount - 1 ) ) == 0, "ObjectIDTable needs a power-of-two slot count" );

            ObjectIDTable()                                  = default;
            ObjectIDTable( const ObjectIDTable& )            = delete;
            ObjectIDTable& operator=( const ObjectIDTable& ) = delete;

            /** @brief @p pObject 를 id @p objectID 로 넣습니다. 칸이 비었거나 같은 오브젝트면 칸에, 다른 오브젝트가 쓰고 있으면 넘침 맵에 넣습니다. */
            void insert( uint64 objectID, GameObject* pObject );
            /** @brief id @p objectID 의 @p pObject 를 뺍니다. 칸에 있으면 칸을 비우고, 아니면 넘침 맵에서 뺍니다. */
            void erase( uint64 objectID, const GameObject* pObject );
            /** @brief 칸이 id @p objectID 의 오브젝트를 들고 있으면 반환합니다. 비었거나 다른 id 면 nullptr 입니다(넘침 맵은 보지 않는다). */
            GameObject* findInSlot( uint64 objectID ) const;
            /** @brief id @p objectID 의 오브젝트를 칸과 넘침 맵에서 찾습니다. 없으면 nullptr 입니다. */
            GameObject* find( uint64 objectID ) const;
            /** @brief 넘침 맵에 든 오브젝트 수입니다. 0 이면 칸에서 못 찾은 id 를 넘침 맵에서 찾지 않아도 됩니다(잠금을 잡지 않는다). */
            uint32 getOverflowCount() const { return _overflowCount.load( std::memory_order_acquire ); }
            /** @brief 모든 칸과 넘침 맵을 비웁니다. 잠금 없이 읽는 쪽이 있을 수 있어 청크는 남깁니다. */
            void clear();

        private:
            PagedArray<atomic<GameObject*>, PagedArrayIndexed<kChunkSize, kMaxChunk>> _listSlot;
            atomic<uint64>                                                            _compareFromKey{ kSlotCount }; ///< 이 값 이상의 id 를 물으면 오브젝트의 id 와 견준다. 칸 수를 넘은 id 가 들어오면 0 이 되고 `clear` 가 되돌린다
            unordered_map<uint64, GameObject*>                                        _mapOverflow;                  ///< 칸을 다른 살아 있는 오브젝트가 쓰는 id 만 둔다(보통 비어 있다). 모두 넣지 않는다 — 스폰마다 노드 할당이 붙는다
            atomic<uint32>                                                            _overflowCount{ 0 };           ///< `_mapOverflow` 의 크기다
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
        GameObject* createGameObject( const hashed_string& name );
        /** @brief 앞서 발급한 objectID 를 그대로 써서 오브젝트를 다시 만듭니다(`GameObjectManager::createGameObjectWithID`). */
        GameObject* createGameObjectWithID( const hashed_string& name, uint64 objectID );
        /** @brief 등록된 GameObject 의 이름이 바뀐 것을 이름 맵에 반영합니다(`GameObject::setName`). */
        void notifyNameChanged( GameObject* pTarget, const hashed_string& oldName, const hashed_string& newName );

        /** @brief 이름으로 GameObject 를 찾습니다. */
        GameObject* findGameObjectByName( const hashed_string& name ) const;
        /** @brief 오브젝트 ID 로 GameObject 를 찾습니다. 잠금을 쓰지 않으며, 슬롯이 그 id 를 가지고 있을 때 찾습니다. */
        GameObject* findGameObjectByID( uint64 objectID ) const;
        /** @brief 핸들이 가리키는 오브젝트를 찾습니다. 파괴됐거나 삭제 대기 중이거나 같은 id 의 다른 생이면 nullptr 입니다. */
        GameObject* resolveGameObject( GameObjectHandle handle ) const;
        /** @brief 핸들이 가리키는 컴포넌트를 찾습니다. 파괴됐으면 nullptr 이고, 삭제 대기 중이어도 돌려주므로 호출부가 `isPendingDestroy()` 를 봅니다. */
        Component* resolveComponent( ComponentHandle handle ) const;
        /** @brief 살아 있는 오브젝트를 outList 에 채웁니다(부르는 쪽 버퍼 재사용). */
        void getAllGameObjects( vector<GameObject*>& outListGameObject ) const;
        /**
         * @brief 밑 이름이 @p baseName 인 살아 있는 오브젝트(`Tree` · `Tree_2` · `Tree_7` …)를 @p outListGameObject 에 채웁니다(먼저 비운다, 순서는 약속하지 않는다).
         * @details 밑 이름 색인(`_mapBaseNameToObject`)을 찾으므로 비용은 그 밑의 오브젝트 수다 — 씬을 돌지 않는다(틱에서도 부를 수 있는 좁은 질의).
         *          @p TObject 는 `GameObject` 와 `const GameObject` 둘이다(GameObjectRegistry.cpp 에서 명시 인스턴스화).
         */
        template <typename TObject>
        void collectGameObjectsByBaseName( const hashed_string& baseName, vector<TObject*>& outListGameObject ) const;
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
#if defined( SW_DO_CHECKS )
        /** @brief 오브젝트 풀과 컴포넌트 타입 풀의 사용량을 @p outListUsage 뒤에 더합니다(`GameObjectManager::collectPoolUsage`). */
        void appendPoolUsage( vector<ObjectPoolUsage>& outListUsage ) const;
#endif
        /** @brief 구조 세대를 올립니다(`GameObjectManager::notifyStructureChanged`). 어느 스레드에서나 됩니다. */
        void notifyStructureChanged() { _structureGeneration.fetch_add( 1, std::memory_order_relaxed ); }

        /** @brief 플레이를 시작합니다(`GameObjectManager::beginPlay`). */
        void beginPlay();
        /** @brief 플레이를 끝냅니다(`GameObjectManager::endPlay`). */
        void endPlay();
        /** @brief 플레이 중(`beginPlay` 뒤, `endPlay` 전)이면 true 입니다. */
        bool hasBegunPlay() const { return _beginPlayQueue.hasBegunPlay(); }
        /** @brief 플레이 중에 붙은 컴포넌트를 시작 대기열에 넣습니다(`GameObject::attachCreatedComponent`). */
        void queueBeginPlay( ComponentHandle handle ) { _beginPlayQueue.push( handle ); }
        /** @brief 시작 대기열의 컴포넌트에 onBeginPlay 를 부릅니다(`ComponentBeginPlayQueue::dispatch`). 하나라도 시작했으면 true 입니다. */
        bool dispatchPendingBeginPlay() { return _beginPlayQueue.dispatch( *this ); }

        /** @brief GameObject 를 지연 삭제 큐에 넣습니다(`GameObjectManager::destroyGameObject`). */
        void destroyGameObject( GameObject* pTarget );
        /** @brief Component 를 지연 삭제 큐에 넣습니다. 처리할 때 핸들로 다시 찾으므로, 그 사이에 다른 경로가 먼저 해제해도 안전합니다. */
        void destroyComponent( Component* pComp );
        /**
         * @brief 목록에서 이미 뺀 컴포넌트를 해체합니다. `onUnregister`(정확히 한 번), `onDestroy`, 소유자 연결 해제, 소멸, 풀 또는 힙 반납 순서로 진행합니다.
         * @details 컴포넌트 해체는 이 함수 하나를 거친다. 목록에서 빼는 일은 `GameObject::removeComponent` 와 `clearComponents` 가 한다.
         */
        void destroyComponentInstance( Component* pComp );
        /**
         * @brief 지연 삭제 큐에 있는 오브젝트와 컴포넌트를 실제로 해제합니다.
         * @param outListDestroyedID 놓은 오브젝트 가운데 이제 id 로 찾을 수 없는 것의 id 를 뒤에 붙입니다(같은 id 로 다시 만든 오브젝트는 빠진다). 매니저가 소멸 알림에 쓴다.
         */
        void processDeferredDestruction( vector<uint64>& outListDestroyedID );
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
        /** @brief `clear` 가 다시 거두는 횟수의 상한입니다. 해체가 만든 오브젝트의 해체가 또 만드는 사슬은 이보다 짧아야 한다. */
        static constexpr uint32 kMaxClearRounds = 16;
        /**
         * @brief 오브젝트, 대기 목록, 시작 대기열을 모두 비우고 풀을 해제합니다. 다른 단위(계층, 레지스트리, 물리)는 매니저가 비웁니다.
         * @details `kMaxClearRounds` 번 거둔 뒤에도 해체 콜백이 만든 오브젝트가 남으면 멈춥니다(`FatalFormat::reportFatalError`). 풀은 소멸자 없이 메모리만 놓으므로 남긴 채 비우면 포인터가 매달린다.
         */
        void clear();

        /** @brief 모듈을 언로드하기 전에, 그 모듈이 정의한 컴포넌트 타입의 살아 있는 인스턴스를 모두 지웁니다(`GameObjectManager::destroyComponentsOfModule`). 그 사이 지연 파괴가 놓은 오브젝트 id 는 @p outListDestroyedID 에 덧붙인다. */
        uint32 destroyComponentsOfModule( string_view moduleName, vector<uint64>& outListDestroyedID );

        /** @brief 타입별 컴포넌트 항목(풀과 버킷)을 얻거나 만듭니다(`ComponentPoolTable::getOrCreate`). 타입이 없거나 정규 이름이 비었으면 nullptr 입니다. */
        ComponentPoolEntry* getOrCreateComponentPoolEntry( const TypeInfo* pTypeInfo, size_t typeSize, size_t alignment );
        /**
         * @brief 막 붙인 컴포넌트를 자기 항목의 버킷에 넣습니다(`GameObject::attachCreatedComponent`, 오브젝트 목록에 넣는 바로 그 시점).
         * @details 항목은 컴포넌트가 가진 `_pPoolEntry` 라 맵을 다시 찾지 않는다. 버킷이 비어 있었으면 `_pType` 을 그 컴포넌트의 타입으로 채운다.
         *          항목이 없는 컴포넌트(타입 정보가 없어 힙에서 잡은 것)는 버킷에 들어가지 않는다. 타입이 없으면 순회의 `isDerivedFrom` 도 맞추지 못한다.
         */
        void registerTypedComponent( Component* pComp );

        // 매니저 순회(`GameObjectManager::visitGameObjects`)도 이 둘을 부른다. 매니저 .inl 이 이 헤더를 읽지 않게 하려고 공개한다.
        /**
         * @brief 힙 할당 없이 병합 여부와 무관하게 삭제 대기가 아닌 모든 GameObject 를 방문합니다.
         * @note 공유 잠금을 쥔 채 콜백을 부릅니다(콜백이 남긴 로그는 잠금을 놓은 뒤에 쓴다 — 잎 잠금). 콜백 안에서 오브젝트를 만들거나 지우거나 컴포넌트를 붙이면 안 됩니다(`ScopedIteration`).
         */
        void visitGameObjects( void ( *pVisit )( void* pContext, GameObject* pTarget ), void* pContext ) const;
        /**
         * @brief @p pToType 이나 그 파생 타입의 컴포넌트를 모두 방문합니다. 오브젝트를 훑지 않고 타입별 버킷(`ComponentPoolEntry`)을 돕니다.
         * @details 비용은 씬에 있는 정확한 타입 수 K 와 맞는 컴포넌트 수의 합이다. 삭제 대기 컴포넌트와 삭제 대기 오브젝트의 컴포넌트는 건너뛴다(오브젝트 순회와 같은 결과).
         *          컴포넌트의 표시 하나만 본다. 삭제 대기 오브젝트의 컴포넌트는 항상 삭제 대기라서(`GameObject::isPendingDestroy` 의 불변식) 소유 오브젝트를
         *          읽지 않는다. 그 읽기는 컴포넌트 풀과 다른 메모리를 건드려, 빼기 전에는 오브젝트 10만 · 말단 질의가 2.8 배 느렸다(8.3 → 3.0 µs).
         *          병렬 틱 동안에는 표시가 서지 않아(`StructuralChangeBuffer::isInParallelTick`) 틱 안의 순회는 실행 순서와 무관하게 같은 답을 받는다.
         *          해체는 게임 스레드의 지연 파괴에서 배타 잠금으로 하므로 방문한 포인터는 콜백 동안 유효하다.
         *          순서는 약속하지 않는다. 버킷은 타입이 처음 나온 순서, 버킷 안은 추가 순서지만 제거가 마지막 원소를 빈 자리로 옮긴다.
         *          런타임 `TypeInfo` 로 부를 수 있으므로 타입을 템플릿으로 모르는 곳(인스펙터 선택기)도 쓴다. @p pToType 이 nullptr 이면 아무것도 방문하지 않는다.
         * @note 콜백 안에서 구조를 바꾸면 안 된다(`visitGameObjects` 와 같다).
         */
        void visitComponentsOfType( const TypeInfo* pToType, void ( *pVisit )( void* pContext, Component* pComp ), void* pContext ) const;

    private:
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
         * @details 번호를 계속 올리기만 하면 안 된다. 번호마다 `hashed_string` 을 새로 intern 하는데 intern 풀은 전역이고(`HashedStringPool::kCapacity`)
         *          한번 들어간 문자열은 나가지 않는다. 같은 이름으로 스폰과 파괴를 거듭하는 게임(총알)은 결국 풀을 채우고, 그 뒤로 엔진의
         *          모든 새 `hashed_string`(에셋 경로, 태그, 프로퍼티 이름)이 None 이 된다. 번호를 재사용하면 번호 수는 같은 이름으로
         *          동시에 살아 있던 오브젝트 수를 넘지 않는다. 재사용도 O(1) 이다(맨 뒤에서 꺼낸다). 그래도 id 표(`ObjectIDTable`)는 풀보다
         *          많은 오브젝트를 받으므로 번호 이름이 새로 넣은 수가 프로세스 몫(`HashedStringPool::tryClaimNumberedName`)에 닿으면 더 intern 하지 않고 멈춘다.
         */
        struct NameSuffixState
        {
            uint32                               _nextSuffix{ 2 }; ///< 빈 번호가 없을 때 쓸 다음 새 번호다. 첫 중복은 `_2` 이다
            IDAllocator<uint32, IDPolicy::Reuse> _freeSuffix{};    ///< 지운 오브젝트가 반납한 번호 목록이다
        };

        /** @brief 구조 세대의 시작 값에서 오브젝트 id 를 올려 둘 비트 수입니다(`getStructureGeneration`). */
        static constexpr uint32 kStructureGenerationShift = 24;

        /** @brief 새 ObjectID 를 발급합니다(번호 공간 `ObjectIDAllocatorSubsystem` — 씬을 넘어 옮긴 오브젝트가 같은 id 를 유지하도록 엔진의 매니저들이 한 공간을 나눈다). */
        uint64 allocateID();
        /** @brief `_mutex` 를 쥔 채 @p objectID 로 오브젝트를 만들어 이름 맵, id 테이블, 병합 대기 목록에 올립니다. */
        GameObject* createGameObjectLocked( const hashed_string& name, uint64 objectID ) SW_REQUIRES_LOCK( _mutex );
        /**
         * @brief 잠금 없이 고유 이름을 만듭니다. 번호를 붙였으면 그 밑 이름과 번호를 @p outEntry 에 적습니다(`_pObject` 는 건드리지 않습니다).
         * @details 번호는 밑 이름마다 지운 것부터 재사용한다(`NameSuffixState`). 그래서 intern 되는 이름 수는 같은 이름으로 동시에 살아 있던
         *          오브젝트 수의 최댓값으로 제한된다.
         */
        hashed_string makeUniqueNameLocked( const hashed_string& requested, NameEntry& outEntry ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 잠금 없이, 지울 이름 테이블 항목이 번호를 붙여 만든 이름이면 그 번호를 밑 이름의 빈 번호로 반납합니다. 항목은 부르는 쪽이 지웁니다. */
        void releaseNameSuffixLocked( const NameEntry& nameEntry ) SW_REQUIRES_LOCK( _mutex );
        /**
         * @brief 잠금 없이 id 로 등록된 오브젝트(삭제 대기 포함)를 찾습니다. id 표의 칸을 보고, 없으면 넘침 맵을 봅니다.
         * @details `findGameObjectByID` 와 달리 삭제 대기 오브젝트도 반환하고 잠그지 않는다. 이미 `_mutex` 를 쥔 곳에서 쓴다.
         */
        GameObject* findRegisteredLocked( uint64 objectID ) const SW_REQUIRES_LOCK( _mutex );
        /**
         * @brief 잠금 없이 이름이 살아 있는 오브젝트에 쓰이고 있는지 확인합니다.
         * @details 지연 파괴 대기(pending destroy) 오브젝트는 이름 맵에 남아 있지만 이름으로 찾을 수 없다. 그 이름은 비어 있는
         *          것으로 본다. 모듈 리로드나 RHI 교체 때 새 인스턴스가 옛 오브젝트가 아직 사라지기 전에 같은 이름을 만들기
         *          때문이다. 대신 파괴 쪽은 맵 항목이 자기 것일 때만 지운다.
         */
        bool isNameTakenLocked( const hashed_string& name ) const SW_REQUIRES_LOCK( _mutex );
        /** @brief 이름 @p name 의 밑 이름 색인 키입니다(`computeBaseName` 이 그대로면 이름 자신 — 해시를 다시 만들지 않는다). */
        static hashed_string makeBaseNameKey( const hashed_string& name );
        /** @brief 잠금 안에서 @p pTarget 를 이름 @p name 의 밑 이름 색인에 올립니다. */
        void addBaseNameLocked( const hashed_string& name, GameObject* pTarget ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 잠금 안에서 @p pTarget 를 이름 @p name 의 밑 이름 색인에서 뺍니다. 없으면 할 일이 없습니다. */
        void removeBaseNameLocked( const hashed_string& name, GameObject* pTarget ) SW_REQUIRES_LOCK( _mutex );
        /**
         * @brief 잠금 안에서 @p listObjectID 의 오브젝트 중 @p inoutListFrom 에 있는 것을 @p inoutListTo 끝으로 옮기고 옮긴 것을 id 차례로 @p outListMoved 에 담습니다(비우고 채운다).
         *        옮긴 오브젝트의 컴포넌트는 대기 표시(`Component::_bStaged`)를 @p bStaged 로 둡니다.
         */
        void moveListedLocked( span<const uint64> listObjectID, vector<GameObject*>& inoutListFrom, vector<GameObject*>& inoutListTo, bool bStaged, vector<GameObject*>& outListMoved )
            SW_REQUIRES_LOCK( _mutex );

    private:
        GameObjectManager*                             _pManager;                ///< 만든 오브젝트의 소유 매니저(`GameObject::_pOwnerManager`)
        ObjectIDAllocatorSubsystem*                    _pIDSpace;                ///< 오브젝트 id 를 내는 번호 공간(매니저가 든다 — 엔진 범위 또는 자기 것)
        TickRegistry*                                  _pTickRegistry;           ///< 지운 컴포넌트와 오브젝트를 틱 레지스트리에 알린다
        [[maybe_unused]] const StructuralChangeBuffer* _pStructuralChangeBuffer; ///< 틱 중인지만 읽는다. 해체 단언에 쓰며, 단언이 빠지는 Release 와 Shipping 에서는 읽는 곳이 없다

        TypedPoolAllocator<GameObject>         _poolGameObject;
        ComponentPoolTable _componentPoolTable SW_GUARDED_BY( _mutex );

        vector<GameObject*>                           _listGameObject;
        unordered_map<hashed_string, NameEntry>       _mapNameToObject;
        unordered_map<hashed_string, NameSuffixState> _mapNameSuffix; ///< 밑 이름마다 번호 상태다. 중복 이름을 만드는 비용이 O(1) 이다(언리얼의 MakeUniqueObjectName 에 해당)
        /// 밑 이름(`computeBaseName`)마다 그 이름을 가진 오브젝트 → 그 오브젝트의 온 이름(삭제 대기 포함 — 찾기가 거른다). 이름으로 고르는 질의가 씬을 돌지 않게 한다.
        /// 목록이 아니라 표인 까닭: 같은 밑 이름(총알 N 개)을 한 프레임에 지우면 목록 빼기가 N² 였다. 집합이 아닌 까닭은 이 다이어트 헤더의 include 상한이다
        unordered_map<hashed_string, unordered_map<GameObject*, hashed_string>> _mapBaseNameToObject;
        ObjectIDTable                                                           _objectIDTable; ///< id → 오브젝트(삭제 대기 포함). 고치기는 `_mutex` 배타 잠금 아래, 칸 찾기는 잠금 없이
        vector<GameObject*>                                                     _listPendingAdd;
        vector<GameObject*>                                                     _listStagedObject; ///< 나눠 짓는 셀의 아직 드러나지 않은 오브젝트(`stageGameObjects`). 병합하지 않는다
        vector<GameObject*> _listPendingDestroyObject                           SW_GUARDED_BY( _mutex );
        vector<ComponentHandle> _listPendingDestroyComponent                    SW_GUARDED_BY( _mutex ); ///< 핸들로 보관한다(`destroyComponent` 설명 참고)
        vector<GameObject*>                                                     _listProcessingDestroyObject;
        vector<ComponentHandle>                                                 _listProcessingDestroyComponent;

        mutable spin_lock _mutex;

        uint8                   _bProcessingDestruction : 1; ///< 지연 파괴를 처리하는 중이다. 소멸자에서 다시 들어오면 단언한다
        vector<GameObject*>     _listPlayIteration;          ///< beginPlay 와 endPlay 가 잠금 없이 순회할 오브젝트 목록이다(할당 재사용)
        ComponentBeginPlayQueue _beginPlayQueue;
        atomic<uint64>          _structureGeneration; ///< 구조 세대(`getStructureGeneration`)
    };

    // 정의 · 명시적 인스턴스는 GameObjectRegistry.cpp 다 — 부르는 TU 는 GameObjectManager.cpp
    extern template void GameObjectRegistry::collectGameObjectsByBaseName<GameObject>( const hashed_string&, vector<GameObject*>& ) const;
    extern template void GameObjectRegistry::collectGameObjectsByBaseName<const GameObject>( const hashed_string&, vector<const GameObject*>& ) const;
} // namespace sw
