/**
 * @file GameObjectRegistry.cpp
 * @brief 씬 하나의 오브젝트 레지스트리와 컴포넌트 풀 표(`ComponentPoolTable`), 시작 대기열(`ComponentBeginPlayQueue`)입니다.
 */
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObjectRegistry.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Container/span.h"
#include "Core/Container/unordered_set.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/ObjectIDAllocatorSubsystem.h"
#include "Engine/World/Object/GameObject/Tick/SceneTickScheduler.h"
#include "Engine/World/Object/GameObject/Tick/StructuralChangeBuffer.h"
#include "Engine/World/Object/GameObject/Tick/TickRegistry.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    /**
     * @struct ScopedIteration
     * @brief 순회(`visitGameObjects` · `visitComponentsOfType`)가 공유 잠금을 쥔 동안을 표시합니다(스레드별 범위 사슬). 그 안에서 구조를 바꾸는 호출은 Debug 에서 단언합니다.
     * @details `_mutex` 는 재진입하지 않는다. 순회 콜백이 오브젝트를 만들거나(배타 잠금) 컴포넌트를 붙이면(풀 맵의 배타 잠금) 같은
     *          스레드가 자기 공유 잠금을 기다리며 멈춘다. 예를 들어 beginPlay → onBeginPlay → addTag → addComponent 경로에서 에디터 Play 가 멈춘다.
     *          멈추는 대신 단언으로 알린다. 범위 사슬은 엔진 쪽 변수 하나라서 모듈이 순회를 인스턴스화해도 같은 변수를 본다.
     *          범위가 도는 저장소를 들고 있어서, 콜백 안의 찾기(`findGameObjectByName`, 넘침 맵을 보는 `findGameObjectByID`)는 이미 쥔 공유 잠금을 다시 잡지 않는다.
     */
    struct GameObjectRegistry::ScopedIteration
    {
        explicit ScopedIteration( const GameObjectRegistry& registry );
        ~ScopedIteration();
        ScopedIteration( const ScopedIteration& )            = delete;
        ScopedIteration& operator=( const ScopedIteration& ) = delete;
        /** @brief 지금 스레드가 순회 콜백 안에 있으면 true 입니다. */
        static bool isIterating();
        /** @brief 지금 스레드가 @p registry 를 도는 중이라 그 `_mutex` 공유 잠금을 이미 쥐었으면 true 입니다. */
        static bool isIterating( const GameObjectRegistry& registry );

    private:
        const GameObjectRegistry* _pRegistry;
        const ScopedIteration*    _pOuter; ///< 이 스레드에서 바깥에 열린 범위(다른 저장소를 도는 콜백 안에서 또 돌 때)
    };

    namespace
    {
        struct GameObjectRegistryInternal
        {
            /** @brief 이 스레드에서 가장 안쪽에 열린 `ScopedIteration` 입니다(바깥 범위는 `_pOuter` 로 잇는다). Engine 의 이 TU 하나에만 있습니다. */
            inline static thread_local const GameObjectRegistry::ScopedIteration* t_pInnerScope = nullptr;
        };

        /**
         * @brief 저장소 `_mutex` 를 공유로 잡되, 이 스레드가 그 저장소를 도는 콜백 안이면(`ScopedIteration::isIterating`) 이미 쥔 잠금을 씁니다.
         * @details 같은 스레드가 공유 잠금을 다시 잡으면 그 사이에 기다리기 시작한 배타 잠금 뒤에 줄을 서서 자기 잠금을 기다린다(`spin_lock` 은 쓰기 우선).
         *          `sw::spin_lock` 은 검사 빌드에서 그 재진입을 멈추게 한다. 어느 쪽이든 범위 동안 이 스레드가 공유 잠금을 쥐므로 분석에는 잡은 것으로 알린다
         *          (몸체는 쥠 여부가 값이라 `unique_lock` 처럼 분석에서 뺀다).
         */
        class SW_SCOPED_CAPABILITY RegistryReadLock
        {
        public:
            RegistryReadLock( spin_lock& lock, bool bAlreadyHeld ) SW_ACQUIRE_SHARED_LOCK( lock ) SW_NO_THREAD_SAFETY_ANALYSIS
                : _pLock{ bAlreadyHeld ? nullptr : &lock }
            {
                if ( _pLock != nullptr )
                    _pLock->lock_shared();
            }

            ~RegistryReadLock() SW_RELEASE_LOCK() SW_NO_THREAD_SAFETY_ANALYSIS
            {
                if ( _pLock != nullptr )
                    _pLock->unlock_shared();
            }

            RegistryReadLock( const RegistryReadLock& )            = delete;
            RegistryReadLock& operator=( const RegistryReadLock& ) = delete;

        private:
            spin_lock* _pLock;
        };
    } // namespace

    GameObjectRegistry::GameObjectRegistry( GameObjectManager& manager, SceneTickScheduler& tickScheduler, const StructuralChangeBuffer& structuralChangeBuffer, ObjectIDAllocatorSubsystem& idSpace )
        : _pManager{ &manager }
        , _pIDSpace{ &idSpace }
        , _pTickRegistry{ &tickScheduler.getTickRegistry() }
        , _pStructuralChangeBuffer{ &structuralChangeBuffer }
        , _poolGameObject{ ComponentPoolEntry::kMemoryTag, 256 }
        , _componentPoolTable{}
        , _listGameObject{}
        , _mapNameToObject{}
        , _mapNameSuffix{}
        , _mapBaseNameToObject{}
        , _objectIDTable{}
        , _listPendingAdd{}
        , _listStagedObject{}
        , _listPendingDestroyObject{}
        , _listPendingDestroyComponent{}
        , _listProcessingDestroyObject{}
        , _listProcessingDestroyComponent{}
        , _mutex{}
        , _bProcessingDestruction{ SW_FALSE }
        , _listPlayIteration{}
        , _beginPlayQueue{}
        , _structureGeneration{ allocateID() << kStructureGenerationShift }
    {
    }

    GameObjectRegistry::ScopedIteration::ScopedIteration( const GameObjectRegistry& registry )
        : _pRegistry{ &registry }
        , _pOuter{ GameObjectRegistryInternal::t_pInnerScope }
    {
        GameObjectRegistryInternal::t_pInnerScope = this;
    }

    GameObjectRegistry::ScopedIteration::~ScopedIteration()
    {
        SW_ASSERT( GameObjectRegistryInternal::t_pInnerScope == this ); // 범위는 스택이다
        GameObjectRegistryInternal::t_pInnerScope = _pOuter;
    }

    bool GameObjectRegistry::ScopedIteration::isIterating()
    {
        return GameObjectRegistryInternal::t_pInnerScope != nullptr;
    }

    bool GameObjectRegistry::ScopedIteration::isIterating( const GameObjectRegistry& registry )
    {
        for ( const ScopedIteration* pScope = GameObjectRegistryInternal::t_pInnerScope; pScope != nullptr; pScope = pScope->_pOuter )
        {
            if ( pScope->_pRegistry == &registry )
                return true;
        }
        return false;
    }

    GameObject* GameObjectRegistry::createGameObject( const hashed_string& name )
    {
        SW_ASSERT( ScopedIteration::isIterating() == false );
        const ScopedDeferredLog deferredLog;
        unique_lock<spin_lock>  lock{ _mutex };
        return createGameObjectLocked( name, allocateID() );
    }

    GameObject* GameObjectRegistry::createGameObjectWithID( const hashed_string& name, uint64 objectID )
    {
        SW_ASSERT( ScopedIteration::isIterating() == false );
        const ScopedDeferredLog deferredLog;
        unique_lock<spin_lock>  lock{ _mutex };
        if ( objectID == 0 )
            return createGameObjectLocked( name, allocateID() );

        // 그 id 로 등록된 것이 아직 있으면(삭제 대기 포함) 쓰지 않는다. 이전 오브젝트의 지연 파괴가 id 로 정리하는 항목을 새 오브젝트의 항목까지 지우게 된다.
        if ( findRegisteredLocked( objectID ) != nullptr )
        {
            GameObject* pRenamed = createGameObjectLocked( name, allocateID() );
            lock.unlock(); // 잠금은 잎이다 — 로그는 놓은 뒤에 쓴다
            SW_LOG_WARNING_ID( "GameObjectRegistry.CreateGameObjectWithIDIdStillRegistered", "createGameObjectWithID: id %# is still registered, so '%#' gets a new id. Handles to the old object will not follow it.", objectID, name.c_str() );
            return pRenamed;
        }

        return createGameObjectLocked( name, _pIDSpace->reserveObjectID( objectID ) );
    }

    GameObject* GameObjectRegistry::createGameObjectLocked( const hashed_string& name, uint64 objectID )
    {
        SW_ASSERT( objectID <= GameObjectHandle::kMaxObjectID );
        NameEntry           nameEntry{};
        const hashed_string uniqueName = makeUniqueNameLocked( name, nameEntry );
        GameObject*         pTarget    = _poolGameObject.create( uniqueName );
        pTarget->_objectID             = objectID;
        pTarget->_pOwnerManager        = _pManager;

        nameEntry._pObject = pTarget;
        _mapNameToObject.insert_or_assign( uniqueName, nameEntry );
        addBaseNameLocked( uniqueName, pTarget );
        _objectIDTable.insert( objectID, pTarget );

        _listPendingAdd.push_back( pTarget );
        notifyStructureChanged();
        if ( _pManager->isTransient() == false ) // 프리팹 원형 같은 씬 밖 매니저는 게임의 생성이 아니다
            SW_PROFILE_COUNT( ProfileKey::kObjectsSpawned.c_str(), 1 );
        return pTarget;
    }

    /**
     * @brief 게임 오브젝트 이름이 바뀌면 이름 검색 맵을 갱신합니다.
     */
    void GameObjectRegistry::notifyNameChanged( GameObject* pTarget, const hashed_string& oldName, const hashed_string& newName )
    {
        if ( pTarget == nullptr )
            return;
        SW_ASSERT( ScopedIteration::isIterating() == false );

        const ScopedDeferredLog deferredLog;
        unique_lock<spin_lock>  lock{ _mutex };
        if ( findRegisteredLocked( pTarget->getObjectID() ) != pTarget )
            return;
        notifyStructureChanged();

        const auto oldIt         = _mapNameToObject.find( oldName );
        const bool bOwnsOldEntry = oldIt != _mapNameToObject.end() && oldIt->second._pObject == pTarget;

        // 번호를 붙여 받은 이름(`Bullet_3`)을 그 밑 이름(`Bullet`)으로 되돌리는데 밑 이름을 다른 오브젝트가 쓰고 있으면, 다시 유일화해도
        // 번호만 바뀐다. 그대로 둔다. 프리팹 스폰이 그 경우다. 만들 때 `Bullet_3`, 상태를 읽으며 저장된 이름 `Bullet` 으로 한 번,
        // 인스턴스 이름을 다시 설정하며 또 한 번 바뀐다. 그때마다 유일화하면 스폰 하나가 번호 셋(intern 셋)을 쓴다.
        const bool bKeepRenumberedName = bOwnsOldEntry && oldIt->second._suffix != 0 && oldIt->second._baseName == newName && isNameTakenLocked( newName );
        if ( bKeepRenumberedName )
        {
            pTarget->_name = oldName;
            return;
        }
        if ( bOwnsOldEntry )
        {
            releaseNameSuffixLocked( oldIt->second );
            _mapNameToObject.erase( oldIt );
        }
        removeBaseNameLocked( oldName, pTarget );

        NameEntry           nameEntry{};
        const hashed_string uniqueName = makeUniqueNameLocked( newName, nameEntry );
        if ( uniqueName != newName )
            pTarget->_name = uniqueName;
        nameEntry._pObject = pTarget;
        _mapNameToObject.insert_or_assign( uniqueName, nameEntry );
        addBaseNameLocked( uniqueName, pTarget );
    }

    template <typename TObject>
    void GameObjectRegistry::collectGameObjectsByBaseName( const hashed_string& baseName, vector<TObject*>& outListGameObject ) const
    {
        outListGameObject.clear();
        const RegistryReadLock lock{ _mutex, ScopedIteration::isIterating( *this ) };
        const auto             it = _mapBaseNameToObject.find( baseName );
        if ( it == _mapBaseNameToObject.end() )
            return;
        for ( const auto& entry : it->second )
        {
            if ( entry.first->isPendingDestroy() == false )
                outListGameObject.push_back( entry.first );
        }
    }
    template void GameObjectRegistry::collectGameObjectsByBaseName<GameObject>( const hashed_string&, vector<GameObject*>& ) const;
    template void GameObjectRegistry::collectGameObjectsByBaseName<const GameObject>( const hashed_string&, vector<const GameObject*>& ) const;

    string_view GameObjectRegistry::computeBaseName( string_view name )
    {
        const size_t underscore = name.rfind( '_' );
        const bool   bHasNumber = underscore != string_view::npos && underscore + 1 < name.size() && name[underscore + 1] != '0';
        if ( bHasNumber == false )
            return name;
        for ( size_t index = underscore + 1; index < name.size(); ++index )
        {
            if ( CharUtil::isDigit( name[index] ) == false )
                return name;
        }
        return name.substr( 0, underscore );
    }

    hashed_string GameObjectRegistry::makeBaseNameKey( const hashed_string& name )
    {
        const string_view text{ name.c_str() };
        const string_view base = computeBaseName( text );
        return base.size() == text.size() ? name : hashed_string( base.data(), static_cast<uint32>( base.size() ) );
    }

    void GameObjectRegistry::addBaseNameLocked( const hashed_string& name, GameObject* pTarget )
    {
        _mapBaseNameToObject[makeBaseNameKey( name )].insert_or_assign( pTarget, name );
    }

    void GameObjectRegistry::removeBaseNameLocked( const hashed_string& name, GameObject* pTarget )
    {
        const auto it = _mapBaseNameToObject.find( makeBaseNameKey( name ) );
        if ( it == _mapBaseNameToObject.end() )
            return;
        (void)it->second.erase( pTarget ); // 없으면 이미 빠진 것이다
        if ( it->second.empty() )
            _mapBaseNameToObject.erase( it );
    }

    GameObject* GameObjectRegistry::findGameObjectByName( const hashed_string& name ) const
    {
        const RegistryReadLock lock{ _mutex, ScopedIteration::isIterating( *this ) };
        auto                   it = _mapNameToObject.find( name );
        if ( it == _mapNameToObject.end() )
            return nullptr;
        GameObject* pTarget = it->second._pObject;
        return ( pTarget != nullptr && pTarget->isPendingDestroy() == false ) ? pTarget : nullptr;
    }

    void GameObjectRegistry::ObjectIDTable::insert( uint64 objectID, GameObject* pObject )
    {
        atomic<GameObject*>* pSlot         = _listSlot.getOrCreate( objectID & ( kSlotCount - 1 ) );
        const GameObject*    pOccupant     = pSlot != nullptr ? pSlot->load( std::memory_order_relaxed ) : nullptr;
        const bool           bTakenByOther = pOccupant != nullptr && pOccupant != pObject;
        if ( pSlot == nullptr || bTakenByOther )
        {
            _mapOverflow.insert_or_assign( objectID, pObject );
            _overflowCount.store( static_cast<uint32>( _mapOverflow.size() ), std::memory_order_release );
            return;
        }
        // 칸을 발행하기 전에 적는다. 읽는 쪽은 칸을 acquire 로 읽은 뒤 이것을 보므로, 감긴 id 의 오브젝트를 보는 쪽은 반드시 0 을 본다.
        if ( objectID >= kSlotCount )
            _compareFromKey.store( 0, std::memory_order_relaxed );
        pSlot->store( pObject, std::memory_order_release );
    }

    void GameObjectRegistry::ObjectIDTable::erase( uint64 objectID, const GameObject* pObject )
    {
        atomic<GameObject*>* pSlot = _listSlot.find( objectID & ( kSlotCount - 1 ) ); // 빼는 길이라 청크를 새로 만들지 않는다
        if ( pSlot != nullptr && pSlot->load( std::memory_order_relaxed ) == pObject )
        {
            pSlot->store( nullptr, std::memory_order_release );
            return;
        }
        _mapOverflow.erase( objectID );
        _overflowCount.store( static_cast<uint32>( _mapOverflow.size() ), std::memory_order_release );
    }

    GameObject* GameObjectRegistry::ObjectIDTable::findInSlot( uint64 objectID ) const
    {
        const atomic<GameObject*>* pSlot = _listSlot.find( objectID & ( kSlotCount - 1 ) );
        if ( pSlot == nullptr )
            return nullptr;
        GameObject* pObject = pSlot->load( std::memory_order_acquire );
        if ( pObject == nullptr )
            return nullptr;
        // 묻는 id 가 감긴 것이거나 감긴 id 가 들어온 적이 있을 때(`_compareFromKey` 가 0)만 오브젝트의 id 를 견준다.
        if ( objectID >= _compareFromKey.load( std::memory_order_relaxed ) && pObject->getObjectID() != objectID )
            return nullptr;
        return pObject;
    }

    GameObject* GameObjectRegistry::ObjectIDTable::find( uint64 objectID ) const
    {
        GameObject* pObject = findInSlot( objectID );
        if ( pObject != nullptr )
            return pObject;
        const auto it = _mapOverflow.find( objectID );
        return it != _mapOverflow.end() ? it->second : nullptr;
    }

    void GameObjectRegistry::ObjectIDTable::clear()
    {
        _mapOverflow.clear();
        _overflowCount.store( 0, std::memory_order_release );
        _listSlot.forEachElement( []( atomic<GameObject*>& slot )
        { slot.store( nullptr, std::memory_order_release ); } );
        _compareFromKey.store( kSlotCount, std::memory_order_relaxed );
    }

    GameObject* GameObjectRegistry::findRegisteredLocked( uint64 objectID ) const
    {
        return _objectIDTable.find( objectID );
    }

    GameObject* GameObjectRegistry::findGameObjectByID( uint64 objectID ) const
    {
        // 빠른 경로: 잠금도 해시도 없다. 핸들 해석이 프레임당 오브젝트 수만큼 도는 곳이라
        // 공유 잠금 하나가 곧 밀리초가 된다(벤치 실측: 호출당 110ns → 프레임당 2.2ms).
        GameObject* pSlotObject = _objectIDTable.findInSlot( objectID );
        if ( pSlotObject != nullptr )
            return ( pSlotObject->isPendingDestroy() == false ) ? pSlotObject : nullptr;

        // 칸이 막혀 넘침 맵에 들어간 오브젝트가 있을 때만 잠근다(보통 없다). 없는 id 를 묻는 핸들(파괴된 대상)도 잠그지 않는다.
        if ( _objectIDTable.getOverflowCount() == 0 )
            return nullptr;
        const RegistryReadLock lock{ _mutex, ScopedIteration::isIterating( *this ) };
        GameObject* const      pTarget = _objectIDTable.find( objectID );
        return ( pTarget != nullptr && pTarget->isPendingDestroy() == false ) ? pTarget : nullptr;
    }

    GameObject* GameObjectRegistry::resolveGameObject( GameObjectHandle handle ) const
    {
        GameObject* const pObject = findGameObjectByID( handle.objectID() );
        return pObject != nullptr && pObject->getHandle() == handle ? pObject : nullptr; // 다른 생을 가리키면 없는 대상이다
    }

    void GameObjectRegistry::getAllGameObjects( vector<GameObject*>& outListGameObject ) const
    {
        outListGameObject.clear();
        const RegistryReadLock lock{ _mutex, ScopedIteration::isIterating( *this ) };
        outListGameObject.reserve( _listGameObject.size() + _listPendingAdd.size() );
        outListGameObject.insert( outListGameObject.end(), _listGameObject.begin(), _listGameObject.end() );
        outListGameObject.insert( outListGameObject.end(), _listPendingAdd.begin(), _listPendingAdd.end() );
    }

    void GameObjectRegistry::visitGameObjects( void ( *pVisit )( void* pContext, GameObject* pTarget ), void* pContext ) const
    {
        const ScopedDeferredLog deferredLog; // 콜백은 부르는 쪽 코드라 로그를 남길 수 있다 — 잠금을 놓은 뒤에 쓴다
        const RegistryReadLock  lock{ _mutex, ScopedIteration::isIterating( *this ) };
        const ScopedIteration   iterationScope{ *this };
        for ( const vector<GameObject*>* pList : { &_listGameObject, &_listPendingAdd } )
        {
            for ( GameObject* pTarget : *pList )
            {
                if ( pTarget != nullptr && pTarget->isPendingDestroy() == false )
                    pVisit( pContext, pTarget );
            }
        }
    }

    void GameObjectRegistry::visitComponentsOfType( const TypeInfo* pToType, void ( *pVisit )( void* pContext, Component* pComp ), void* pContext ) const
    {
        if ( pToType == nullptr )
            return;
        const ScopedDeferredLog deferredLog; // `visitGameObjects` 와 같은 까닭
        const RegistryReadLock  lock{ _mutex, ScopedIteration::isIterating( *this ) };
        const ScopedIteration   iterationScope{ *this };
        for ( const ComponentPoolEntry* pEntry : _componentPoolTable.getEntries() )
        {
            if ( TypeCastUtil::isTypeDerivedFrom( pEntry->_pType, pToType ) == false )
                continue;
            for ( Component* pComp : pEntry->_listComponent )
            {
                // Debug 에서만 불변식을 확인한다. 소유자를 먼저 읽어야 한다. 컴포넌트 표시가 오브젝트 표시보다 먼저라, 오브젝트가 삭제 대기인 것을
                // 본 뒤에는 컴포넌트도 삭제 대기로 보인다. 순서를 바꾸면 그 사이에 표시한 다른 스레드 때문에 거짓으로 걸린다.
                SW_ASSERT( pComp->getOwner().isPendingDestroy() == false || pComp->isPendingDestroy() );
                if ( pComp->isPendingDestroy() || pComp->isStaged() ) // 나눠 짓는 셀의 컴포넌트는 다 지어 드러날 때까지 보이지 않는다
                    continue;
                pVisit( pContext, pComp );
            }
        }
    }

    void GameObjectRegistry::beginPlay()
    {
        // 표시를 먼저 켠다. 순회하는 동안 onBeginPlay 가 붙이는 컴포넌트도 대기열에 들어간다(이미 시작했으면 비트가 걸러 낸다).
        _beginPlayQueue.start();
        mergePendingAdds();
        // 잠금을 쥔 채 컴포넌트 코드를 부르지 않는다. 순회의 공유 잠금 안에서 onBeginPlay 를 부르면, onBeginPlay 가
        // 태그를 붙일 때(`addTag` → `addComponent<TagComponent>` → 풀 맵의 배타 잠금) 같은 스레드가 자기 공유 잠금을 기다려
        // 에디터 Play 가 멈춘다. 목록을 받아 잠금 없이 순회한다. 활성 여부와 무관하게
        // 시작한다(언리얼과 같다. 짝은 컴포넌트의 "시작됨" 비트가 맞춘다). 순회하는 동안 생긴 오브젝트는 아래 대기열 처리가 시작한다.
        getAllGameObjects( _listPlayIteration );
        for ( GameObject* pTarget : _listPlayIteration )
        {
            if ( pTarget != nullptr && pTarget->isPendingDestroy() == false )
                pTarget->beginPlay();
        }
        _listPlayIteration.clear();
        dispatchPendingBeginPlay();
    }

    void GameObjectRegistry::endPlay()
    {
        _beginPlayQueue.stop();
        getAllGameObjects( _listPlayIteration );
        for ( GameObject* pTarget : _listPlayIteration )
        {
            if ( pTarget != nullptr && pTarget->isPendingDestroy() == false )
                pTarget->endPlay();
        }
        _listPlayIteration.clear();
    }

    void ComponentBeginPlayQueue::stop()
    {
        _bHasBegunPlay.store( false, std::memory_order_release );
        clear();
    }

    void ComponentBeginPlayQueue::push( ComponentHandle handle )
    {
        scoped_lock<mutex> lock{ _mutex };
        _listPending.push_back( handle );
    }

    void ComponentBeginPlayQueue::clear()
    {
        scoped_lock<mutex> lock{ _mutex };
        _listPending.clear();
    }

    bool ComponentBeginPlayQueue::dispatch( const GameObjectRegistry& store )
    {
        {
            scoped_lock<mutex> lock{ _mutex };
            if ( _listPending.empty() )
                return false;
            _listProcessing.swap( _listPending );
        }
        bool bDispatched = false;
        // 삭제 대기면 dispatchBeginPlay 가 거른다.
        vector<ComponentHandle> listStillStaged;
        for ( const ComponentHandle handle : _listProcessing )
        {
            Component* pComp = store.resolveComponent( handle );
            if ( pComp != nullptr && pComp->isStaged() )
            {
                listStillStaged.push_back( handle );
            }
            else if ( pComp != nullptr )
            {
                pComp->dispatchBeginPlay();
                bDispatched = true;
            }
        }
        _listProcessing.clear();
        if ( listStillStaged.empty() == false )
        {
            scoped_lock<mutex> lock{ _mutex };
            _listPending.insert( _listPending.end(), listStillStaged.begin(), listStillStaged.end() );
        }
        return bDispatched;
    }

    Component* GameObjectRegistry::resolveComponent( ComponentHandle handle ) const
    {
        if ( handle.isValid() == false )
            return nullptr;
        GameObject* pTarget = findGameObjectByID( handle.objectID() );
        if ( pTarget == nullptr )
            return nullptr;
        return pTarget->findComponentByID( handle.getComponentID(), true );
    }

    void GameObjectRegistry::destroyGameObject( GameObject* pTarget )
    {
        if ( pTarget == nullptr )
            return;
        SW_ASSERT( ScopedIteration::isIterating() == false );

        // 표시를 먼저, 원자적으로 선점한다. 같은 오브젝트를 두 번 지우면(틱 뒤 작업 둘이 같은 적을 지우거나, 로드 워커가 겹치는 경우) 선점한 쪽만 진행해
        // 파괴 목록에 같은 포인터가 두 번 들어가지 않는다(`_poolGameObject.destroy` 가 같은 블록을 두 번 반납하지 않는다).
        // 병렬 틱은 여기로 오지 않는다(매니저가 `StructuralChangeBuffer::isInParallelTick` 이면 틱 뒤로 미룬다) — 표시가 서는 순서는 늘 정해져 있다.
        // 컴포넌트 표시는 선점 안에서 오브젝트 표시보다 먼저 한다(`GameObject::tryMarkPendingDestroy`) — 순회(`visitComponentsOfType`)가 컴포넌트 표시만 읽는다(헤더 설명).
        // 계층 활성은 다시 맞추지 않는다. 삭제 대기는 그 값의 입력이 아니다.
        // 자손은 명시적 스택으로 걷는다. 재귀면 깊이가 계층 깊이라 깊은 계층에서 스택이 넘친다.
        vector<GameObject*> listMarked;
        vector<GameObject*> listStack;
        vector<GameObject*> listChild;
        listStack.push_back( pTarget );
        while ( listStack.empty() == false )
        {
            GameObject* const pObject = listStack.back();
            listStack.pop_back();
            if ( pObject->tryMarkPendingDestroy() == false )
                continue;
            // 표시한 순간 순회에서 빠진다. 해체(지연 파괴 · `clear`)는 늘 세대가 오른 뒤라, 포인터를 캐시한 쪽은 쓰기 전에 세대만 보면 해체된 포인터를 읽지 않는다.
            notifyStructureChanged();
            listMarked.push_back( pObject );
            listChild.clear();
            pObject->getChildren( listChild );
            for ( GameObject* pChild : listChild )
            {
                if ( pChild != nullptr && pChild->isKeptWhenParentDestroyed() == false )
                    listStack.push_back( pChild );
            }
        }
        if ( listMarked.empty() )
            return;
        if ( _pManager->isTransient() == false )
            SW_PROFILE_COUNT( ProfileKey::kObjectsDestroyed.c_str(), listMarked.size() );

        {
            // 표시한 차례를 거꾸로 넣는다. 그러면 자손이 조상보다 앞서고 형제는 붙은 순서다(재귀의 후위 순서와 같다 — 지연 파괴가 자식을 부모보다 먼저 해체한다).
            unique_lock<spin_lock> lock{ _mutex };
            for ( size_t markedIndex = listMarked.size(); markedIndex > 0; --markedIndex )
            {
                _listPendingDestroyObject.push_back( listMarked[markedIndex - 1] );
            }
        }
        // 틱 레지스트리에는 아무것도 알리지 않는다. 삭제 대기 오브젝트는 디스패치가 건너뛰고, 실제 파괴가 레지스트리에서 뺀다.
    }

    void GameObjectRegistry::destroyComponent( Component* pComp )
    {
        SW_ASSERT( ScopedIteration::isIterating() == false );
        if ( pComp == nullptr )
            return;
        // destroyGameObject 와 같은 이유로 먼저 선점한다. 여기 목록에 두 번 들어가면
        // `removeComponent` 가 두 번 불리고 컴포넌트 풀이 같은 블록을 두 번 받는다.
        if ( pComp->tryMarkPendingDestroy() == false )
            return;

        // 포인터가 아니라 핸들로 기록한다. 대기열에 선 뒤에도 즉시 경로(틱 밖의 `removeComponent`, 상태를 되돌리는 로드의
        // `clearComponents`)가 먼저 해제할 수 있다. 날 포인터로 보관하면 처리할 때 해제된 블록을(그새 같은 위치에 새
        // 컴포넌트가 들어왔으면 엉뚱한 컴포넌트를) 지운다. 핸들은 처리할 때 다시 찾아, 이미 없으면 건너뛴다.
        unique_lock<spin_lock> lock{ _mutex };
        _listPendingDestroyComponent.push_back( pComp->getHandle() );
        // 틱에 참여하던 컴포넌트면 소유 오브젝트의 항목을 다시 만들게 한다. 나머지는 레지스트리와 무관하다.
        if ( pComp->hasTickJobs() )
            _pTickRegistry->markObjectDirty( &pComp->getOwner() );
    }

    void GameObjectRegistry::destroyComponentInstance( Component* pComp )
    {
        if ( pComp == nullptr )
            return;
        // 해체는 동결 구간(틱 · 콜백) 밖에서만 한다. 구간 안의 제거와 비우기는 미뤄지고, 파괴 단계의 지연 파괴가 여기로 온다.
        SW_ASSERT( _pStructuralChangeBuffer->isComponentDestroyDeferred() == false );

        // 버킷에서 먼저 뺀다. 오브젝트 목록에서 빠진 뒤라(`removeComponent`, `clearComponents`) 아래 콜백(onEndPlay, onUnregister) 동안
        // 매니저 순회에도 보이지 않아야 오브젝트 순회와 같은 답이다. 배타 잠금을 새로 잡으므로 순회 콜백 안에서 부르면 멈춘다(단언으로 알린다).
        ComponentPoolEntry* pEntry = pComp->_pPoolEntry;
        if ( pEntry != nullptr && pComp->_poolEntrySlot != Component::kNotInPoolEntry )
        {
            SW_ASSERT( ScopedIteration::isIterating() == false );
            unique_lock<spin_lock> lock{ _mutex };
            _componentPoolTable.removeFromBucket( pComp );
        }

        // 컴포넌트 해체는 여기 하나다. 등록 해제, 파괴 콜백, 소멸, 반납 순서로 진행한다.
        // 레지스트리는 raw 포인터를 가지고 있다(렌더 경로가 프레임마다 전부 훑으므로 핸들은 비싸다). 그래서 메모리를 실제로 해제하는
        // 이 지점에서 등록을 해제해 "등록된 채로 해제"가 구조적으로 없게 한다. `onUnregister` 는 여기서 정확히 한 번 불린다.
        // 소멸자 호출 전이어야 가상 디스패치가 유효하다. 시작했던 컴포넌트는 여기서 끝낸다. 분리, 비우기, 지연 파괴, 모듈 언로드가
        // 모두 이 한 곳을 지나므로 onEndPlay 가 빠지는 경로가 없다(모듈 코드가 아직 로드되어 있는 시점이다).
        pComp->dispatchEndPlay();
        pComp->dispatchUnregister( *_pManager ); // 미룬 등록을 받기 전에 해체되면(씬을 버림) 부르지 않는다
        if ( pComp->isSceneComponent() )
            static_cast<SceneComponent*>( pComp )->unlinkFromManager( *_pManager );
        pComp->onDestroy();

        // 풀은 컴포넌트가 가지고 있다(`_pPoolEntry`. 생성할 때 기록한다). 이름이나 타입 테이블로 다시 찾지 않는다. 이름은 바뀔 수 있고
        // 타입은 그새 해제될 수 있어, 찾지 못하면 풀 블록을 힙으로 반납해 힙이 깨진다(Shipping 0xc0000374). 항목은 한 번
        // 만들어지면 매니저가 죽을 때까지 그 위치에 있고 풀은 자체 잠금을 가지고 있으므로 _mutex 없이 반납한다.
        if ( pEntry != nullptr )
        {
            pComp->~Component();
            pEntry->_pool.free( pComp );
            return;
        }

        Memory::destroy( pComp );
    }

    void GameObjectRegistry::processDeferredDestruction( vector<uint64>& outListDestroyedID )
    {
        // 처리 목록을 돌며 컴포넌트와 오브젝트 소멸자를 부른다. 그 안에서 다시 들어오면 순회 중인 목록을 맞바꿔 버린다.
        SW_ASSERT( _bProcessingDestruction == false );
        // 동결 구간 안이면 아래 `removeComponent` 가 다시 미루기만 해 아무것도 빠지지 않는다.
        SW_ASSERT( _pStructuralChangeBuffer->isComponentDestroyDeferred() == false );
        {
            unique_lock<spin_lock> lock{ _mutex };
            if ( _listPendingDestroyObject.empty() && _listPendingDestroyComponent.empty() )
                return;

            _listProcessingDestroyObject.swap( _listPendingDestroyObject );
            _listProcessingDestroyComponent.swap( _listPendingDestroyComponent );
        }
        _bProcessingDestruction = SW_TRUE;

        for ( const ComponentHandle handle : _listProcessingDestroyComponent )
        {
            // 소유 오브젝트가 삭제 대기면 건너뛴다. 오브젝트를 없앨 때 컴포넌트도 함께 없앤다(아래). 즉시 경로가 이미 해제했으면
            // 목록에 없다. 둘 다 아니고 여전히 삭제 표시된 것만 뺀다.
            Component* pComp = resolveComponent( handle );
            if ( pComp != nullptr && pComp->isPendingDestroy() )
                (void)pComp->getOwner().removeComponent( pComp ); // 실패(목록에 없음)는 removeComponent 가 알린다
        }

        if ( _listProcessingDestroyObject.empty() == false )
        {
            unique_lock<spin_lock>     lock{ _mutex };
            unordered_set<GameObject*> uniqueUnmerged;
            for ( GameObject* pTarget : _listProcessingDestroyObject )
            {
                if ( pTarget != nullptr )
                {
                    const uint32 index = pTarget->_managerIndex;
                    if ( index < _listGameObject.size() && _listGameObject[index] == pTarget )
                    {
                        GameObject* pBackObject    = _listGameObject.back();
                        _listGameObject[index]     = pBackObject;
                        pBackObject->_managerIndex = index;
                        _listGameObject.pop_back();
                    }
                    else
                    {
                        // 본 목록에 없으면 이번 프레임에 만들어져 아직 병합되지 않은 것이다(나눠 짓는 셀의 드러나지 않은 오브젝트면 `_listStagedObject`).
                        // 모아 두었다가 아래에서 두 대기 목록을 한 번씩만 훑는다 — 오브젝트마다 훑으면 만들고 바로 지운 수의 제곱이다.
                        uniqueUnmerged.insert( pTarget );
                    }
                    const auto nameIt = _mapNameToObject.find( pTarget->getName() );
                    if ( nameIt != _mapNameToObject.end() && nameIt->second._pObject == pTarget )
                    {
                        releaseNameSuffixLocked( nameIt->second );
                        _mapNameToObject.erase( nameIt );
                    }
                    removeBaseNameLocked( pTarget->getName(), pTarget );
                    _objectIDTable.erase( pTarget->getObjectID(), pTarget );
                    outListDestroyedID.push_back( pTarget->getObjectID() );
                }
            }
            if ( uniqueUnmerged.empty() == false )
            {
                const auto isUnmerged = [&uniqueUnmerged]( GameObject* pTarget )
                { return ContainerUtil::contains( uniqueUnmerged, pTarget ); };
                (void)VectorUtil::removeIf( _listPendingAdd, isUnmerged );
                (void)VectorUtil::removeIf( _listStagedObject, isUnmerged ); // 둘 다에 없으면 이미 빠진 것이다
            }
        }
        // 처리 목록은 이 함수만 만진다(대기 목록과 맞바꾼 것이다). 지역 벡터로 복사하지 않는다. 목록은 용량을 가지고 있다.
        for ( GameObject* pTarget : _listProcessingDestroyObject )
        {
            if ( pTarget == nullptr )
                continue;
#if defined( SW_DO_CHECKS )
            // 순회가 컴포넌트 표시만 보는 근거(`GameObject::isPendingDestroy` 의 불변식)를 파괴 직전에 확인한다. 깨졌으면 그 프레임 동안 순회가
            // 삭제 예정 오브젝트의 컴포넌트를 방문했다.
            for ( const Component* pComp : pTarget->getComponents() )
            {
                SW_ASSERT( pComp == nullptr || pComp->isPendingDestroy() );
            }
#endif
            // 메모리를 해제하기 전에 레지스트리의 그룹 목록에서 뺀다. 제거한 컴포넌트 쪽은 소유 오브젝트가 표시되어 틱 전에 다시 만들어진다.
            _pTickRegistry->unregisterObject( pTarget );
            _poolGameObject.destroy( pTarget );
        }
        _listProcessingDestroyObject.clear();
        _listProcessingDestroyComponent.clear();
        _bProcessingDestruction = SW_FALSE;
        // 해체 콜백(onDestroy)이 같은 id 로 다시 만든 오브젝트의 id 는 알리지 않는다. 받는 쪽이 산 오브젝트의 기록을 지우게 된다.
        // 해체가 끝난 뒤에 본다. 앞 호출(`destroyComponentsOfModule` 의 첫 거두기)이 덧붙인 id 도 함께 본다.
        (void)VectorUtil::removeIf( outListDestroyedID, [this]( uint64 objectID )
        { return findGameObjectByID( objectID ) != nullptr; } );
    }

    void GameObjectRegistry::clear()
    {
        // 지연 파괴가 도는 목록을 여기서 비우면 그 루프가 풀린 메모리를 읽는다.
        SW_ASSERT( _bProcessingDestruction == false );
        // 해체 콜백(onDestroy · onEndPlay)이 새 오브젝트를 만들 수 있다(죽을 때 남기는 파편 · 드롭). 한 번만 거두면 그것들이 대기 목록에 남은 채 아래에서
        // 풀이 비워져, 대기 목록 · 이름 색인이 풀린 메모리를 가리켰다. 거둘 것이 없어질 때까지 다시 거둔다(고정점). 언리얼은 월드 정리 중 생성을 막는다 —
        // 여기서는 막지 않고 함께 거둔다(생성 경로마다 실패를 받게 하지 않는다).
        uint32 round = 0;
        for ( ;; )
        {
            vector<GameObject*> listToDestroy;
            {
                unique_lock<spin_lock> lock{ _mutex };

                listToDestroy.reserve( _listGameObject.size() + _listPendingAdd.size() + _listStagedObject.size() );
                listToDestroy.insert( listToDestroy.end(), _listGameObject.begin(), _listGameObject.end() );
                listToDestroy.insert( listToDestroy.end(), _listPendingAdd.begin(), _listPendingAdd.end() );
                listToDestroy.insert( listToDestroy.end(), _listStagedObject.begin(), _listStagedObject.end() );

                _listPendingDestroyObject.clear();
                _listPendingDestroyComponent.clear();
                _listProcessingDestroyObject.clear();
                _listProcessingDestroyComponent.clear();
                _beginPlayQueue.clear();

                _listGameObject.clear();
                _listPendingAdd.clear();
                _listStagedObject.clear();
                _mapNameToObject.clear();
                _mapNameSuffix.clear();
                _mapBaseNameToObject.clear();
                _objectIDTable.clear();
            }
            if ( listToDestroy.empty() )
                break;
            // 해체가 해체를 끝없이 낳는 콘텐츠 결함이다. 남은 것을 두고 풀을 비우면 소멸자 없이 메모리만 놓여 포인터가 매달리므로 멈춘다.
            if ( round >= kMaxClearRounds )
                FatalFormat::reportFatalError( "GameObjectRegistry::clear: teardown callbacks kept creating objects for %# rounds (%# left)", round, listToDestroy.size() );
            notifyStructureChanged(); // 아래에서 해체한다 — 포인터를 캐시한 쪽이 세대로 알아챈다

            for ( GameObject* pTarget : listToDestroy )
            {
                if ( pTarget != nullptr )
                    _poolGameObject.destroy( pTarget );
            }
            ++round;
        }

        {
            unique_lock<spin_lock> lock{ _mutex };
            _poolGameObject.clear();
            _componentPoolTable.clearPools();
        }
    }

    void GameObjectRegistry::stageGameObjects( span<const uint64> listObjectID )
    {
        unique_lock<spin_lock> lock{ _mutex };
        vector<GameObject*>    listMoved;
        moveListedLocked( listObjectID, _listPendingAdd, _listStagedObject, true, listMoved );
    }

    void GameObjectRegistry::releaseStagedGameObjects( span<const uint64> listObjectID, vector<GameObject*>& outListObject )
    {
        unique_lock<spin_lock> lock{ _mutex };
        moveListedLocked( listObjectID, _listStagedObject, _listPendingAdd, false, outListObject );
    }

    void GameObjectRegistry::moveListedLocked( span<const uint64> listObjectID, vector<GameObject*>& inoutListFrom, vector<GameObject*>& inoutListTo, const bool bStaged,
                                               vector<GameObject*>& outListMoved )
    {
        outListMoved.clear();
        // 셀 하나가 오브젝트 수천 개를 한 번에 숨기고 드러낸다 — id 마다 목록을 훑으면 (id 수 × 목록 길이)라 한 번 훑어 집합으로 거른다.
        unordered_set<GameObject*> uniqueListed;
        for ( const uint64 objectID : listObjectID )
        {
            GameObject* const pTarget = findRegisteredLocked( objectID );
            if ( pTarget != nullptr )
                uniqueListed.insert( pTarget );
        }
        unordered_set<GameObject*> uniqueFound;
        (void)VectorUtil::removeIf( inoutListFrom, [&uniqueListed, &uniqueFound]( GameObject* pTarget )
        {
            if ( ContainerUtil::contains( uniqueListed, pTarget ) == false )
                return false;
            uniqueFound.insert( pTarget );
            return true;
        } );
        // 옮긴 차례는 부르는 쪽 id 차례다(같은 id 가 두 번 와도 한 번만).
        for ( const uint64 objectID : listObjectID )
        {
            GameObject* const pTarget = findRegisteredLocked( objectID );
            if ( pTarget == nullptr || uniqueFound.erase( pTarget ) == 0 )
                continue;
            inoutListTo.push_back( pTarget );
            outListMoved.push_back( pTarget );
            for ( Component* pComp : pTarget->getComponents() )
            {
                if ( pComp != nullptr )
                    pComp->_bStaged = bStaged ? SW_TRUE : SW_FALSE;
            }
        }
    }

    void GameObjectRegistry::mergePendingAdds()
    {
        // 잠금 한 번에 옮긴다. 대기 목록을 지역 벡터로 옮기지 않는다(그러면 대기 목록이 매번 용량을 잃고 다음 스폰이 다시 할당한다).
        // 이름 맵과 id 테이블은 만들 때(`createGameObjectLocked`) 이미 넣었다. 여기서 다시 넣지 않는다.
        size_t firstNewIndex = 0;
        {
            unique_lock<spin_lock> lock{ _mutex };
            if ( _listPendingAdd.empty() )
                return;
            // 본 목록에 꼭 맞게 잡지 않는다 — 스폰이 있는 프레임마다 목록 전체를 옮기게 된다. push_back 의 두 배 늘리기에 맡긴다.
            firstNewIndex = _listGameObject.size();
            for ( GameObject* pTarget : _listPendingAdd )
            {
                if ( pTarget != nullptr )
                {
                    pTarget->_managerIndex = static_cast<uint32>( _listGameObject.size() );
                    _listGameObject.push_back( pTarget );
                }
            }
            _listPendingAdd.clear();
        }

        // 계층 활성은 잠금 밖에서 맞춘다(컴포넌트 콜백이 돈다). 본 목록을 바꾸는 것은 게임 스레드의 병합과 파괴뿐이라 인덱스로 읽어도 된다.
        for ( size_t objectIndex = firstNewIndex; objectIndex < _listGameObject.size(); ++objectIndex )
        {
            _listGameObject[objectIndex]->refreshActiveInHierarchy();
        }
        // 틱 항목은 addComponent 가 틱에 참여하는 컴포넌트를 붙일 때 이미 더티로 표시했다. 병합 자체는 멤버십을 바꾸지 않는다.
    }

    uint32 GameObjectRegistry::destroyComponentsOfModule( string_view moduleName, vector<uint64>& outListDestroyedID )
    {
        SW_ASSERT( _pStructuralChangeBuffer->isComponentDestroyDeferred() == false );
        // 지연 파괴 목록부터 비운다. 거기 남은 컴포넌트의 소멸자도 모듈 코드이기 때문이다.
        processDeferredDestruction( outListDestroyedID );
        {
            // 숨긴 오브젝트는 아래 순회가 보지 않는다 — 나눠 짓던 서브시스템이 `onModuleUnloading` 에서 버렸어야 한다.
            unique_lock<spin_lock> lock{ _mutex };
            SW_ASSERT( _listStagedObject.empty() );
        }

        const hashed_string     hashModule( moduleName.data(), static_cast<uint32>( moduleName.size() ) );
        vector<ComponentHandle> listToDestroy;
        vector<GameObject*>     listObject;
        getAllGameObjects( listObject );
        for ( const GameObject* pTarget : listObject )
        {
            pTarget->forEachComponent( [&]( Component* pComp )
            {
                const TypeInfo* pTypeInfo = pComp->getTypeInfo();
                if ( pTypeInfo != nullptr && pTypeInfo->_moduleName == hashModule )
                    listToDestroy.push_back( pComp->getHandle() );
            } );
        }
        // 핸들로 모으고 매번 다시 찾는다. 지우는 동안 모듈 콜백(onEndPlay, onUnregister, onDestroy)이 돌고, 그 콜백이 형제 컴포넌트를
        // 곧바로 지울 수 있다. 날 포인터로 순회하면 다음 차례가 풀에 반납된 위치(다른 컴포넌트가 다시 받았으면 엉뚱한 것)를
        // 지운다. 지연 파괴(`processDeferredDestruction`)가 핸들로 다시 찾는 것과 같은 이유다.
        uint32 count{ 0 };
        for ( const ComponentHandle handle : listToDestroy )
        {
            Component* pComp = resolveComponent( handle );
            if ( pComp == nullptr )
                continue;
            GameObject& owner = pComp->getOwner();
            if ( owner.removeComponent( pComp ) )
                ++count;
        }
        // removeComponent 는 막혀 있으면 미룬다. 위에서 단언했지만, 미뤄졌더라도 여기서 끝낸다.
        processDeferredDestruction( outListDestroyedID );

        if ( count > 0 )
            SW_LOG_INFO_ID( "GameObjectRegistry.DestroyedLiveComponentModule", "Destroyed %# live component(s) of module '%#' before unload.", count, moduleName );
        return count;
    }

    uint64 GameObjectRegistry::allocateID()
    {
        return _pIDSpace->allocateObjectID();
    }

    bool GameObjectRegistry::isNameTakenLocked( const hashed_string& name ) const
    {
        const auto it = _mapNameToObject.find( name );
        return it != _mapNameToObject.end() && it->second._pObject != nullptr && it->second._pObject->isPendingDestroy() == false;
    }

    void GameObjectRegistry::releaseNameSuffixLocked( const NameEntry& nameEntry )
    {
        if ( nameEntry._suffix == 0 )
            return;
        const auto stateIt = _mapNameSuffix.find( nameEntry._baseName );
        if ( stateIt != _mapNameSuffix.end() )
            stateIt->second._freeSuffix.push( nameEntry._suffix );
    }

    hashed_string GameObjectRegistry::makeUniqueNameLocked( const hashed_string& requested, NameEntry& outEntry )
    {
        if ( isNameTakenLocked( requested ) == false )
            return requested;

        // 번호를 붙여도 버퍼(128)에 들게 밑 이름을 자른다. 글자 한가운데서 자르면 깨진 UTF-8 이름이 intern 된다.
        string_view baseView = requested.view();
        if ( baseView.empty() )
            baseView = GameObject::kDefaultName;
        baseView = baseView.substr( 0, StringUtil::floorToUTF8Boundary( baseView, kMaxBaseNameBytes ) );

        // 이름마다 번호 상태를 기억한다(언리얼의 MakeUniqueObjectName 에 해당). 매번 _2 부터 다시 물으면 같은
        // 이름 N 개일 때 생성 하나가 N 번 조회다(8000 개에 2.6 초). 지운 오브젝트의 번호부터 재사용한다(`NameSuffixState`).
        // 번호의 상한을 두지 않는다. 남이 직접 받아 쓴 번호 이름은 살아 있는 오브젝트 수만큼이라 반복은 그 안에서 끝난다.
        StringBuilder<constant::buffer::kMax128> sb;
        const hashed_string                      baseKey( baseView.data(), static_cast<uint32>( baseView.size() ) );
        NameSuffixState&                         suffixState = _mapNameSuffix[baseKey];
        for ( ;; )
        {
            uint32 nameSuffix = 0;
            if ( suffixState._freeSuffix.tryPop( nameSuffix ) == false )
                nameSuffix = suffixState._nextSuffix++;
            sb.clear();
            sb.append( baseView ).append( '_' ).append( nameSuffix );
            // 풀이 차면 엔진의 모든 새 이름(에셋 경로 · 태그 · 프로퍼티)이 조용히 None 이 된다. 그 전에 오브젝트 이름 몫에서 멈춘다(언리얼 FNamePool 도 차면 멈춘다).
            // 풀 전체가 아니라 번호 이름이 새로 넣은 수만 본다. 다른 쪽이 채운 풀 때문에 스폰이 멈추지 않는다. 몫은 풀(프로세스)이 세어 엔진 · 매니저가 여럿이어도 하나다.
            const bool bNewName = hashed_string::findInterned( sb.view() ).empty();
            if ( bNewName && HashedStringPool::tryClaimNumberedName() == false )
                SW_LOW_LEVEL_FATAL( "GameObjectRegistry: numbered object names used up their share of the global name pool - give spawned objects reused names" ); // 레지스트리 잠금 안이라 로거를 거치지 않는다(잠금은 잎이다)
            const hashed_string candidate( sb.c_str(), sb.size() );
            if ( isNameTakenLocked( candidate ) == false )
            {
                // 같은 이름으로 여럿 만드는 것은 정상 사용(총알, 스폰)이라 조용히 번호를 붙인다(언리얼 MakeUniqueObjectName 도 조용하다).
                outEntry._baseName = baseKey;
                outEntry._suffix   = nameSuffix;
                return candidate;
            }
            // 그 번호의 이름을 다른 오브젝트가 직접 받아 쓰고 있다(누가 `Bullet_7` 로 만들었다). 번호를 버린다. 그 오브젝트는
            // 번호를 붙여 만든 이름이 아니라 사라져도 번호로 돌아오지 않는다.
        }
    }

    ComponentPoolEntry* GameObjectRegistry::getOrCreateComponentPoolEntry( const TypeInfo* pTypeInfo, size_t typeSize, size_t alignment )
    {
        SW_ASSERT( ScopedIteration::isIterating() == false );
        unique_lock<spin_lock> lock{ _mutex };
        return _componentPoolTable.getOrCreate( pTypeInfo, typeSize, alignment );
    }

#if defined( SW_DO_CHECKS )
    void GameObjectRegistry::appendPoolUsage( vector<ObjectPoolUsage>& outListUsage ) const
    {
        const shared_lock<spin_lock> lock{ _mutex };
        const PoolAllocator::Usage   usage = _poolGameObject.getUsage();
        outListUsage.push_back( ObjectPoolUsage{ "GameObject", usage._usedBlockCount, usage._capacityBlockCount, uint64{ usage._capacityBlockCount } * usage._blockSize, 0 } );
        _componentPoolTable.appendPoolUsage( outListUsage );
    }

    void ComponentPoolTable::appendPoolUsage( vector<ObjectPoolUsage>& outListUsage ) const
    {
        for ( const auto& [name, pEntry] : _mapEntry )
        {
            const PoolAllocator::Usage usage = pEntry->_pool.getUsage();
            outListUsage.push_back( ObjectPoolUsage{ name.c_str(), usage._usedBlockCount, usage._capacityBlockCount, uint64{ usage._capacityBlockCount } * usage._blockSize, 0 } );
        }
    }
#endif

    void GameObjectRegistry::registerTypedComponent( Component* pComp )
    {
        if ( pComp->_pPoolEntry == nullptr )
        {
            // 항목이 없는 것은 타입 정보가 없어 힙에서 잡은 컴포넌트뿐이다. 타입이 있는데 항목이 없으면 순회에서 빠지므로 알린다.
            SW_ASSERT( pComp->_pTypeInfo == nullptr );
            return;
        }
        SW_ASSERT( ScopedIteration::isIterating() == false );
        unique_lock<spin_lock> lock{ _mutex };
        _componentPoolTable.addToBucket( pComp );
    }

    ComponentPoolEntry* ComponentPoolTable::getOrCreate( const TypeInfo* pTypeInfo, size_t typeSize, size_t alignment )
    {
        if ( pTypeInfo == nullptr || pTypeInfo->_fullyQualifiedName.empty() )
            return nullptr;
        auto iter = _mapEntry.find( pTypeInfo->_fullyQualifiedName );
        if ( iter != _mapEntry.end() )
            return iter->second.get();

        unique_ptr<ComponentPoolEntry> pNewEntry  = make_unique<ComponentPoolEntry>( typeSize, alignment );
        ComponentPoolEntry*            pRaw       = pNewEntry.get();
        _mapEntry[pTypeInfo->_fullyQualifiedName] = std::move( pNewEntry );
        _listEntry.push_back( pRaw );
        return pRaw;
    }

    void ComponentPoolTable::addToBucket( Component* pComp )
    {
        ComponentPoolEntry* pEntry = pComp->_pPoolEntry;
        SW_ASSERT( pEntry != nullptr && pComp->_poolEntrySlot == Component::kNotInPoolEntry );
        if ( pEntry->_listComponent.empty() )
            pEntry->_pType = pComp->_pTypeInfo;
        pComp->_poolEntrySlot = static_cast<uint32>( pEntry->_listComponent.size() );
        pEntry->_listComponent.push_back( pComp );
    }

    void ComponentPoolTable::removeFromBucket( Component* pComp )
    {
        ComponentPoolEntry* pEntry     = pComp->_pPoolEntry;
        vector<Component*>& listBucket = pEntry->_listComponent;
        const uint32        slot       = pComp->_poolEntrySlot;
        SW_ASSERT( slot < listBucket.size() && listBucket[slot] == pComp );
        Component* pBack      = listBucket.back();
        listBucket[slot]      = pBack;
        pBack->_poolEntrySlot = slot;
        pComp->_poolEntrySlot = Component::kNotInPoolEntry;
        listBucket.pop_back();
        // 비면 타입 포인터를 놓는다(묘비). 모듈 언로드 뒤에 남은 버킷이 해제된 `TypeInfo` 를 가리키지 않는다.
        if ( listBucket.empty() )
            pEntry->_pType = nullptr;
    }

    void ComponentPoolTable::clearPools()
    {
        for ( ComponentPoolEntry* pEntry : _listEntry )
        {
            // 오브젝트 소멸이 컴포넌트마다 `destroyComponentInstance` 를 지나 버킷을 비웠어야 한다. 남았으면 풀을 비우는 순간 매달린 포인터가 된다.
            SW_ASSERT( pEntry->_listComponent.empty() && pEntry->_pType == nullptr );
            pEntry->_pool.clear();
        }
    }
} // namespace sw
