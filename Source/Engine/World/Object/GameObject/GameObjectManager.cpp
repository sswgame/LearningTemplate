/**
 * @file GameObjectManager.cpp
 * @brief GameObjectManager 의 소유 · 비우기, 이름으로 컴포넌트 만들기, 프레임 경로(tick 의 단계 · 물리 · 트랜스폼 전달)입니다. 오브젝트 저장소의 상태는 `GameObjectManager::State` 가 들고, 디스패치는 `SceneTickScheduler` 입니다.
 */
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObjectManager.inl"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ScopedRollback.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Memory/PoolAllocator.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/DevCallTable.h"
#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/SceneIterationKey.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Rendering/Graphics/DebugDraw/IDebugDrawQueue.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/IDestroyHandler.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneLinkTransform.h"
#include "Engine/World/Object/Component/SceneMoveQueue.h"
#include "Engine/World/Object/Component/SceneTransformHierarchy.h"
#include "Engine/World/Object/GameObject/ComponentPoolTable.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectNameTable.h"
#include "Engine/World/Object/GameObject/IObjectPoolListener.h"
#include "Engine/World/Object/GameObject/ObjectIDAllocatorSubsystem.h"
#include "Engine/World/Object/GameObject/ObjectIDTable.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Object/GameObject/SceneViewSet.h"
#include "Engine/World/Object/GameObject/Serialization/IStateRestoreValidator.h"
#include "Engine/World/Object/GameObject/SpawnedChildRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemList.h"
#include "Engine/World/Object/GameObject/Subsystem/SubsystemSimulationChunks.h"
#include "Engine/World/Object/GameObject/Tick/ISceneFrameSystem.h"
#include "Engine/World/Object/GameObject/Tick/SceneFrameSystemList.h"
#include "Engine/World/Object/GameObject/Tick/SceneTickScheduler.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/GameObject/Tick/TickRegistry.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        constexpr bool intersects( const SceneFrameAccess::DataTypeSet& left, const SceneFrameAccess::DataTypeSet& right )
        {
            return left.intersect( right ).isEmpty() == false;
        }

        /** @brief 같은 프레임을 다시 도는 걸음에서 입력의 눌림 · 뗌을 가립니다. 나갈 때 되돌립니다. */
        class ScopedRepeatedStepInput
        {
        public:
            ScopedRepeatedStepInput()
                : _pInput{ nullptr }
            {
            }
            ~ScopedRepeatedStepInput()
            {
                if ( _pInput != nullptr )
                    _pInput->restoreFrameEdges();
            }
            ScopedRepeatedStepInput( const ScopedRepeatedStepInput& )            = delete;
            ScopedRepeatedStepInput& operator=( const ScopedRepeatedStepInput& ) = delete;

            void hideFrameEdges()
            {
                if ( _pInput != nullptr )
                    return;
                _pInput = engine::EngineScopeUtil::findSubsystem<InputSubsystem>();
                if ( _pInput != nullptr )
                    _pInput->hideFrameEdges();
            }

        private:
            InputSubsystem* _pInput;
        };

        struct GameObjectManagerInternal
        {
            /**
             * @brief 이름으로 컴포넌트를 만들 타입을 리플렉션 표에서 찾습니다. 없으면 nullptr 입니다.
             * @details 짧은 이름 · 정규 이름 · 옛 이름(`REFLECT( Alias = Old )`)을 `findType` 이 모두 받는다. 못 찾으면 `이름#번호` 꼬리(같은 타입 둘째 컴포넌트의
             *          저장 이름)를 떼고 한 번 더 찾는다.
             */
            static const TypeInfo* findComponentType( const hashed_string& typeName )
            {
                const TypeRegistry& registry = engine::EngineScopeUtil::getSubsystem<TypeRegistry>();
                const TypeInfo*     pType    = registry.findType( typeName );
                if ( pType != nullptr )
                    return pType;

                const string_view rawName   = typeName.view();
                const size_t      hashIndex = rawName.rfind( '#' );
                if ( hashIndex == string_view::npos || hashIndex == 0 )
                    return nullptr;
                return registry.findType( hashed_string( rawName.substr( 0, hashIndex ) ) );
            }

            /**
             * @brief 스레드마다 둔 이름 → 타입 조회 캐시입니다. 타입 표의 캐시일 뿐 레지스트리가 아닙니다 — 표의 세대가 바뀌면 통째로 버립니다.
             * @details 씬 · 프리팹 로드는 컴포넌트마다 이름으로 찾는다. 표 조회는 공유 잠금 + 해시 두 번(짧은 이름 → 정규 이름 → 줄)이라
             *          컴포넌트 하나에 10 ns 남짓을 더했다(Release 측정). `TypeInfo` 는 레지스트리가 사는 동안
             *          지워지지 않고 해제 · 재등록은 세대를 올리므로 포인터를 들고 있어도 된다. 생성 함수(`_addComponent`)는 부를 때마다 다시 읽는다.
             */
            struct ComponentTypeCache
            {
                static constexpr uint32 kSlotCount = 64;
                struct Slot
                {
                    uint32          _nameIndex; ///< `hashed_string::getIndex()`(대소문자 무시 비교 키)
                    const TypeInfo* _pType;     ///< 비었으면 nullptr
                };
                uint32 _generation; ///< 채울 때의 `TypeRegistry::getGeneration`
                Slot   _arrSlot[kSlotCount];
            };
            inline static thread_local ComponentTypeCache t_typeCache{};

            /** @brief `findComponentType` 의 캐시 앞단입니다. 못 찾은 이름은 적지 않습니다(다음 등록이 세대를 올리기 전이라도 매번 다시 찾는다). */
            static const TypeInfo* findComponentTypeCached( const hashed_string& typeName )
            {
                ComponentTypeCache& cache      = t_typeCache;
                const uint32        generation = engine::EngineScopeUtil::getSubsystem<TypeRegistry>().getGeneration();
                if ( cache._generation != generation )
                {
                    for ( ComponentTypeCache::Slot& slot : cache._arrSlot )
                    {
                        slot = ComponentTypeCache::Slot{ 0, nullptr };
                    }
                    cache._generation = generation;
                }
                const uint32              nameIndex = typeName.getIndex();
                ComponentTypeCache::Slot& slot      = cache._arrSlot[nameIndex % ComponentTypeCache::kSlotCount];
                if ( slot._pType != nullptr && slot._nameIndex == nameIndex )
                    return slot._pType;
                const TypeInfo* pType = findComponentType( typeName );
                if ( pType != nullptr )
                    slot = ComponentTypeCache::Slot{ nameIndex, pType };
                return pType;
            }
        };

        /**
         * @class ScopedIteration
         * @brief 순회(`visitGameObjects` · `visitComponentsOfType`)가 공유 잠금을 쥔 동안을 표시합니다(스레드별 범위 사슬). 그 안에서 구조를 바꾸는 호출은 Debug 에서 단언합니다.
         * @details 오브젝트 잠금(`State::_mutex`)은 재진입하지 않는다. 순회 콜백이 오브젝트를 만들거나(배타 잠금) 컴포넌트를 붙이면(풀 맵의 배타 잠금) 같은
         *          스레드가 자기 공유 잠금을 기다리며 멈춘다. 예를 들어 beginPlay → onBeginPlay → addTag → addComponent 경로에서 에디터 Play 가 멈춘다.
         *          멈추는 대신 단언으로 알린다. 범위 사슬은 이 TU 의 변수 하나라서 모듈이 순회를 인스턴스화해도 같은 변수를 본다(헤더의 `inline thread_local` 이면 모듈마다 따로 생긴다).
         *          범위가 쥔 잠금을 들고 있어서, 콜백 안의 찾기(`findGameObjectByName`, 넘침 맵을 보는 `findGameObjectByID`)는 이미 쥔 공유 잠금을 다시 잡지 않는다.
         */
        class ScopedIteration
        {
        public:
            explicit ScopedIteration( const spin_lock& mutex )
                : _pMutex{ &mutex }
                , _pOuter{ _t_pInnerScope }
            {
                _t_pInnerScope = this;
            }

            ~ScopedIteration()
            {
                SW_ASSERT( _t_pInnerScope == this ); // 범위는 스택이다
                _t_pInnerScope = _pOuter;
            }

            ScopedIteration( const ScopedIteration& )            = delete;
            ScopedIteration& operator=( const ScopedIteration& ) = delete;

            /** @brief 지금 스레드가 순회 콜백 안에 있으면 true 입니다. */
            static bool isIterating() { return _t_pInnerScope != nullptr; }
            /** @brief 지금 스레드가 @p mutex 가 지키는 저장소를 도는 중이라 그 공유 잠금을 이미 쥐었으면 true 입니다. */
            static bool isIterating( const spin_lock& mutex )
            {
                for ( const ScopedIteration* pScope = _t_pInnerScope; pScope != nullptr; pScope = pScope->_pOuter )
                {
                    if ( pScope->_pMutex == &mutex )
                        return true;
                }
                return false;
            }

        private:
            const spin_lock*       _pMutex;
            const ScopedIteration* _pOuter; ///< 이 스레드에서 바깥에 열린 범위(다른 매니저를 도는 콜백 안에서 또 돌 때)

            inline static thread_local const ScopedIteration* _t_pInnerScope = nullptr; ///< 이 스레드에서 가장 안쪽에 열린 범위
        };

        /**
         * @class ObjectReadLock
         * @brief 오브젝트 잠금을 공유로 잡되, 이 스레드가 그 저장소를 도는 콜백 안이면(`ScopedIteration::isIterating`) 이미 쥔 잠금을 씁니다.
         * @details 같은 스레드가 공유 잠금을 다시 잡으면 그 사이에 기다리기 시작한 배타 잠금 뒤에 줄을 서서 자기 잠금을 기다린다(`spin_lock` 은 쓰기 우선).
         *          `sw::spin_lock` 은 검사 빌드에서 그 재진입을 멈추게 한다. 어느 쪽이든 범위 동안 이 스레드가 공유 잠금을 쥐므로 분석에는 잡은 것으로 알린다
         *          (몸체는 쥠 여부가 값이라 `unique_lock` 처럼 분석에서 뺀다).
         */
        class SW_SCOPED_CAPABILITY ObjectReadLock
        {
        public:
            explicit ObjectReadLock( spin_lock& mutex ) SW_ACQUIRE_SHARED_LOCK( mutex ) SW_NO_THREAD_SAFETY_ANALYSIS
                : _pLock{ ScopedIteration::isIterating( mutex ) ? nullptr : &mutex }
            {
                if ( _pLock != nullptr )
                    _pLock->lock_shared();
            }

            ~ObjectReadLock() SW_RELEASE_LOCK() SW_NO_THREAD_SAFETY_ANALYSIS
            {
                if ( _pLock != nullptr )
                    _pLock->unlock_shared();
            }

            ObjectReadLock( const ObjectReadLock& )            = delete;
            ObjectReadLock& operator=( const ObjectReadLock& ) = delete;

        private:
            spin_lock* _pLock;
        };
    } // namespace

    bool SceneFrameAccess::hasConflictWith( const SceneFrameAccess& later ) const
    {
        // 쓰기 · 쓰기, 쓰기 · 읽기(이번 프레임 · 지난 프레임 모두), 읽기 · 쓰기가 겹침이다. 읽기 · 읽기는 겹치지 않는다.
        const bool bWriteConflict = intersects( _writes, later._writes ) || intersects( _writes, later._reads ) || intersects( _writes, later._readsPrevious );
        if ( bWriteConflict )
            return true;
        return intersects( _reads, later._writes ) || intersects( _readsPrevious, later._writes );
    }

    void SceneJobContext::deferPostTick( Callback func )
    {
        // 늘 큐로 간다 — 병렬 시스템은 워커에서 돌 수 있어, 얼지 않았다고 바로 실행하면(`executeOrDeferPostTick`) 워커가 씬을 바꾼다.
        _pCommandBuffer->deferPostTick( std::move( func ) );
    }

    TickContext::TickContext( GameObject& self, GameSeconds deltaTime )
        : SceneJobContext{ *self.getMutableManager( GameObject::UncheckedManagerKey{} ), self.getMutableManager( GameObject::UncheckedManagerKey{} )->_structuralChangeBuffer, deltaTime } // 디스패치 안이라 틱 단언을 지나지 않는다
        , _pSelf{ &self }
        , _pSceneManager{ self.getMutableManager( GameObject::UncheckedManagerKey{} ) }
        , _intervalCount{ 1 }
    {
    }

    TickContext::TickContext( GameObject& self, const TickSchedule& turn )
        : TickContext{ self, turn._deltaTime }
    {
        _intervalCount = turn._intervalCount;
    }

    void TickContext::deferPostTickOnScene( Delegate<void( GameObjectManager& )> func )
    {
        _pSceneManager->_structuralChangeBuffer.deferPostTick( *_pSceneManager, std::move( func ) );
    }

    void ISceneParallelFrameSystem::runMain( GameObjectManager& manager, GameSeconds deltaTime )
    {
        SceneJobContext context{ manager, manager._structuralChangeBuffer, deltaTime };
        runOnAnyThread( context );
    }

    /** @brief 미룬 컴포넌트 등록 · 로드 뒤 처리의 줄입니다(붙은 순서). 핸들만 든다(등록 줄의 컴포넌트 id 0 은 오브젝트 자신의 태그다) — 훅을 부르는 것은 매니저다(`GameObjectManager::processQueuedRegistration`). */
    class DeferredRegistrationQueue
    {
    public:
        /** @brief 한 번에 부를 묶음과, 나눠 부를 때 어디까지 불렀는지입니다. */
        struct Batch
        {
            vector<ComponentHandle> _listRegister{};
            vector<ComponentHandle> _listPostLoad{};
            size_t                  _registerCursor{ 0 };
            size_t                  _postLoadCursor{ 0 };

            /** @brief 부를 등록이 남았으면 true 입니다. 등록을 모두 끝낸 뒤 로드 뒤 처리를 부른다 — `onPostLoad` 가 같은 배치의 다른 컴포넌트가 등록된 뒤를 본다. */
            bool hasRegister() const { return _registerCursor < _listRegister.size(); }
            bool isEmpty() const { return hasRegister() == false && _postLoadCursor == _listPostLoad.size(); }
            /** @brief 다음 것(등록이 먼저)을 꺼냅니다. 비었으면 부르지 않습니다. */
            ComponentHandle takeNext() { return hasRegister() ? _listRegister[_registerCursor++] : _listPostLoad[_postLoadCursor++]; }
        };

        DeferredRegistrationQueue();

        void begin() { ++_depth; }
        /** @brief `begin` 의 짝입니다. 바깥 짝이면 true 입니다. */
        [[nodiscard]] bool end();
        /** @brief 미루는 중첩 깊이입니다. 0 이 아니면 줄에 세운다. */
        uint32 getDepth() const { return _depth; }
        void   pushRegister( ComponentHandle handle ) { _listRegister.push_back( handle ); }
        void   pushPostLoad( ComponentHandle handle ) { _listPostLoad.push_back( handle ); }
        void   swap( vector<ComponentHandle>& inoutListRegister, vector<ComponentHandle>& inoutListPostLoad );
        void   append( const vector<ComponentHandle>& listRegister, const vector<ComponentHandle>& listPostLoad );
        /** @brief 나누다 만 묶음에 줄에 선 것을 이어 꺼냅니다. */
        Batch takeBatch();
        /** @brief 한도에 닿아 남은 묶음을 돌려놓습니다. 다음 `takeBatch` 가 이어 준다. */
        void returnBatch( Batch&& batch ) { _pollBatch = std::move( batch ); }
        /** @brief 다 부른 묶음의 용량을 다음 `takeBatch` 에 물려줍니다 — 스폰마다 목록을 새로 잡지 않는다. 부르는 사이 나누다 만 묶음이 생겼으면 버립니다. */
        void recycleBatch( Batch&& batch );

    private:
        uint32                  _depth;
        vector<ComponentHandle> _listRegister;
        vector<ComponentHandle> _listPostLoad;
        Batch                   _pollBatch; ///< 나눠 부르는 중인 묶음. 비어 있으면 나누는 중이 아니다(다 부른 묶음의 용량만 든다)
    };

    /**
     * @class ComponentBeginPlayQueue
     * @brief "플레이 중" 표시와, 플레이 중에 붙어 onBeginPlay 를 기다리는 컴포넌트 대기열입니다. 훅을 부르는 것은 매니저다(`State::startPendingComponents`).
     * @details 비동기 씬 로드는 워커에서 컴포넌트를 붙이므로 대기열은 자기 잠금으로 지킨다. 핸들로 보관해 기다리는 사이에 해체돼도 안전하다.
     *          이 잠금을 쥔 채 바깥 코드를 부르지 않으므로 늘 가장 안쪽 잠금이다(오브젝트 잠금을 쥔 채 `clear` 를 불러도 순서가 뒤집히지 않는다).
     */
    class ComponentBeginPlayQueue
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
        /** @brief 대기열을 빈 목록 @p inoutListTaken 과 맞바꿔 꺼냅니다(할당 재사용). 기다리는 것이 없으면 false 입니다. */
        [[nodiscard]] bool takePending( vector<ComponentHandle>& inoutListTaken );
        /** @brief 아직 시작하지 않는 것을 대기열 뒤에 돌려놓습니다. */
        void returnPending( const vector<ComponentHandle>& listHandle );

    private:
        atomic<bool>                         _bHasBegunPlay{ false };
        mutex                                _mutex;
        vector<ComponentHandle> _listPending SW_GUARDED_BY( _mutex );
    };

    /**
     * @brief 매니저가 드는 씬 부품입니다(`GameObjectManager::_pState`). 선언 순서가 생성 순서다 — 틱 스케줄러가 계층 · 프리미티브 레지스트리를,
     *        저장소가 틱 스케줄러를 참조하므로 그 뒤에 선다. 소멸은 역순이라 씬 범위(서비스)가 저장소보다 먼저 사라진다.
     * @details 오브젝트 저장소(풀 · 목록 · 이름 표 · id 표 · 지연 파괴 목록)는 언리얼의 `ULevel::Actors` 와 `FUObjectArray`, 유니티 DOTS 의 `EntityManager` 에 해당한다.
     *          `_mutex` 하나가 지키고, 잠금 순서는 `_mutex` → `ComponentBeginPlayQueue` 의 잠금 · `TickRegistry` 의 잠금(둘 다 가장 안쪽)이다.
     *          매니저 함수 하나만 쓰는 일은 그 함수에 있고, 여기 함수는 여럿이 쓰는 것뿐이다.
     */
    struct GameObjectManager::State
    {
        /** @brief 구조 세대의 시작 값에서 오브젝트 id 를 올려 둘 비트 수입니다(`getStructureGeneration`). */
        static constexpr uint32 kStructureGenerationShift = 24;

        GameObjectManager&      _manager;     ///< 이 부품의 주인. 만든 오브젝트의 소유 매니저다
        SceneTimeClocks         _timeClocks;  ///< 씬의 시계 트리(`getTimeClocks`). 컴포넌트가 정지 구독을 쥐므로 맨 앞에 둔다(가장 늦게 사라진다)
        WorldOrigin             _worldOrigin; ///< 오브젝트 자리가 기준한 월드 원점(`getWorldOrigin`)
        SceneTransformHierarchy _transformHierarchy;
        SceneMoveQueue          _moveQueue; ///< 구독자(씬 서브시스템)보다 먼저 서고 나중에 내려간다
        PrimitiveRegistry       _primitiveRegistry;
        CameraRegistry          _cameraRegistry;
        TagIndex                _tagIndex;
        SceneTickScheduler      _tickScheduler;
        /** @brief 타입별 컴포넌트 레지스트리입니다(빛 포함). */
        ComponentRegistry _componentRegistry;

        mutable spin_lock _mutex; ///< 오브젝트 저장소의 잠금. 잎이라 쥔 채 로그를 쓰지 않는다

        TypedPoolAllocator<GameObject>         _poolGameObject;
        ComponentPoolTable _componentPoolTable SW_GUARDED_BY( _mutex );
        GameObjectNameTable _nameTable         SW_GUARDED_BY( _mutex );
        ObjectIDTable                          _objectIDTable; ///< id → 오브젝트(삭제 대기 포함). 고치기는 `_mutex` 배타 잠금 아래, 칸 찾기는 잠금 없이

        vector<GameObject*>                                  _listGameObject;
        vector<GameObject*>                                  _listPendingAdd;
        vector<GameObject*>                                  _listStagedObject; ///< 나눠 짓는 셀의 아직 드러나지 않은 오브젝트(`stageGameObjects`). 병합하지 않는다
        vector<GameObject*> _listPendingDestroyObject        SW_GUARDED_BY( _mutex );
        vector<ComponentHandle> _listPendingDestroyComponent SW_GUARDED_BY( _mutex ); ///< 핸들로 보관한다(`destroyComponent` 설명 참고)
        vector<GameObject*>                                  _listProcessingDestroyObject;
        vector<ComponentHandle>                              _listProcessingDestroyComponent;

        vector<GameObject*>      _listPlayIteration;    ///< beginPlay 와 endPlay 가 잠금 없이 순회할 오브젝트 목록이다(할당 재사용)
        vector<GameObjectHandle> _listStartingObject;   ///< 나눠 시작하는(`beginPlay( budget )`) 오브젝트들. 비어 있지 않으면 시작이 남았다 — 프레임 사이에 파괴될 수 있어 핸들이다
        size_t                   _startingObjectCursor; ///< `_listStartingObject` 에서 다음에 시작할 자리
        vector<GameObjectHandle> _listEndingObject;     ///< 나눠 끝내는(`endPlay( budget )`) 오브젝트들. 비어 있지 않으면 끝내기가 남았다
        size_t                   _endingObjectCursor;   ///< `_listEndingObject` 에서 다음에 끝낼 자리
        vector<GameObject*>      _listClearingObject;   ///< 나눠 비우는(`clear( key, budget )`) 이번 바퀴의 오브젝트들. 목록 · id 표에서는 이미 빠졌다
        size_t                   _clearingObjectCursor; ///< `_listClearingObject` 에서 다음에 해체할 자리
        uint32                   _clearRound;           ///< 이번 비우기가 거둔 횟수(`kMaxClearRounds`)
        ComponentBeginPlayQueue  _beginPlayQueue;
        vector<ComponentHandle>  _listProcessingBeginPlay;   ///< `startPendingComponents` 가 도는 목록이다(게임 스레드만, 할당 재사용). 비어 있지 않으면 예산이 닳아 남았다
        size_t                   _processingBeginPlayCursor; ///< `_listProcessingBeginPlay` 에서 다음에 시작할 자리
        vector<ComponentHandle>  _listContinuingStart;       ///< 시작했고 남은 조각(`Component::continueBeginPlay`)을 틱마다 잇는 컴포넌트들이다(시작한 순서)
        const FrameTimeBudget*   _pPieceBudget;              ///< 도는 월드의 시작이면 조각만 재는 예산이다. 닳으면 남은 조각을 `_listContinuingStart` 로 넘기고 다음 컴포넌트를 시작한다
        /** @brief 시작 구간 `GT.Scene.start.<타입>` 의 번호표입니다(타입 이름 → 구간). 예산은 컴포넌트 사이에서만 끊으므로, 프레임을 넘긴 하나가 어느 타입인지 이 구간이 가른다. */
        unordered_map<hashed_string, ProfileScopeID> _startScopeTable;
        /** @brief 이번 시작 단계(`dispatchPendingBeginPlay`)의 머리에서 입힌 파생 몸 상태입니다. 시작이 다 끝난 뒤 바뀐 칸을 다시 입히고 비웁니다. */
        vector<SpawnedChildRegistry::MatchedState> _listStartingState;
        /**
         * @brief 구조 세대입니다(`getStructureGeneration`). 읽기는 잠금이 없습니다.
         * @details 시작 값은 매니저마다 한 번 받는 오브젝트 id 를 위 비트(`kStructureGenerationShift`)에 둔 값이다. id 는 번호 공간(`ObjectIDAllocatorSubsystem` — 엔진 범위)에서 한 번만 나오므로
         *          같은 엔진의 매니저끼리 세대가 겹치지 않는다(카운터를 새로 두지 않는다). 한 매니저가 2^24 번 넘게 올려야 다른 매니저의 범위에 닿고,
         *          그래도 캐시가 틀리려면 그 매니저가 같은 주소에 있어야 한다.
         */
        atomic<uint64>            _structureGeneration;
        uint8                     _bProcessingDestruction : 1; ///< 지연 파괴를 처리하는 중이다. 소멸자에서 다시 들어오면 단언한다
        uint8                     _bClearing              : 1; ///< 나눠 비우는 중이다. 다음 `clear` 가 거기서 잇는다
        SceneSubsystemList        _sceneSubsystems;            ///< 기능 서비스. 저장소보다 먼저 내려간다
        SceneViewSet              _views;                      ///< 화면 뷰 · 시점(`getViews`)
        DeferredRegistrationQueue _deferredRegistrations;      ///< 미룬 등록 · 로드 뒤 처리(`beginDeferredRegistration`)
        /** @brief 파생 장부(누가 · 어떤 열쇠로 세웠나)와 읽고 아직 입히지 않은 파생 몸 상태입니다. */
        SpawnedChildRegistry _derivedSpawns;
        /** @brief `FrameSystems` 단계가 붙인 순서대로 부르는 시스템입니다. 마지막 칸이라 오브젝트 저장소보다 먼저 내려간다(시스템이 컴포넌트를 가리킬 수 있다). */
        SceneFrameSystemList _frameSystems;
        /** @brief 지연 파괴가 놓은 오브젝트 id 입니다(`processDeferredDestruction` 이 알린 뒤 비운다 — 용량은 남겨 프레임마다 할당하지 않는다). */
        vector<uint64> _listDestroyedObjectID;
        /** @brief 남긴 컴포넌트 참조의 키 해시 → 키 글입니다(`rememberComponentKey`). */
        unordered_map<uint64, string> _mapComponentKey;
        Delegate<void( GameObject* )> _onPersistentStarted; ///< `setPersistentStartHandler`

        State( GameObjectManager& manager, const SceneEngineSubsystems& services )
            : _manager{ manager }
            , _timeClocks{}
            , _worldOrigin{}
            , _transformHierarchy{}
            , _moveQueue{}
            , _primitiveRegistry{}
            , _cameraRegistry{ _componentRegistry } // 참조만 쥔다 — 타입별 레지스트리는 바로 아래 칸에서 선다
            , _tagIndex{}
            , _tickScheduler{ manager, _transformHierarchy, _primitiveRegistry, manager._structuralChangeBuffer }
            , _componentRegistry{}
            , _mutex{}
            , _poolGameObject{ ComponentPoolEntry::kMemoryTag, 256 }
            , _componentPoolTable{}
            , _nameTable{}
            , _objectIDTable{}
            , _listGameObject{}
            , _listPendingAdd{}
            , _listStagedObject{}
            , _listPendingDestroyObject{}
            , _listPendingDestroyComponent{}
            , _listProcessingDestroyObject{}
            , _listProcessingDestroyComponent{}
            , _listPlayIteration{}
            , _listStartingObject{}
            , _startingObjectCursor{ 0 }
            , _listEndingObject{}
            , _endingObjectCursor{ 0 }
            , _listClearingObject{}
            , _clearingObjectCursor{ 0 }
            , _clearRound{ 0 }
            , _beginPlayQueue{}
            , _listProcessingBeginPlay{}
            , _processingBeginPlayCursor{ 0 }
            , _listContinuingStart{}
            , _pPieceBudget{ nullptr }
            , _startScopeTable{}
            , _listStartingState{}
            , _structureGeneration{ manager._pObjectIDAllocator->allocateObjectID() << kStructureGenerationShift }
            , _bProcessingDestruction{ SW_FALSE }
            , _bClearing{ SW_FALSE }
            , _sceneSubsystems{ services._pEngineSubsystems }
            , _views{ manager }
            , _deferredRegistrations{}
            , _derivedSpawns{ manager }
            , _frameSystems{}
            , _listDestroyedObjectID{}
            , _mapComponentKey{}
            , _onPersistentStarted{}
        {
        }

        /** @brief `_mutex` 를 쥔 채 @p objectID 로 오브젝트를 만들어 이름 표, id 표, 병합 대기 목록에 올립니다. */
        GameObject* createGameObjectLocked( const hashed_string& name, uint64 objectID ) SW_REQUIRES_LOCK( _mutex );
        /** @brief id 로 살아 있는 오브젝트를 찾습니다. 칸이 그 id 를 들고 있으면 잠금을 쓰지 않습니다. */
        GameObject* findObjectByID( uint64 objectID ) const;
        /** @brief 핸들이 가리키는 오브젝트를 찾습니다. 파괴됐거나 삭제 대기 중이거나 같은 id 의 다른 생이면 nullptr 입니다. */
        GameObject* findObjectByHandle( GameObjectHandle handle ) const;
        /** @brief 핸들이 가리키는 컴포넌트를 찾습니다. 삭제 대기 중이어도 돌려주므로 호출부가 `isPendingDestroy()` 를 봅니다. `resolveComponent` 와 달리 병렬 틱의 남 찾기를 단언하지 않는다. */
        Component* findComponent( ComponentHandle handle ) const;
        /**
         * @brief 잠금 안에서 @p listObjectID 의 오브젝트 중 @p inoutListFrom 에 있는 것을 @p inoutListTo 끝으로 옮기고 옮긴 것을 id 차례로 @p outListMoved 에 담습니다(비우고 채운다).
         *        옮긴 오브젝트의 컴포넌트는 대기 표시(`Component::_bStaged`)를 @p bStaged 로 둡니다.
         */
        void moveListedLocked( span<const uint64> listObjectID, vector<GameObject*>& inoutListFrom, vector<GameObject*>& inoutListTo, bool bStaged, vector<GameObject*>& outListMoved )
            SW_REQUIRES_LOCK( _mutex );
        /**
         * @brief @p comp 를 시작하고 나눠 하는 시작 일(`Component::continueBeginPlay`)을 잇습니다. 다 끝났으면 true, 그 전에 @p budget 이 닳았으면 false 입니다. 이미 시작한 것은 남은 일만 한다.
         * @details 도는 월드(`_pPieceBudget`)에서 조각 예산이 닳으면 남은 조각을 틱에 맡기고 true 입니다.
         */
        [[nodiscard]] bool startComponent( Component& comp, const FrameTimeBudget& budget );
        /** @brief @p object 의 컴포넌트를 차례로 시작합니다(`startComponent`). 다 끝났으면 true, 컴포넌트 사이에서 @p budget 이 닳았으면 false 입니다. 다시 부르면 시작하지 않은 것부터 잇고, 부를 때마다 하나는 시작한다. */
        [[nodiscard]] bool startObject( const GameObject& object, const FrameTimeBudget& budget );
        /**
         * @brief 시작 대기열의 컴포넌트를 핸들로 다시 찾아 onBeginPlay 를 부릅니다(게임 스레드, 틱 밖). 도는 동안 들어온 것은 다음 번에 부릅니다. 하나라도 시작했으면 true 입니다.
         * @details @p budget 이 닳으면 남은 것을 `_listProcessingBeginPlay` 에 두고 돌아온다. 다음 호출이 거기서 잇는다.
         */
        bool startPendingComponents( const FrameTimeBudget& budget );
        /** @brief 나눠 하던 시작(`beginPlay( budget )` · `dispatchPendingBeginPlay( budget, … )`)의 남은 목록을 버립니다. */
        void discardStarting()
        {
            _listStartingObject.clear();
            _startingObjectCursor = 0;
            _listProcessingBeginPlay.clear();
            _processingBeginPlayCursor = 0;
            _listStartingState.clear();
        }
        /** @brief 플레이를 끝내거나 월드를 비울 때 시작하던 것을 버립니다. 틱이 이을 조각도 버린다 — 시작을 마친 것(`discardStarting`)은 조각이 남는다. */
        void discardPlayStarts()
        {
            discardStarting();
            _listContinuingStart.clear();
        }
        /** @brief 오브젝트를 자손과 함께 삭제 대기로 표시하고 지연 삭제 목록에 넣습니다. 파괴를 맡는 컴포넌트에 묻지 않는다. nullptr 이면 할 일이 없습니다. */
        void queueDestruction( GameObject* pTarget );
        /** @brief 지연 삭제 목록의 오브젝트 · 컴포넌트를 실제로 해제하고, 놓은 오브젝트 가운데 이제 id 로 찾을 수 없는 것의 id 를 `_listDestroyedObjectID` 뒤에 붙입니다(같은 id 로 다시 만든 것은 빠진다). */
        void releaseQueuedObjects();
        /** @brief 저장소가 `_listDestroyedObjectID` 에 모은 놓은 오브젝트를 장부와 서비스에 알리고 목록을 비웁니다. 지연 파괴를 부르는 길마다 끝에 부른다. */
        void notifyObjectsDestroyed()
        {
            if ( _listDestroyedObjectID.empty() )
                return;
            // 놓은 뒤에 알린다(저장소 잠금 밖) — 받는 쪽은 id 로 찾으면 이미 없고, 제 잠금을 잡아도 된다(언리얼 `UWorld::AddOnActorDestroyedHandler` 자리).
            const span<const uint64> listDestroyed{ _listDestroyedObjectID.data(), _listDestroyedObjectID.size() };
            _derivedSpawns.removeObjects( listDestroyed );
            _sceneSubsystems.forEach( [&listDestroyed]( ISceneSubsystem& service )
            { service.onObjectsDestroyed( listDestroyed ); } );
            _listDestroyedObjectID.clear();
        }
    };

    GameObject* GameObjectManager::State::createGameObjectLocked( const hashed_string& name, uint64 objectID )
    {
        SW_ASSERT( objectID <= GameObjectHandle::kMaxObjectID );
        GameObject* const pTarget = _poolGameObject.create( name );
        pTarget->_objectID        = objectID;
        pTarget->_pOwnerManager   = &_manager;
        pTarget->_name            = _nameTable.add( name, pTarget );
        _objectIDTable.insert( objectID, pTarget );

        _listPendingAdd.push_back( pTarget );
        _manager.notifyStructureChanged();
        if ( _manager.isTransient() == false ) // 프리팹 원형 같은 씬 밖 매니저는 게임의 생성이 아니다
            SW_PROFILE_COUNT( ProfileKey::kObjectsSpawned.c_str(), 1 );
        return pTarget;
    }

    GameObject* GameObjectManager::State::findObjectByID( uint64 objectID ) const
    {
        // 빠른 경로: 잠금도 해시도 없다. 핸들 해석이 프레임당 오브젝트 수만큼 도는 곳이라
        // 공유 잠금 하나가 곧 밀리초가 된다(벤치 실측: 호출당 110ns → 프레임당 2.2ms).
        GameObject* pSlotObject = _objectIDTable.findInSlot( objectID );
        if ( pSlotObject != nullptr )
            return ( pSlotObject->isPendingDestroy() == false ) ? pSlotObject : nullptr;

        // 칸이 막혀 넘침 맵에 들어간 오브젝트가 있을 때만 잠근다(보통 없다). 없는 id 를 묻는 핸들(파괴된 대상)도 잠그지 않는다.
        if ( _objectIDTable.getOverflowCount() == 0 )
            return nullptr;
        const ObjectReadLock lock{ _mutex };
        GameObject* const    pTarget = _objectIDTable.find( objectID );
        return ( pTarget != nullptr && pTarget->isPendingDestroy() == false ) ? pTarget : nullptr;
    }

    GameObject* GameObjectManager::State::findObjectByHandle( GameObjectHandle handle ) const
    {
        GameObject* const pObject = findObjectByID( handle.objectID() );
        return pObject != nullptr && pObject->getHandle() == handle ? pObject : nullptr; // 다른 생을 가리키면 없는 대상이다
    }

    Component* GameObjectManager::State::findComponent( ComponentHandle handle ) const
    {
        if ( handle.isValid() == false )
            return nullptr;
        GameObject* pTarget = findObjectByID( handle.objectID() );
        if ( pTarget == nullptr )
            return nullptr;
        return pTarget->findComponentByID( handle.getComponentID(), true );
    }

    // NOLINTNEXTLINE(readability-make-member-function-const): 부르는 쪽이 이 상태의 목록을 인자로 넘기고 그 목록과 컴포넌트를 바꾼다
    void GameObjectManager::State::moveListedLocked( span<const uint64> listObjectID, vector<GameObject*>& inoutListFrom, vector<GameObject*>& inoutListTo, const bool bStaged,
                                                     vector<GameObject*>& outListMoved )
    {
        outListMoved.clear();
        // 셀 하나가 오브젝트 수천 개를 한 번에 숨기고 드러낸다 — id 마다 목록을 훑으면 (id 수 × 목록 길이)라 한 번 훑어 집합으로 거른다.
        unordered_set<GameObject*> uniqueListed;
        for ( const uint64 objectID : listObjectID )
        {
            GameObject* const pTarget = _objectIDTable.find( objectID );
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
            GameObject* const pTarget = _objectIDTable.find( objectID );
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

    bool GameObjectManager::State::startComponent( Component& comp, const FrameTimeBudget& budget )
    {
        const hashed_string typeName     = comp.getTypeName();
        const auto [scopeIter, bNewType] = _startScopeTable.try_emplace( typeName );
        if ( bNewType )
            scopeIter->second = FrameProfilerSubsystem::registerEngineNamedScope( "GT.Scene.start.", typeName.c_str(), nullptr );
        const ProfileScopeID     startScopeID = scopeIter->second; // 시작 콜백이 다시 들어와 표를 키울 수 있어 값으로 든다
        const ScopedFrameProfile startScope{ startScopeID };
        const ComponentHandle    handle = comp.getHandle();
        comp.dispatchBeginPlay();
        for ( ;; )
        {
            // 시작 콜백이 자기를 떼었을 수 있어 부를 때마다 다시 찾는다.
            Component* const pStarted = findComponent( handle );
            const bool       bRunning = pStarted != nullptr && pStarted->hasBegunPlay() && pStarted->isPendingDestroy() == false;
            if ( bRunning == false || pStarted->continueBeginPlay() )
                return true;
            if ( _pPieceBudget != nullptr && _pPieceBudget->isExhausted() )
            {
                _listContinuingStart.push_back( handle );
                return true;
            }
            if ( budget.isExhausted() )
                return false;
        }
    }

    bool GameObjectManager::State::startObject( const GameObject& object, const FrameTimeBudget& budget )
    {
        // 인덱스로 순회한다. onBeginPlay 가 컴포넌트를 붙이면 목록이 자라고, 인라인 슬롯 네 개를 넘으면 힙으로
        // 옮겨 가 범위 for 의 반복자가 해제된 메모리를 읽는다. 크기는 매번 다시 읽는다. 새로 붙은 것도 순회한다. 활성 여부와 무관하다(짝은 비트가 맞춘다).
        const ComponentList& listComponent = object.getComponents();
        bool                 bStartedOne   = false;
        // NOLINTNEXTLINE(modernize-loop-convert): 위 까닭으로 색인으로 돈다
        for ( size_t compIndex = 0; compIndex < listComponent.size(); ++compIndex )
        {
            Component* const pComp = listComponent[compIndex];
            if ( pComp == nullptr )
                continue;
            // 앞 호출이 시작한 것은 남은 조각만 묻고 지난다(`continueBeginPlay` 는 끝난 뒤에도 true 다). 새로 하나를 시작한 뒤부터 예산을 본다.
            const bool bNew     = pComp->hasBegunPlay() == false && pComp->isPendingDestroy() == false;
            const bool bCanStop = bNew && bStartedOne;
            if ( bCanStop && budget.isExhausted() )
                return false;
            if ( startComponent( *pComp, budget ) == false )
                return false;
            bStartedOne = bStartedOne || bNew;
        }
        return true;
    }

    bool GameObjectManager::State::startPendingComponents( const FrameTimeBudget& budget )
    {
        if ( _listProcessingBeginPlay.empty() && _beginPlayQueue.takePending( _listProcessingBeginPlay ) == false )
            return false;
        bool bDispatched = false;
        // 삭제 대기면 dispatchBeginPlay 가 거른다. 대기열에 선 뒤 분리되었거나 오브젝트째 지워졌으면 찾히지 않는다.
        vector<ComponentHandle> listStillStaged; // 나눠 짓는 셀의 컴포넌트는 다 지어 드러날 때까지 대기열에 남긴다
        bool                    bExhausted = false;
        while ( bExhausted == false && _processingBeginPlayCursor < _listProcessingBeginPlay.size() )
        {
            const ComponentHandle handle = _listProcessingBeginPlay[_processingBeginPlayCursor];
            Component*            pComp  = findComponent( handle );
            if ( pComp != nullptr && pComp->isStaged() )
            {
                listStillStaged.push_back( handle );
            }
            else if ( pComp != nullptr )
            {
                bDispatched = true;
                if ( startComponent( *pComp, budget ) == false )
                    break; // 이 컴포넌트의 남은 일부터 잇는다
                bExhausted = budget.isExhausted();
            }
            ++_processingBeginPlayCursor;
        }
        if ( _processingBeginPlayCursor >= _listProcessingBeginPlay.size() )
        {
            _listProcessingBeginPlay.clear();
            _processingBeginPlayCursor = 0;
        }
        if ( listStillStaged.empty() == false )
            _beginPlayQueue.returnPending( listStillStaged );
        return bDispatched;
    }

    void GameObjectManager::State::queueDestruction( GameObject* pTarget )
    {
        // 오브젝트 하나와 부품 몇 개를 지우는 보통의 파괴가 힙을 잡지 않는 수다.
        constexpr size_t kInlineDestroyCount = 16;
        if ( pTarget == nullptr )
            return;
        SW_ASSERT( ScopedIteration::isIterating() == false );

        // 표시를 먼저, 원자적으로 선점한다. 같은 오브젝트를 두 번 지우면(틱 뒤 작업 둘이 같은 적을 지우거나, 로드 워커가 겹치는 경우) 선점한 쪽만 진행해
        // 파괴 목록에 같은 포인터가 두 번 들어가지 않는다(`_poolGameObject.destroy` 가 같은 블록을 두 번 반납하지 않는다).
        // 병렬 틱은 여기로 오지 않는다(매니저가 `StructuralChangeBuffer::isInParallelTick` 이면 틱 뒤로 미룬다) — 표시가 서는 순서는 늘 정해져 있다.
        // 컴포넌트 표시는 선점 안에서 오브젝트 표시보다 먼저 한다(`GameObject::tryMarkPendingDestroy`) — 순회(`visitComponentsOfType`)가 컴포넌트 표시만 읽는다(헤더 설명).
        // 계층 활성은 다시 맞추지 않는다. 삭제 대기는 그 값의 입력이 아니다.
        // 자손은 명시적 스택으로 걷는다. 재귀면 깊이가 계층 깊이라 깊은 계층에서 스택이 넘친다.
        small_vector<GameObject*, kInlineDestroyCount> listMarked;
        small_vector<GameObject*, kInlineDestroyCount> listStack;
        vector<GameObject*>                            listChild;
        listStack.push_back( pTarget );
        while ( listStack.empty() == false )
        {
            GameObject* const pObject = listStack.back();
            listStack.pop_back();
            if ( pObject->tryMarkPendingDestroy() == false )
                continue;
            // 표시한 순간 순회에서 빠진다. 해체(지연 파괴 · `clear`)는 늘 세대가 오른 뒤라, 포인터를 캐시한 쪽은 쓰기 전에 세대만 보면 해체된 포인터를 읽지 않는다.
            _manager.notifyStructureChanged();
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
        if ( _manager.isTransient() == false )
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

    void GameObjectManager::State::releaseQueuedObjects()
    {
        // 처리 목록을 돌며 컴포넌트와 오브젝트 소멸자를 부른다. 그 안에서 다시 들어오면 순회 중인 목록을 맞바꿔 버린다.
        SW_ASSERT( _bProcessingDestruction == false );
        // 동결 구간 안이면 아래 `removeComponent` 가 다시 미루기만 해 아무것도 빠지지 않는다.
        SW_ASSERT( _manager._structuralChangeBuffer.isComponentDestroyDeferred() == false );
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
            Component* pComp = findComponent( handle );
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
                    _nameTable.remove( pTarget );
                    _objectIDTable.erase( pTarget->getObjectID(), pTarget );
                    _listDestroyedObjectID.push_back( pTarget->getObjectID() );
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
            _tickScheduler.getTickRegistry().unregisterObject( pTarget );
            _poolGameObject.destroy( pTarget );
        }
        _listProcessingDestroyObject.clear();
        _listProcessingDestroyComponent.clear();
        _bProcessingDestruction = SW_FALSE;
        // 해체 콜백(onDestroy)이 같은 id 로 다시 만든 오브젝트의 id 는 알리지 않는다. 받는 쪽이 산 오브젝트의 기록을 지우게 된다.
        // 해체가 끝난 뒤에 본다. 앞 호출(`destroyComponentsOfModule` 의 첫 거두기)이 덧붙인 id 도 함께 본다.
        (void)VectorUtil::removeIf( _listDestroyedObjectID, [this]( uint64 objectID )
        { return findObjectByID( objectID ) != nullptr; } );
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

    bool ComponentBeginPlayQueue::takePending( vector<ComponentHandle>& inoutListTaken )
    {
        scoped_lock<mutex> lock{ _mutex };
        if ( _listPending.empty() )
            return false;
        inoutListTaken.swap( _listPending );
        return true;
    }

    void ComponentBeginPlayQueue::returnPending( const vector<ComponentHandle>& listHandle )
    {
        scoped_lock<mutex> lock{ _mutex };
        _listPending.insert( _listPending.end(), listHandle.begin(), listHandle.end() );
    }

    DeferredRegistrationQueue::DeferredRegistrationQueue()
        : _depth{ 0 }
        , _listRegister{}
        , _listPostLoad{}
        , _pollBatch{}
    {
    }

    bool DeferredRegistrationQueue::end()
    {
        SW_ASSERT( _depth != 0 );
        return --_depth == 0;
    }

    void DeferredRegistrationQueue::swap( vector<ComponentHandle>& inoutListRegister, vector<ComponentHandle>& inoutListPostLoad )
    {
        SW_ASSERT( _depth != 0 );
        _listRegister.swap( inoutListRegister );
        _listPostLoad.swap( inoutListPostLoad );
    }

    void DeferredRegistrationQueue::append( const vector<ComponentHandle>& listRegister, const vector<ComponentHandle>& listPostLoad )
    {
        SW_ASSERT( _depth != 0 );
        _listRegister.insert( _listRegister.end(), listRegister.begin(), listRegister.end() );
        _listPostLoad.insert( _listPostLoad.end(), listPostLoad.begin(), listPostLoad.end() );
    }

    DeferredRegistrationQueue::Batch DeferredRegistrationQueue::takeBatch()
    {
        Batch batch = std::move( _pollBatch );
        _pollBatch  = Batch{};
        batch._listRegister.insert( batch._listRegister.end(), _listRegister.begin(), _listRegister.end() );
        batch._listPostLoad.insert( batch._listPostLoad.end(), _listPostLoad.begin(), _listPostLoad.end() );
        _listRegister.clear();
        _listPostLoad.clear();
        return batch;
    }

    void DeferredRegistrationQueue::recycleBatch( Batch&& batch )
    {
        if ( _pollBatch.isEmpty() == false )
            return;
        batch._listRegister.clear();
        batch._listPostLoad.clear();
        batch._registerCursor = 0;
        batch._postLoadCursor = 0;
        _pollBatch            = std::move( batch );
    }

    GameObjectManager::GameObjectManager()
        : GameObjectManager( SceneEngineSubsystems::makeFromBoundEngine() )
    {
    }

    GameObjectManager::GameObjectManager( TransientTag )
        : GameObjectManager( SceneEngineSubsystems::makeFromBoundEngine(), TransientTag{} )
    {
    }

    GameObjectManager::GameObjectManager( const SceneEngineSubsystems& services, TransientTag )
        : GameObjectManager( services )
    {
        _bTransient = SW_TRUE;
    }

    GameObjectManager::GameObjectManager( const SceneEngineSubsystems& services )
        : _pOwnedObjectIDAllocator{ services._pObjectIDAllocator == nullptr ? make_unique<ObjectIDAllocatorSubsystem>() : nullptr } // 엔진 범위가 없으면 이 매니저가 번호 공간의 주인이다
        , _pObjectIDAllocator{ services._pObjectIDAllocator != nullptr ? services._pObjectIDAllocator : _pOwnedObjectIDAllocator.get() }
        , _structuralChangeBuffer{}
        , _pState{ make_unique<State>( *this, services ) }
        , _services{ services }
        , _bPhysicsStepEnabled{ SW_TRUE }
        , _bTransient{ SW_FALSE }
        , _bBuiltOnWorker{ static_cast<uint8>( TaskSubsystem::isOnPoolWorkerThread() ? SW_TRUE : SW_FALSE ) }
        , _bContinueFrame{ SW_FALSE }
        , _frameNumber{ 0 }
        , _updateCount{ 0 }
        , _runningUpdateCount{ 0 }
    {
        // 기능 서비스는 기능 폴더가 정적 초기화에서 올린 줄로 만든다 — 코어는 그 타입을 모른다(`ISceneSubsystem.h`). 서비스가 생성자에서 이 매니저의 부품을 읽으므로 부품이 다 선 뒤다.
        _pState->_sceneSubsystems.create( *this );
    }

    SceneViewSet& GameObjectManager::getViews()
    {
        return _pState->_views;
    }

    const SceneViewSet& GameObjectManager::getViews() const
    {
        return _pState->_views;
    }

    GameObjectManager::~GameObjectManager()
    {
        clear( ObjectDestructionKey{} );
        SW_DEV_CALL( _objectPool, onManagerDestroyed( *this ) );
    }

    GameObject* GameObjectManager::createGameObject( const hashed_string& name )
    {
        State& state = *_pState;
        SW_ASSERT( ScopedIteration::isIterating() == false );
        const ScopedDeferredLog deferredLog;
        unique_lock<spin_lock>  lock{ state._mutex };
        return state.createGameObjectLocked( name, _pObjectIDAllocator->allocateObjectID() );
    }

    uint32 GameObjectManager::destroyComponentsOfModule( string_view moduleName, const ObjectDestructionKey& /*key*/ )
    {
        State& state = *_pState;
        state._sceneSubsystems.waitJobs(); // 넘긴 일이 지울 컴포넌트를 읽는다
        // 나눠 짓던 것을 먼저 버린다 — 숨긴 오브젝트(`stageGameObjects`)는 순회에 보이지 않아 아래에서 거둘 수 없다. 버린 오브젝트는 아래 지연 파괴가 해체한다.
        state._sceneSubsystems.forEach( [moduleName]( ISceneSubsystem& service )
        { service.onModuleUnloading( moduleName ); } );
        if ( _structuralChangeBuffer.isComponentDestroyDeferred() == false )
            _structuralChangeBuffer.flushUntilEmpty( *this );
        SW_ASSERT( _structuralChangeBuffer.isComponentDestroyDeferred() == false );
        // 지연 파괴 목록부터 비운다. 거기 남은 컴포넌트의 소멸자도 모듈 코드이기 때문이다.
        state.releaseQueuedObjects();
        {
            // 숨긴 오브젝트는 아래 순회가 보지 않는다 — 나눠 짓던 서브시스템이 `onModuleUnloading` 에서 버렸어야 한다.
            unique_lock<spin_lock> lock{ state._mutex };
            SW_ASSERT( state._listStagedObject.empty() );
        }

        const hashed_string     hashModule( moduleName.data(), static_cast<uint32>( moduleName.size() ) );
        vector<ComponentHandle> listToDestroy;
        vector<GameObject*>     listObject;
        getAllGameObjects( SceneIterationKey{}, listObject );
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
        // 지운다. 지연 파괴(`State::releaseQueuedObjects`)가 핸들로 다시 찾는 것과 같은 이유다.
        uint32 count{ 0 };
        for ( const ComponentHandle handle : listToDestroy )
        {
            Component* pComp = state.findComponent( handle );
            if ( pComp == nullptr )
                continue;
            GameObject& owner = pComp->getOwner();
            if ( owner.removeComponent( pComp ) )
                ++count;
        }
        // removeComponent 는 막혀 있으면 미룬다. 위에서 단언했지만, 미뤄졌더라도 여기서 끝낸다.
        state.releaseQueuedObjects();

        if ( count > 0 )
            SW_LOG_INFO_ID( "GameObjectManager.DestroyedLiveComponentModule", "Destroyed %# live component(s) of module '%#' before unload.", count, moduleName );
        state.notifyObjectsDestroyed(); // 모듈 컴포넌트의 콜백이 지운 오브젝트도 같은 알림을 받는다
        return count;
    }

    void GameObjectManager::visitGameObjects( void ( *pVisit )( void* pContext, GameObject* pTarget ), void* pContext ) const
    {
        const State&            state = *_pState;
        const ScopedDeferredLog deferredLog; // 콜백은 부르는 쪽 코드라 로그를 남길 수 있다 — 잠금을 놓은 뒤에 쓴다
        const ObjectReadLock    lock{ state._mutex };
        const ScopedIteration   iterationScope{ state._mutex };
        for ( const vector<GameObject*>* pList : { &state._listGameObject, &state._listPendingAdd } )
        {
            for ( GameObject* pTarget : *pList )
            {
                if ( pTarget != nullptr && pTarget->isPendingDestroy() == false )
                    pVisit( pContext, pTarget );
            }
        }
    }

    void GameObjectManager::visitComponentsOfType( const TypeInfo* pToType, void ( *pVisit )( void* pContext, Component* pComp ), void* pContext ) const
    {
        const State& state = *_pState;
        if ( pToType == nullptr )
            return;
        const ScopedDeferredLog deferredLog; // `visitGameObjects` 와 같은 까닭
        const ObjectReadLock    lock{ state._mutex };
        const ScopedIteration   iterationScope{ state._mutex };
        for ( const ComponentPoolEntry* pEntry : state._componentPoolTable.getEntries() )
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

    GameObject* GameObjectManager::createGameObjectWithID( const hashed_string& name, uint64 objectID )
    {
        State& state = *_pState;
        SW_ASSERT( ScopedIteration::isIterating() == false );
        const ScopedDeferredLog deferredLog;
        unique_lock<spin_lock>  lock{ state._mutex };
        if ( objectID == 0 )
            return state.createGameObjectLocked( name, _pObjectIDAllocator->allocateObjectID() );

        // 그 id 로 등록된 것이 아직 있으면(삭제 대기 포함) 쓰지 않는다. 이전 오브젝트의 지연 파괴가 id 로 정리하는 항목을 새 오브젝트의 항목까지 지우게 된다.
        if ( state._objectIDTable.find( objectID ) != nullptr )
        {
            GameObject* pRenamed = state.createGameObjectLocked( name, _pObjectIDAllocator->allocateObjectID() );
            lock.unlock(); // 잠금은 잎이다 — 로그는 놓은 뒤에 쓴다
            SW_LOG_WARNING_ID( "GameObjectManager.CreateGameObjectWithIDIdStillRegistered", "createGameObjectWithID: id %# is still registered, so '%#' gets a new id. Handles to the old object will not follow it.", objectID, name.c_str() );
            return pRenamed;
        }

        return state.createGameObjectLocked( name, _pObjectIDAllocator->reserveObjectID( objectID ) );
    }

    void GameObjectManager::notifyNameChanged( GameObject* pTarget, const hashed_string& oldName, const hashed_string& newName )
    {
        State& state = *_pState;
        if ( pTarget == nullptr )
            return;
        SW_ASSERT( ScopedIteration::isIterating() == false );

        const ScopedDeferredLog deferredLog;
        unique_lock<spin_lock>  lock{ state._mutex };
        if ( state._objectIDTable.find( pTarget->getObjectID() ) != pTarget )
            return;
        notifyStructureChanged();

        pTarget->_name = state._nameTable.rename( oldName, newName, pTarget );
    }

    void GameObjectManager::collectGameObjectsByBaseName( string_view baseName, vector<GameObject*>& outListGameObject )
    {
        const ObjectReadLock lock{ _pState->_mutex };
        _pState->_nameTable.collectByBaseName( hashed_string( baseName.data(), static_cast<uint32>( baseName.size() ) ), outListGameObject );
    }

    void GameObjectManager::collectGameObjectsByBaseName( string_view baseName, vector<const GameObject*>& outListGameObject ) const
    {
        const ObjectReadLock lock{ _pState->_mutex };
        _pState->_nameTable.collectByBaseName( hashed_string( baseName.data(), static_cast<uint32>( baseName.size() ) ), outListGameObject );
    }

    string_view GameObjectManager::computeBaseName( string_view name )
    {
        return GameObjectNameTable::computeBaseName( name );
    }

    GameObject* GameObjectManager::findGameObjectByName( const hashed_string& name )
    {
        return const_cast<GameObject*>( static_cast<const GameObjectManager*>( this )->findGameObjectByName( name ) );
    }

    const GameObject* GameObjectManager::findGameObjectByName( const hashed_string& name ) const
    {
        const ObjectReadLock lock{ _pState->_mutex };
        return _pState->_nameTable.find( name );
    }

    GameObject* GameObjectManager::findGameObjectByID( uint64 objectID )
    {
        return _pState->findObjectByID( objectID );
    }

    const GameObject* GameObjectManager::findGameObjectByID( uint64 objectID ) const
    {
        return _pState->findObjectByID( objectID );
    }

    void GameObjectManager::getAllGameObjects( const SceneIterationKey& /*key*/, vector<GameObject*>& outListGameObject ) const
    {
        const State& state = *_pState;
        outListGameObject.clear();
        const ObjectReadLock lock{ state._mutex };
        outListGameObject.reserve( state._listGameObject.size() + state._listPendingAdd.size() );
        outListGameObject.insert( outListGameObject.end(), state._listGameObject.begin(), state._listGameObject.end() );
        outListGameObject.insert( outListGameObject.end(), state._listPendingAdd.begin(), state._listPendingAdd.end() );
    }

    uint64 GameObjectManager::getStructureGeneration() const
    {
        return _pState->_structureGeneration.load( std::memory_order_relaxed );
    }

#if defined( SW_DO_CHECKS )
    void GameObjectManager::collectPoolUsage( vector<ObjectPoolUsage>& outListUsage ) const
    {
        const shared_lock<spin_lock> lock{ _pState->_mutex };
        const PoolAllocator::Usage   usage = _pState->_poolGameObject.getUsage();
        outListUsage.push_back( ObjectPoolUsage{ "GameObject", usage._usedBlockCount, usage._capacityBlockCount, uint64{ usage._capacityBlockCount } * usage._blockSize } );
        _pState->_componentPoolTable.appendPoolUsage( outListUsage );
    }
#endif

    void GameObjectManager::notifyStructureChanged()
    {
        _pState->_structureGeneration.fetch_add( 1, std::memory_order_relaxed );
    }

    void GameObjectManager::beginPlay()
    {
        (void)beginPlay( FrameTimeBudget{} ); // 무제한 예산은 늘 한 번에 끝난다
    }

    bool GameObjectManager::beginPlay( const FrameTimeBudget& budget )
    {
        State& state = *_pState;
        if ( state._listStartingObject.empty() )
        {
            // 표시를 먼저 켠다. 순회하는 동안 onBeginPlay 가 붙이는 컴포넌트도 대기열에 들어간다(이미 시작했으면 비트가 걸러 낸다).
            state._beginPlayQueue.start();
            mergePendingAdds();
            // 잠금을 쥔 채 컴포넌트 코드를 부르지 않는다. 순회의 공유 잠금 안에서 onBeginPlay 를 부르면, onBeginPlay 가
            // 컴포넌트를 붙일 때(`addComponent` → 풀 맵의 배타 잠금) 같은 스레드가 자기 공유 잠금을 기다려
            // 에디터 Play 가 멈춘다. 목록을 받아 잠금 없이 순회한다. 활성 여부와 무관하게
            // 시작한다(언리얼과 같다. 짝은 컴포넌트의 "시작됨" 비트가 맞춘다). 순회하는 동안 생긴 오브젝트는 아래 대기열 처리가 시작한다.
            getAllGameObjects( SceneIterationKey{}, state._listPlayIteration );
            state._listStartingObject.reserve( state._listPlayIteration.size() );
            for ( const GameObject* pTarget : state._listPlayIteration )
            {
                if ( pTarget != nullptr )
                    state._listStartingObject.push_back( pTarget->getHandle() );
            }
            state._listPlayIteration.clear();
        }
        while ( state._startingObjectCursor < state._listStartingObject.size() )
        {
            const GameObject* const pTarget = state.findObjectByHandle( state._listStartingObject[state._startingObjectCursor] ); // 삭제 대기면 찾히지 않는다
            if ( pTarget != nullptr && state.startObject( *pTarget, budget ) == false )
                return false;
            ++state._startingObjectCursor;
            if ( budget.isExhausted() )
                return false;
        }
        (void)state.startPendingComponents( budget );
        if ( state._listProcessingBeginPlay.empty() == false )
            return false;
        state.discardStarting();
        return true;
    }

    void GameObjectManager::beginPlayInTicks( const FrameTimeBudget& pieceBudget )
    {
        const ScopedRollback<const FrameTimeBudget*> pieceScope{ _pState->_pPieceBudget, &pieceBudget };
        beginPlay();
    }

    void GameObjectManager::endPlay()
    {
        (void)endPlay( FrameTimeBudget{} ); // 무제한 예산은 늘 한 번에 끝난다
    }

    bool GameObjectManager::endPlay( const FrameTimeBudget& budget )
    {
        State& state = *_pState;
        if ( state._listEndingObject.empty() )
        {
            state._beginPlayQueue.stop();
            state.discardPlayStarts();
            getAllGameObjects( SceneIterationKey{}, state._listPlayIteration );
            state._listEndingObject.reserve( state._listPlayIteration.size() );
            for ( const GameObject* pTarget : state._listPlayIteration )
            {
                if ( pTarget != nullptr )
                    state._listEndingObject.push_back( pTarget->getHandle() );
            }
            state._listPlayIteration.clear();
        }
        while ( state._endingObjectCursor < state._listEndingObject.size() )
        {
            GameObject* const pTarget = state.findObjectByHandle( state._listEndingObject[state._endingObjectCursor] ); // 삭제 대기면 찾히지 않는다
            ++state._endingObjectCursor;
            if ( pTarget != nullptr )
                pTarget->endPlay();
            const bool bRemains = state._endingObjectCursor < state._listEndingObject.size();
            if ( bRemains && budget.isExhausted() )
                return false;
        }
        state._listEndingObject.clear();
        state._endingObjectCursor = 0;
        return true;
    }

    void GameObjectManager::setPersistentStartHandler( const Delegate<void( GameObject* )>& handler )
    {
        _pState->_onPersistentStarted = handler;
    }

    void GameObjectManager::notifyPersistentStarted( GameObject& object )
    {
        if ( _pState->_onPersistentStarted.isBound() )
            _pState->_onPersistentStarted( &object );
    }

    bool GameObjectManager::hasBegunPlay() const
    {
        return _pState->_beginPlayQueue.hasBegunPlay();
    }

    ComponentRegistry& GameObjectManager::getComponentRegistry()
    {
        return _pState->_componentRegistry;
    }

    const ComponentRegistry& GameObjectManager::getComponentRegistry() const
    {
        return _pState->_componentRegistry;
    }

    Component* GameObjectManager::resolveComponent( ComponentHandle handle )
    {
        return const_cast<Component*>( static_cast<const GameObjectManager*>( this )->resolveComponent( handle ) );
    }

    const Component* GameObjectManager::resolveComponent( ComponentHandle handle ) const
    {
        const Component* pComponent = _pState->findComponent( handle );
#if defined( SW_DO_CHECKS )
        if ( pComponent != nullptr )
            pComponent->getOwner().assertParallelTickRead(); // 병렬 틱의 남 찾기는 멈춘다 — 남 읽기는 `TickContext::readOther`
#endif
        return pComponent;
    }

    void GameObjectManager::rememberComponentKey( uint64 keyHash, string_view key )
    {
        _pState->_mapComponentKey.try_emplace( keyHash, string{ key } );
    }

    string_view GameObjectManager::findComponentKey( uint64 keyHash ) const
    {
        const auto iter = _pState->_mapComponentKey.find( keyHash );
        return iter != _pState->_mapComponentKey.end() ? string_view{ iter->second } : string_view{};
    }

    GameObject* GameObjectManager::resolveGameObject( GameObjectHandle handle )
    {
        return _pState->findObjectByHandle( handle );
    }

    const GameObject* GameObjectManager::resolveGameObject( GameObjectHandle handle ) const
    {
        return _pState->findObjectByHandle( handle );
    }

    const SubsystemCollection& GameObjectManager::getSceneScope() const
    {
        return _pState->_sceneSubsystems.getScope();
    }

    void GameObjectManager::destroyGameObject( GameObject* pTarget )
    {
        if ( pTarget == nullptr )
            return;
        // 병렬 틱은 기록만 한다. 처리기가 맡아도 `isDestroyed` 의 답이 바뀌므로 처리기에 묻는 것까지 미룬다.
        if ( StructuralChangeBuffer::isInParallelTick() )
        {
            _structuralChangeBuffer.deferPostTick( *this, SW_DELEGATE_LAMBDA( DeferredDelegateQueue::SceneCallback, [target = pTarget->getHandle()]( GameObjectManager& manager )
            { manager.destroyGameObject( target ); } ) );
            return;
        }
        const IDestroyHandler* pHandler = pTarget->findTickSafeInterface<IDestroyHandler>();
        if ( pHandler != nullptr && pHandler->handleDestroy() )
            return;
        _pState->queueDestruction( pTarget );
    }

    void GameObjectManager::destroyGameObjectAfterTransfer( GameObject* pTarget, DestroyUndo undo )
    {
        SW_ASSERT( undo.isBound() );
        if ( pTarget == nullptr )
            return;
        if ( StructuralChangeBuffer::isInParallelTick() )
        {
            // 되돌림 델리게이트는 콜백 델리게이트의 인라인 버퍼보다 크다. 공유 포인터로 넘긴다.
            const shared_ptr<DestroyUndo> pUndo = make_shared<DestroyUndo>( std::move( undo ) );
            _structuralChangeBuffer.deferPostTick( *this, SW_DELEGATE_LAMBDA( DeferredDelegateQueue::SceneCallback, [target = pTarget->getHandle(), pUndo]( GameObjectManager& manager )
            { manager.destroyGameObjectAfterTransfer( manager.resolveGameObject( target ), std::move( *pUndo ) ); } ) );
            return;
        }
        const IDestroyHandler* pHandler = pTarget->findTickSafeInterface<IDestroyHandler>();
        if ( pHandler != nullptr && pHandler->handleDestroy() )
        {
            pHandler->holdDestroyUndo( std::move( undo ) );
            return;
        }
        _pState->queueDestruction( pTarget );
    }

    DestroyUndo GameObjectManager::makeReplacementUndo( const GameObjectHandle& replacement )
    {
        return SW_DELEGATE_LAMBDA( DestroyUndo, [replacement]( GameObjectManager& manager, const ObjectRemovalKey& key )
        {
            GameObject* const pReplacement = manager.resolveGameObject( replacement );
            if ( pReplacement == nullptr || pReplacement->isDestroyed() )
                return DestroyUndoResult::Refused;
            manager.removeGameObject( pReplacement, key );
            return DestroyUndoResult::Undone;
        } );
    }

    void GameObjectManager::destroyGameObject( GameObjectHandle handle )
    {
        destroyGameObject( resolveGameObject( handle ) );
    }

    void GameObjectManager::removeGameObject( GameObject* pTarget, const ObjectRemovalKey& /*key*/ )
    {
        if ( pTarget == nullptr )
            return;
        if ( StructuralChangeBuffer::isInParallelTick() )
        {
            _structuralChangeBuffer.deferPostTick( *this, SW_DELEGATE_LAMBDA( DeferredDelegateQueue::SceneCallback, [target = pTarget->getHandle()]( GameObjectManager& manager )
            { manager._pState->queueDestruction( manager.resolveGameObject( target ) ); } ) );
            return;
        }
        _pState->queueDestruction( pTarget );
    }

    void GameObjectManager::destroyGameObjects( vector<GameObjectHandle>& inoutListHandle )
    {
        for ( const GameObjectHandle handle : inoutListHandle )
        {
            destroyGameObject( handle );
        }
        inoutListHandle.clear();
    }

    void GameObjectManager::destroyComponent( Component* pComp )
    {
        if ( pComp == nullptr )
            return;
        // 컴포넌트 표시도 남이 읽는다(`getTickSafeComponent` · 순회). 붙이기와 같은 구조 큐에 넣어 틱이 부른 순서대로 붙고 떨어진다.
        if ( StructuralChangeBuffer::isInParallelTick() )
        {
            _structuralChangeBuffer.deferStructuralChange( *this, pComp->getHandle(), SW_DELEGATE_LAMBDA( DeferredDelegateQueue::ComponentCallback, []( Component& component )
            { component.getOwner().getMutableManager()->destroyComponent( &component ); } ) );
            return;
        }
        // `State::queueDestruction` 과 같은 이유로 먼저 선점한다. 여기 목록에 두 번 들어가면
        // `removeComponent` 가 두 번 불리고 컴포넌트 풀이 같은 블록을 두 번 받는다.
        if ( pComp->tryMarkPendingDestroy() == false )
            return;

        // 포인터가 아니라 핸들로 기록한다. 대기열에 선 뒤에도 즉시 경로(틱 밖의 `removeComponent`, 상태를 되돌리는 로드의
        // `clearComponents`)가 먼저 해제할 수 있다. 날 포인터로 보관하면 처리할 때 해제된 블록을(그새 같은 위치에 새
        // 컴포넌트가 들어왔으면 엉뚱한 컴포넌트를) 지운다. 핸들은 처리할 때 다시 찾아, 이미 없으면 건너뛴다.
        unique_lock<spin_lock> lock{ _pState->_mutex };
        _pState->_listPendingDestroyComponent.push_back( pComp->getHandle() );
        // 틱에 참여하던 컴포넌트면 소유 오브젝트의 항목을 다시 만들게 한다. 나머지는 레지스트리와 무관하다.
        if ( pComp->hasTickJobs() )
            getTickRegistry().markObjectDirty( &pComp->getOwner() );
    }

    void GameObjectManager::destroyComponentInstance( Component* pComp )
    {
        if ( pComp == nullptr )
            return;
        // 해체는 동결 구간(틱 · 콜백) 밖에서만 한다. 구간 안의 제거와 비우기는 미뤄지고, 파괴 단계의 지연 파괴가 여기로 온다.
        SW_ASSERT( _structuralChangeBuffer.isComponentDestroyDeferred() == false );

        // 버킷에서 먼저 뺀다. 오브젝트 목록에서 빠진 뒤라(`removeComponent`, `clearComponents`) 아래 콜백(onEndPlay, onUnregister) 동안
        // 매니저 순회에도 보이지 않아야 오브젝트 순회와 같은 답이다. 배타 잠금을 새로 잡으므로 순회 콜백 안에서 부르면 멈춘다(단언으로 알린다).
        ComponentPoolEntry* pEntry = pComp->_pPoolEntry;
        if ( pEntry != nullptr && pComp->_poolEntrySlot != Component::kNotInPoolEntry )
        {
            SW_ASSERT( ScopedIteration::isIterating() == false );
            unique_lock<spin_lock> lock{ _pState->_mutex };
            _pState->_componentPoolTable.removeFromBucket( pComp );
        }

        // 컴포넌트 해체는 여기 하나다. 등록 해제, 파괴 콜백, 소멸, 반납 순서로 진행한다.
        // 레지스트리는 raw 포인터를 가지고 있다(렌더 경로가 프레임마다 전부 훑으므로 핸들은 비싸다). 그래서 메모리를 실제로 해제하는
        // 이 지점에서 등록을 해제해 "등록된 채로 해제"가 구조적으로 없게 한다. `onUnregister` 는 여기서 정확히 한 번 불린다.
        // 소멸자 호출 전이어야 가상 디스패치가 유효하다. 시작했던 컴포넌트는 여기서 끝낸다. 분리, 비우기, 지연 파괴, 모듈 언로드가
        // 모두 이 한 곳을 지나므로 onEndPlay 가 빠지는 경로가 없다(모듈 코드가 아직 로드되어 있는 시점이다).
        pComp->dispatchEndPlay();
        pComp->dispatchUnregister( *this ); // 미룬 등록을 받기 전에 해체되면(씬을 버림) 부르지 않는다
        if ( pComp->isSceneComponent() )
            static_cast<SceneComponent*>( pComp )->unlinkFromManager( *this );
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

    void GameObjectManager::processDeferredDestruction( const ObjectDestructionKey& /*key*/ )
    {
        _pState->releaseQueuedObjects();
        _pState->notifyObjectsDestroyed();
    }

    void GameObjectManager::mergePendingAdds()
    {
        State& state = *_pState;
        // 잠금 한 번에 옮긴다. 대기 목록을 지역 벡터로 옮기지 않는다(그러면 대기 목록이 매번 용량을 잃고 다음 스폰이 다시 할당한다).
        // 이름 맵과 id 테이블은 만들 때(`createGameObjectLocked`) 이미 넣었다. 여기서 다시 넣지 않는다.
        size_t firstNewIndex = 0;
        {
            unique_lock<spin_lock> lock{ state._mutex };
            if ( state._listPendingAdd.empty() )
                return;
            // 본 목록에 꼭 맞게 잡지 않는다 — 스폰이 있는 프레임마다 목록 전체를 옮기게 된다. push_back 의 두 배 늘리기에 맡긴다.
            firstNewIndex = state._listGameObject.size();
            for ( GameObject* pTarget : state._listPendingAdd )
            {
                if ( pTarget != nullptr )
                {
                    pTarget->_managerIndex = static_cast<uint32>( state._listGameObject.size() );
                    state._listGameObject.push_back( pTarget );
                }
            }
            state._listPendingAdd.clear();
        }

        // 계층 활성은 잠금 밖에서 맞춘다(컴포넌트 콜백이 돈다). 본 목록을 바꾸는 것은 게임 스레드의 병합과 파괴뿐이라 인덱스로 읽어도 된다.
        for ( size_t objectIndex = firstNewIndex; objectIndex < state._listGameObject.size(); ++objectIndex )
        {
            state._listGameObject[objectIndex]->refreshActiveInHierarchy();
        }
        // 틱 항목은 addComponent 가 틱에 참여하는 컴포넌트를 붙일 때 이미 더티로 표시했다. 병합 자체는 멤버십을 바꾸지 않는다.
    }

    bool GameObjectManager::dispatchPendingBeginPlay()
    {
        bool bStarted = false;
        (void)dispatchPendingBeginPlay( FrameTimeBudget{}, bStarted ); // 무제한 예산은 늘 한 번에 끝난다
        return bStarted;
    }

    bool GameObjectManager::dispatchPendingBeginPlay( const FrameTimeBudget& budget, bool& outStarted )
    {
        State& state = *_pState;
        if ( state._listProcessingBeginPlay.empty() )
        {
            // 주인이 다시 세운 파생 몸에 읽은 상태를 입힌다. 이 단계 앞의 일(틱 뒤 큐 · 상태 복원)이 몸을 세우고 꾸민 뒤라, 그 꾸미기가 입힌 칸을 덮지 못한다.
            // 언리얼 리플레이가 스폰한 액터에 스트림 상태를 `PostNetInit` 앞, 스폰 코드가 끝난 뒤에 넣는 자리다.
            state._derivedSpawns.takeMatchedStates( state._listStartingState );
            for ( const SpawnedChildRegistry::MatchedState& restored : state._listStartingState )
            {
                GameObject* const pObject = resolveGameObject( restored._object );
                if ( pObject != nullptr && pObject->isPendingDestroy() == false )
                    ComponentStateCodec::restoreObject( *pObject, restored._state._bytes, restored._state._pRemap );
            }
        }
        outStarted = state.startPendingComponents( budget ) || outStarted;
        if ( state._listProcessingBeginPlay.empty() == false )
            return false;
        vector<SpawnedChildRegistry::MatchedState> listApply;
        listApply.swap( state._listStartingState );
        // 시작(onBeginPlay)의 스폰 초기화(시작 자리 · 시작 값 · 빙의)가 입힌 칸을 바꿨으면 그 칸만 다시 입힌다. 읽은 상태가 이긴다.
        // 언리얼 리플레이에서 스폰한 액터도 BeginPlay 뒤에 오는 스트림 값이 스폰 값을 덮는다. 컴포넌트마다 "되살린 것인가" 를 묻게 하지 않는다(28cd5c50e6 에서 지운 깃발).
        vector<uint8> bytesAfter;
        for ( const SpawnedChildRegistry::MatchedState& restored : listApply )
        {
            GameObject* const pObject = resolveGameObject( restored._object );
            if ( pObject == nullptr || pObject->isPendingDestroy() )
                continue;
            // 못 뜬 오브젝트는 견줄 수 없다(이유는 코덱이 알렸다). 비운 바이트와 견주면 읽은 상태 전부를 다시 입히므로 다시 입히지 않고 둔다.
            if ( ComponentStateCodec::captureObject( *pObject, bytesAfter ) == false || bytesAfter == restored._state._bytes )
                continue;
            ComponentStateCodec::restoreChangedEntries( *pObject, restored._state._bytes, bytesAfter, restored._state._pRemap );
            if ( restored._state._pRemap == nullptr ) // 옮긴 id 는 저장 바이트와 달라 견줄 수 없다
                SW_DEV_CALL( _stateRestore, onDerivedStateRestored( *pObject, restored._state._bytes ) );
        }
        outStarted = outStarted || listApply.empty() == false; // 입힌 상태가 또 파생을 세웠을 수 있다 — 상태 복원은 시작한 것이 없을 때까지 부른다
        return true;
    }

    void GameObjectManager::dispatchTickBeginPlay( const FrameTimeBudget& pieceBudget )
    {
        const ScopedRollback<const FrameTimeBudget*> pieceScope{ _pState->_pPieceBudget, &pieceBudget };
        (void)dispatchPendingBeginPlay();
    }

    void GameObjectManager::continueTickBeginPlay( const FrameTimeBudget& pieceBudget )
    {
        State& state     = *_pState;
        size_t doneCount = 0;
        // 조각이 플레이를 끝내면 목록이 비므로 크기는 매번 다시 읽는다. 그 사이 떼였거나 끝난 컴포넌트는 버린다(`startComponent` 가 다시 시작시키지 않게 먼저 본다).
        while ( doneCount < state._listContinuingStart.size() )
        {
            Component* const pComp    = state.findComponent( state._listContinuingStart[doneCount] );
            const bool       bRunning = pComp != nullptr && pComp->hasBegunPlay() && pComp->isPendingDestroy() == false;
            if ( bRunning && state.startComponent( *pComp, pieceBudget ) == false )
                break;
            ++doneCount;
            if ( pieceBudget.isExhausted() )
                break;
        }
        vector<ComponentHandle>& listContinuing = state._listContinuingStart;
        listContinuing.erase( listContinuing.begin(), listContinuing.begin() + static_cast<ptrdiff_t>( MathUtil::min( doneCount, listContinuing.size() ) ) );
    }

    FrameTimeBudget GameObjectManager::makeStartPieceBudget() const
    {
        if ( _pState->_frameSystems.needsWholeFrameJobs() )
            return FrameTimeBudget{};
        return _services.makeActivationBudget( ClockReference::realTime() );
    }

    void GameObjectManager::recordSpawnedChildKey( GameObject& derived, const Component& spawner, SpawnedChildKey key )
    {
        _pState->_derivedSpawns.record( derived, spawner.getHandle(), key );
    }

    const SpawnedChildRegistry& GameObjectManager::getSpawnedChildren() const
    {
        return _pState->_derivedSpawns;
    }

    void GameObjectManager::restoreDerivedStates( const Component& spawner, vector<SpawnedChildState>&& listState )
    {
        _pState->_derivedSpawns.restoreStates( spawner.getHandle(), std::move( listState ) );
    }

    void GameObjectManager::queueBeginPlay( ComponentHandle handle )
    {
        _pState->_beginPlayQueue.push( handle );
    }

    ComponentPoolEntry* GameObjectManager::getOrCreateComponentPoolEntry( const TypeInfo* pTypeInfo, size_t typeSize, size_t alignment )
    {
        SW_ASSERT( ScopedIteration::isIterating() == false );
        unique_lock<spin_lock> lock{ _pState->_mutex };
        return _pState->_componentPoolTable.getOrCreate( pTypeInfo, typeSize, alignment );
    }

    void GameObjectManager::registerTypedComponent( Component* pComp )
    {
        if ( pComp->_pPoolEntry == nullptr )
        {
            // 항목이 없는 것은 타입 정보가 없어 힙에서 잡은 컴포넌트뿐이다. 타입이 있는데 항목이 없으면 순회에서 빠지므로 알린다.
            SW_ASSERT( pComp->_pTypeInfo == nullptr );
            return;
        }
        SW_ASSERT( ScopedIteration::isIterating() == false );
        unique_lock<spin_lock> lock{ _pState->_mutex };
        _pState->_componentPoolTable.addToBucket( pComp );
    }

    TagIndex& GameObjectManager::getTagIndex()
    {
        return _pState->_tagIndex;
    }

    const TagIndex& GameObjectManager::getTagIndex() const
    {
        return _pState->_tagIndex;
    }

    SceneTransformHierarchy& GameObjectManager::getTransformHierarchy()
    {
        return _pState->_transformHierarchy;
    }

    const SceneTransformHierarchy& GameObjectManager::getTransformHierarchy() const
    {
        return _pState->_transformHierarchy;
    }

    void GameObjectManager::flushSceneTransforms()
    {
        _pState->_transformHierarchy.flush();
    }

    bool GameObjectManager::hasDirtySceneTransforms() const
    {
        return _pState->_transformHierarchy.hasDirty();
    }

    SceneMoveQueue& GameObjectManager::getMoveQueue()
    {
        return _pState->_moveQueue;
    }

    PrimitiveRegistry& GameObjectManager::getPrimitiveRegistry()
    {
        return _pState->_primitiveRegistry;
    }

    const PrimitiveRegistry& GameObjectManager::getPrimitiveRegistry() const
    {
        return _pState->_primitiveRegistry;
    }

    CameraRegistry& GameObjectManager::getCameraRegistry()
    {
        return _pState->_cameraRegistry;
    }

    const CameraRegistry& GameObjectManager::getCameraRegistry() const
    {
        return _pState->_cameraRegistry;
    }

    TickRegistry& GameObjectManager::getTickRegistry()
    {
        return _pState->_tickScheduler.getTickRegistry();
    }

    uint32 GameObjectManager::tickFixedStepGroup( FixedStepGroup group, const FixedStepContext& context, const ScopedStructuralFreeze& freeze )
    {
        return _pState->_tickScheduler.tickFixedStepGroup( group, context, freeze );
    }

    FixedStepTickList& GameObjectManager::getFixedStepTickList()
    {
        return _pState->_tickScheduler.getFixedStepTickList();
    }

    void GameObjectManager::markTickStagesDirty()
    {
        _pState->_tickScheduler.getTickRegistry().markAllDirty();
    }

    void GameObjectManager::clear( const ObjectDestructionKey& key )
    {
        (void)clear( key, FrameTimeBudget{} ); // 무제한 예산은 늘 한 번에 끝난다
    }

    bool GameObjectManager::clear( const ObjectDestructionKey& /*key*/, const FrameTimeBudget& budget )
    {
        State& state = *_pState;
        if ( state._bClearing == SW_FALSE )
        {
            state._sceneSubsystems.waitJobs(); // 넘긴 일이 지울 컴포넌트를 읽는다
            // 프레임 시스템이 먼저다 — 지울 컴포넌트를 가리킬 수 있다. 컴포넌트의 해제는 시스템이 없으면 할 일이 없다.
            state._frameSystems.clear();
            // 저장소가 오브젝트를 지우기 전에 미룬 일 · 루트 목록을 버린다 — 지울 오브젝트를 가리킨다.
            _structuralChangeBuffer.clear();
            state._transformHierarchy.clear();
            // 지연 파괴가 도는 목록을 여기서 비우면 그 루프가 풀린 메모리를 읽는다.
            SW_ASSERT( state._bProcessingDestruction == false );
            state._clearRound = 0;
            state._bClearing  = SW_TRUE;
        }
        // 해체 콜백(onDestroy · onEndPlay)이 새 오브젝트를 만들 수 있다(죽을 때 남기는 파편 · 드롭). 한 번만 거두면 그것들이 대기 목록에 남은 채 아래에서
        // 풀이 비워져, 대기 목록 · 이름 색인이 풀린 메모리를 가리켰다. 거둘 것이 없어질 때까지 다시 거둔다(고정점). 언리얼은 월드 정리 중 생성을 막는다 —
        // 여기서는 막지 않고 함께 거둔다(생성 경로마다 실패를 받게 하지 않는다).
        vector<GameObject*>& listToDestroy = state._listClearingObject;
        for ( ;; )
        {
            while ( state._clearingObjectCursor < listToDestroy.size() )
            {
                GameObject* const pTarget = listToDestroy[state._clearingObjectCursor];
                ++state._clearingObjectCursor;
                if ( pTarget != nullptr )
                    state._poolGameObject.destroy( pTarget );
                if ( budget.isExhausted() )
                    return false;
            }
            listToDestroy.clear();
            state._clearingObjectCursor = 0;
            {
                unique_lock<spin_lock> lock{ state._mutex };

                listToDestroy.reserve( state._listGameObject.size() + state._listPendingAdd.size() + state._listStagedObject.size() );
                listToDestroy.insert( listToDestroy.end(), state._listGameObject.begin(), state._listGameObject.end() );
                listToDestroy.insert( listToDestroy.end(), state._listPendingAdd.begin(), state._listPendingAdd.end() );
                listToDestroy.insert( listToDestroy.end(), state._listStagedObject.begin(), state._listStagedObject.end() );

                state._listPendingDestroyObject.clear();
                state._listPendingDestroyComponent.clear();
                state._listProcessingDestroyObject.clear();
                state._listProcessingDestroyComponent.clear();
                state._beginPlayQueue.clear();
                state.discardPlayStarts();
                state._listEndingObject.clear();
                state._endingObjectCursor = 0;

                state._listGameObject.clear();
                state._listPendingAdd.clear();
                state._listStagedObject.clear();
                state._nameTable.clear();
                state._objectIDTable.clear();
            }
            if ( listToDestroy.empty() )
                break;
            // 해체가 해체를 끝없이 낳는 콘텐츠 결함이다. 남은 것을 두고 풀을 비우면 소멸자 없이 메모리만 놓여 포인터가 매달리므로 멈춘다.
            if ( state._clearRound >= kMaxClearRounds )
                FatalFormat::reportFatalError( "GameObjectManager::clear: teardown callbacks kept creating objects for %# rounds (%# left)", state._clearRound, listToDestroy.size() );
            notifyStructureChanged(); // 다음 바퀴의 머리에서 해체한다 — 포인터를 캐시한 쪽이 세대로 알아챈다
            ++state._clearRound;
        }
        state._bClearing = SW_FALSE;

        {
            unique_lock<spin_lock> lock{ state._mutex };
            state._poolGameObject.clear();
            state._componentPoolTable.clearPools();
        }
        state._tickScheduler.getTickRegistry().clear();
        markTickStagesDirty();
        state._derivedSpawns.clear();
        // 컴포넌트가 바디 · 등록을 놓았다 — 서비스가 남은 것을 버린다(물리는 빈 씬과 쌓인 시간을 버리고 다음 씬은 처음 쓸 때 새로 만든다).
        state._sceneSubsystems.forEach( []( ISceneSubsystem& service )
        { service.onSceneCleared(); } );
        return true;
    }

    void GameObjectManager::notifySceneLoading( const string_view sourcePath )
    {
        _pState->_sceneSubsystems.forEach( [sourcePath]( ISceneSubsystem& service )
        { service.onSceneLoading( sourcePath ); } );
    }

    const WorldOrigin& GameObjectManager::getWorldOrigin() const
    {
        return _pState->_worldOrigin;
    }

    void GameObjectManager::setWorldOrigin( const double3& origin )
    {
        _pState->_worldOrigin._position = origin;
    }

    void GameObjectManager::notifyWorldOriginShifted( const float3& delta )
    {
        // 남은 디버그 도형은 옛 원점 기준 자리다 — 세계와 함께 옮긴다.
        IDebugDrawQueue* const pDebugDraw = engine::EngineScopeUtil::findSubsystem<IDebugDrawQueue>();
        if ( pDebugDraw != nullptr )
            pDebugDraw->applyWorldOffset( delta );
        _pState->_sceneSubsystems.forEach( [&delta]( ISceneSubsystem& service )
        { service.onWorldOriginShifted( delta ); } );
        vector<Component*> listComponent;
        collectLiveComponents( listComponent );
        for ( Component* pComponent : listComponent )
        {
            pComponent->onWorldOriginShifted( delta );
        }
    }

    void GameObjectManager::traverseLink( GameObject& traveler, const SceneLinkTransform& link )
    {
        SceneComponent* const pRoot = traveler.getPrimarySceneComponent();
        if ( pRoot == nullptr )
            return;
        const float3 position = pRoot->getWorldPosition();
        float3       matrixPosition{};
        float3       scale{};
        quaternion   rotation{};
        if ( pRoot->decomposeWorldMatrix( matrixPosition, rotation, scale ) )
        {
            quaternion            localRotation = link.transformRotation( rotation );
            const SceneComponent* pParent       = pRoot->getParent();
            float3                parentPosition{};
            float3                parentScale{};
            quaternion            parentRotation{};
            if ( pParent != nullptr && pParent->decomposeWorldMatrix( parentPosition, parentRotation, parentScale ) )
                localRotation = quaternion::concatenate( localRotation, parentRotation.conjugate() );
            pRoot->setLocalRotation( localRotation.getEulerAngles() );
        }
        pRoot->teleportTo( link.transformPoint( position ), TeleportType::TeleportPhysics );

        vector<Component*> listComponent;
        collectLiveComponents( listComponent );
        for ( Component* pComponent : listComponent )
        {
            pComponent->onLinkTraversed( traveler, link );
        }
    }

    void GameObjectManager::collectLiveComponents( vector<Component*>& outListComponent ) const
    {
        vector<GameObject*> listObject;
        getAllGameObjects( SceneIterationKey{}, listObject );
        for ( const GameObject* pObject : listObject )
        {
            if ( pObject == nullptr || pObject->isPendingDestroy() )
                continue;
            for ( Component* pComponent : pObject->getComponents() )
            {
                if ( pComponent != nullptr && pComponent->isPendingDestroy() == false )
                    outListComponent.push_back( pComponent );
            }
        }
    }

    void GameObjectManager::applyPreviewPolicy( const ScenePreviewPolicy& policy )
    {
        _pState->_sceneSubsystems.forEach( [&policy]( ISceneSubsystem& service )
        { service.applyPreviewPolicy( policy ); } );
    }

    void GameObjectManager::collectSubsystemLights( vector<GPULight>& inoutList ) const
    {
        _pState->_sceneSubsystems.forEach( [&inoutList]( ISceneSubsystem& service )
        { service.contributeLights( inoutList ); } );
    }

    void GameObjectManager::collectServiceParticles( ISceneParticleSink& sink ) const
    {
        _pState->_sceneSubsystems.forEach( [&sink]( ISceneSubsystem& service )
        { service.contributeParticles( sink ); } );
    }

    void GameObjectManager::collectSimulationStateEntries( vector<Subsystem*>& outListSubsystem ) const
    {
        outListSubsystem.clear();
        _pState->_sceneSubsystems.forEach( [&outListSubsystem]( ISceneSubsystem& service )
        { outListSubsystem.push_back( &service ); } );
    }

    bool GameObjectManager::writeSimulationState( vector<uint8>& outBytes ) const
    {
        vector<Subsystem*> listSubsystem;
        collectSimulationStateEntries( listSubsystem );
        return SubsystemSimulationChunks::write( listSubsystem, outBytes );
    }

    // NOLINTNEXTLINE(readability-make-member-function-const): 씬 서브시스템의 상태를 덮어쓰는 복원이다 — const 매니저로 부를 수 있으면 안 된다
    bool GameObjectManager::restoreSimulationState( span<const uint8> bytes, const SubsystemSimulationRestoreContext& context )
    {
        vector<Subsystem*> listSubsystem;
        collectSimulationStateEntries( listSubsystem );
        return SubsystemSimulationChunks::restore( bytes, listSubsystem, context );
    }

    ISceneFrameSystem* GameObjectManager::findFrameSystemByKey( const hashed_string& key ) const
    {
        return _pState->_frameSystems.find( key );
    }

    ISceneFrameSystem& GameObjectManager::attachFrameSystem( const hashed_string& key, unique_ptr<ISceneFrameSystem>&& pSystem )
    {
        if ( _pState->_frameSystems.add( key, std::move( pSystem ) ) == false )
            FatalFormat::reportFatalError( "Frame system '%#' could not be attached (duplicate key, null, or access order conflict - see the error above)", key.c_str() );
        return *_pState->_frameSystems.findLast(); // 붙인 것은 끝에 선다
    }

    void GameObjectManager::removeFrameSystemByKey( const hashed_string& key )
    {
        _pState->_frameSystems.remove( key );
    }

    void GameObjectManager::finishFrameSystemJobs()
    {
        _pState->_frameSystems.finishPendingJobs( *this );
    }

    void GameObjectManager::completeCarriedJobs()
    {
        _pState->_sceneSubsystems.completeJobs( SceneFrameStep::MainThreadTasks );
    }

    void GameObjectManager::waitSubsystemJobs()
    {
        _pState->_sceneSubsystems.waitJobs();
    }

    Component* GameObjectManager::addComponentByName( GameObject* pGameObject, const hashed_string& typeName, bool bLogWarning )
    {
        if ( pGameObject == nullptr )
            return nullptr;
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
        {
            if ( bLogWarning )
                SW_LOG_WARNING_ID( "GameObjectManager.CannotCreateComponentName", "Cannot create component '%#' by name - engine services (TypeRegistry) are not bound", typeName.c_str() );
            return nullptr;
        }

        const TypeInfo* pType = GameObjectManagerInternal::findComponentTypeCached( typeName );
        if ( pType == nullptr )
        {
            if ( bLogWarning )
                SW_LOG_WARNING_ID( "GameObjectManager.ComponentTypeNotRegistered", "Component type '%#' is not registered (no REFLECT, its module is not loaded, or a typo)", typeName.c_str() );
            return nullptr;
        }
        if ( pType->_addComponent == nullptr )
        {
            if ( bLogWarning )
                SW_LOG_WARNING_ID( "GameObjectManager.TypeCannotCreatedComponent", "Type '%#' cannot be created as a component (abstract, not a component, or its module was unloaded)", typeName.c_str() );
            return nullptr;
        }
        return static_cast<Component*>( pType->_addComponent( pGameObject ) );
    }

    vector<hashed_string> GameObjectManager::getRegisteredComponentTypeNames()
    {
        vector<hashed_string> listName;
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
            return listName;
        engine::EngineScopeUtil::getSubsystem<TypeRegistry>().forEachType( [&listName]( const TypeInfo& info )
        {
            if ( info._addComponent != nullptr )
                listName.push_back( info._name );
        } );
        return listName;
    }

    bool GameObjectManager::isComponentOfType( const Component& component, const TypeInfo* pToType )
    {
        return TypeCastUtil::isTypeDerivedFrom( component.getCachedTypeInfo(), pToType );
    }

    TypedHandleResult GameObjectManager::resolveTypedHandleResult( ComponentHandle handle, const TypeInfo* pToType ) const
    {
        if ( handle.isValid() == false )
            return TypedHandleResult::Success;
        const utf8*      pExpected  = pToType != nullptr ? pToType->_fullyQualifiedName.c_str() : "(no type)";
        const Component* pComponent = _pState->findComponent( handle );
        if ( pComponent == nullptr )
        {
            SW_LOG_ERROR_ID( "GameObjectManager.TypedHandleCouldNot", "Typed handle to '%#' could not be made: component %#:%# does not exist (destroyed or pending destroy)", pExpected, handle.objectID(),
                             handle.getComponentID() );
            return TypedHandleResult::TargetMissing;
        }
        if ( isComponentOfType( *pComponent, pToType ) == false )
        {
            const TypeInfo* pActual = pComponent->getCachedTypeInfo();
            SW_LOG_ERROR_ID( "GameObjectManager.TypedHandleCouldNot2", "Typed handle to '%#' could not be made: component %#:%# is a '%#'", pExpected, handle.objectID(), handle.getComponentID(),
                             pActual != nullptr ? pActual->_fullyQualifiedName.c_str() : "(type unloaded)" );
            return TypedHandleResult::TypeMismatch;
        }
        return TypedHandleResult::Success;
    }

    void GameObjectManager::reportTypedResolveMismatch( ComponentHandle handle, const Component& found, const TypeInfo* pToType ) const
    {
        // 핸들이 가리키던 id 를 다른 타입이 받았다. 타입 핸들의 전제(한 핸들의 대상 타입은 바뀌지 않는다)가 깨졌으므로 결함이다.
        const TypeInfo* pActual = found.getCachedTypeInfo();
        SW_LOG_ERROR_ID( "GameObjectManager.TypedHandleExpectedBut", "Typed handle %#:%# expected '%#' but resolved to a '%#' - returning nothing", handle.objectID(), handle.getComponentID(),
                         pToType != nullptr ? pToType->_fullyQualifiedName.c_str() : "(no type)", pActual != nullptr ? pActual->_fullyQualifiedName.c_str() : "(type unloaded)" );
        SW_ASSERT( false && "typed component handle resolved to another type" );
    }

    SceneTimeClocks& GameObjectManager::getTimeClocks()
    {
        return _pState->_timeClocks;
    }

    const SceneTimeClocks& GameObjectManager::getTimeClocks() const
    {
        return _pState->_timeClocks;
    }

    void GameObjectManager::update( GameSeconds hostDeltaTime )
    {
        if ( _bContinueFrame == SW_FALSE )
            ++_frameNumber;
        _bContinueFrame                    = SW_FALSE;
        SceneTimeClocks&        clocks     = _pState->_timeClocks;
        const float32           worldScale = clocks.computeScale( SceneTimeClocks::kWorldClock );
        const uint32            stepCount  = clocks.beginUpdate( hostDeltaTime );
        ScopedRepeatedStepInput repeatedInput;
        // 병렬 프레임 시스템 · 씬 서브시스템 · 게임 스레드 서브틱의 병렬 for 가 미룬 일도 항목 번호 순으로 돌게 한다. 틱 청크는 워커에서도 돌아 제 구간에서 따로 건다.
        const ScopedParallelForWrapper parallelForWrapper{ &StructuralChangeBuffer::runParallelWithTickState };
        for ( uint32 stepIndex = 0; stepIndex < stepCount; ++stepIndex )
        {
            // 눌림 · 뗌은 프레임의 첫 걸음(늘 세계 걸음)만 본다.
            if ( stepIndex > 0 )
                repeatedInput.hideFrameEdges();
            clocks.beginStep( stepIndex );
            runUpdateStep();
            // 걸음 안에서 세계 배속을 바꿨으면(정지 등) 남은 걸음은 돌지 않는다.
            if ( clocks.computeScale( SceneTimeClocks::kWorldClock ) != worldScale )
                break;
        }
        clocks.endUpdate();
    }

    void GameObjectManager::runUpdateStep()
    {
        const GameSeconds deltaTime = _pState->_timeClocks.getDelta( SceneTimeClocks::kWorldClock );
        ++_updateCount;
        if ( deltaTime > GameSeconds{} )
            ++_runningUpdateCount;
        _pState->_views.capturePose(); // 틱이 돌기 전, 게임 스레드
        // 순서는 `SceneFrameStep` 의 열거자 순서다.
        // 단계마다 본문 뒤에 그 단계에 등록한 씬 서브시스템을 부른다. 본문이 부르게 두면 부르지 않는 단계에 등록한 서비스가 조용히 돌지 않는다.
        // 본문 앞에는 이 단계에서 마치기로 한 서비스의 프레임 일을 마친다(워커 일 결과를 쓴다). 본문(트랜스폼 펼치기 등)이 그 결과를 본다.
        for ( uint32 index = 0; index < kEnumCount<SceneFrameStep>; ++index )
        {
            const SceneFrameStep step = static_cast<SceneFrameStep>( index );
            _pState->_sceneSubsystems.completeJobs( step );
            runFrameStep( step, deltaTime );
            _pState->_sceneSubsystems.update( step, deltaTime );
        }
    }

    void GameObjectManager::runFrameStep( SceneFrameStep step, GameSeconds deltaTime )
    {
        switch ( step )
        {
            case SceneFrameStep::MainThreadTasks:
            {
                if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
                    engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().dispatchMainThreadTasks();
                break;
            }
            case SceneFrameStep::Destroy:
            {
                SW_PROFILE_SCOPE( "GT.Scene.tick.destroy" );
                processDeferredDestruction( ObjectDestructionKey{} );
                _pState->_tagIndex.releaseRetiredSnapshots(); // 틱이 없는 자리 — 옛 태그 스냅샷을 읽는 질의가 없다
                break;
            }
            case SceneFrameStep::Merge:
            {
                SW_PROFILE_SCOPE( "GT.Scene.tick.merge" );
                mergePendingAdds();
                break;
            }
            case SceneFrameStep::BeginPlay:
            {
                SW_PROFILE_SCOPE( "GT.Scene.tick.beginPlay" );
                const FrameTimeBudget pieceBudget = makeStartPieceBudget(); // 앞 프레임이 남긴 조각과 새로 시작하는 것이 나눠 쓴다
                continueTickBeginPlay( pieceBudget );
                dispatchTickBeginPlay( pieceBudget );
                break;
            }
            case SceneFrameStep::AssetArrival:
            {
                if ( _pState->_primitiveRegistry.countAssetWaiters() == 0 )
                    break;
                SW_PROFILE_SCOPE( "GT.Scene.tick.assetArrival" );
                _pState->_primitiveRegistry.updateAssetWaiters( deltaTime );
                break;
            }
            case SceneFrameStep::FrameSystems:
            {
                if ( _pState->_frameSystems.isEmpty() )
                    break;
                SW_PROFILE_SCOPE( "GT.Scene.tick.frameSystems" );
                // 시스템은 컴포넌트 날 포인터를 든 채 게임 코드를 부를 수 있다. 그 안의 컴포넌트 제거는 고정 스텝 · 물리 사건과 같이 파괴 단계까지 미룬다.
                const ScopedStructuralFreeze freeze = freezeComponentDestroy();
                _pState->_frameSystems.run( *this, _structuralChangeBuffer, deltaTime );
                break;
            }
            case SceneFrameStep::TickPrePhysics:
            {
                _pState->_tickScheduler.setFrameTimes( _pState->_timeClocks.getFrameTimes() ); // 두 틱 단계가 같은 프레임 시간을 본다
                // 오브젝트가 없으면 컴포넌트 틱만 건너뛴다(적용 · 병합 · 파괴는 늘 돈다).
                if ( _pState->_listGameObject.empty() == false )
                    _pState->_tickScheduler.tickPhase( 0, static_cast<uint32>( TickGroup::PostPhysics ) );
                break;
            }
            case SceneFrameStep::ApplyPrePhysics:
            case SceneFrameStep::ApplyPostPhysics:
            {
                _structuralChangeBuffer.flush( *this );
                break;
            }
            case SceneFrameStep::FlushPostAnimation:
            {
                if ( hasDirtySceneTransforms() )
                {
                    SW_PROFILE_SCOPE( "GT.Scene.tick.flushTransformsPost" );
                    flushSceneTransforms();
                }
                break;
            }
            case SceneFrameStep::FlushPostPhysics:
            {
                // 물리가 쓴 자리가 이번 프레임의 그림과 PostPhysics 틱에 들게 바로 펼친다.
                if ( hasDirtySceneTransforms() )
                    flushSceneTransforms();
                break;
            }
            case SceneFrameStep::TickPostPhysics:
            {
                if ( _pState->_listGameObject.empty() == false )
                    _pState->_tickScheduler.tickPhase( static_cast<uint32>( TickGroup::PostPhysics ), TickRegistry::kGroupCount );
                break;
            }
            case SceneFrameStep::FlushEnd:
            {
                if ( hasDirtySceneTransforms() )
                {
                    SW_PROFILE_SCOPE( "GT.Scene.tick.flushTransformsEnd" );
                    flushSceneTransforms();
                }
                break;
            }
            case SceneFrameStep::DestroyPost:
            {
                SW_PROFILE_SCOPE( "GT.Scene.tick.destroyPost" );
                processDeferredDestruction( ObjectDestructionKey{} ); // 놓은 오브젝트는 서비스가 `onObjectsDestroyed` 로 받는다
                break;
            }
            case SceneFrameStep::Navigation:
            case SceneFrameStep::Animation:
            case SceneFrameStep::Physics:
            case SceneFrameStep::SpatialIndex:
            case SceneFrameStep::Count:
            {
                // 본문 없는 단계다. 그 단계에 등록한 씬 서브시스템(내비게이션 · 애니메이션 · 물리 · 공간 색인)이 `SceneSubsystemList::update` 로 돈다.
                // 공간 색인을 단계로 따로 둔 것은 같은 단계 안의 의존이 아니라 단계 순서가 접촉 처리(`ScenePhysicsEventsSubsystem`) 뒤를 정하게 하려는 것이다.
                break;
            }
        }
    }

    uint32 GameObjectManager::applyTransformBatch( const SceneTransformWrite* pWrite, uint32 count )
    {
        return _pState->_transformHierarchy.applyBatch( *this, pWrite, count );
    }

    void GameObjectManager::queueTransformWrite( const SceneTransformWrite& write )
    {
        if ( _pState->_transformHierarchy.queueWriteParallel( write ) )
            return;

        // 이 스레드가 스크래치 슬롯을 받지 못했다(도우미 칸이 다 찬 드문 경우). 계층 변경과 같은 지연 경로로 가서, 틱 뒤에 한 건짜리 배치로 적용한다.
        // 그 건이 단계 끝에 적용되므로, 뒤에 부른 쓰기가 스테이지 경계에서 먼저 적용되어 이 건에 지지 않게 계층 변경으로 센다.
        // 쓰기 한 건(약 64 B)은 인라인 버퍼에 들지 않아 공유 사본으로 넘긴다 — 슬롯을 못 받은 드문 경우에만 지나는 길이다.
        deferHierarchyChange( [this, pWrite = make_shared<const SceneTransformWrite>( write )]
        {
            _pState->_transformHierarchy.applyBatch( *this, pWrite.get(), 1 );
        } );
    }

    void GameObjectManager::registerComponent( Component& comp )
    {
        if ( _bTransient == SW_TRUE )
            return; // 씬 밖 오브젝트는 게임에 들지 않는다 — 훅이 없다
        if ( _pState->_deferredRegistrations.getDepth() != 0 )
        {
            _pState->_deferredRegistrations.pushRegister( comp.getHandle() );
            return;
        }
        // 워커에서 세운 매니저가 워커에서 훅을 부르면 공유 에셋을 만지는 훅이 게임 스레드와 겹친다(씬 로드는 미루고, 씬 밖 상태 읽기는 TransientTag 다).
        SW_ASSERT( _bBuiltOnWorker == SW_FALSE || TaskSubsystem::isOnPoolWorkerThread() == false );
        comp.dispatchRegister( *this );
    }

    void GameObjectManager::postLoadComponent( Component& comp )
    {
        if ( _bTransient == SW_TRUE )
            return;
        if ( _pState->_deferredRegistrations.getDepth() != 0 )
        {
            comp.markPostLoadPending();
            _pState->_deferredRegistrations.pushPostLoad( comp.getHandle() );
            return;
        }
        SW_ASSERT( _bBuiltOnWorker == SW_FALSE || TaskSubsystem::isOnPoolWorkerThread() == false ); // `registerComponent` 와 같은 규칙
        comp.dispatchPostLoad();
    }

    void GameObjectManager::registerObjectTags( GameObject& object )
    {
        if ( _bTransient == SW_TRUE )
            return;
        if ( _pState->_deferredRegistrations.getDepth() != 0 )
        {
            _pState->_deferredRegistrations.pushRegister( ComponentHandle::makeOwned( object.getObjectID(), 0 ) ); // 컴포넌트 id 0 은 오브젝트 자신이다
            return;
        }
        SW_ASSERT( _bBuiltOnWorker == SW_FALSE || TaskSubsystem::isOnPoolWorkerThread() == false ); // `registerComponent` 와 같은 규칙
        applyObjectTags( object );
    }

    void GameObjectManager::applyObjectTags( GameObject& object )
    {
        getTagIndex().update( object );
        GameObjectEvents::broadcast( object, &GameObjectEvents::_tagsChanged, object.getTags() );
    }

    void GameObjectManager::swapDeferredRegistration( vector<ComponentHandle>& inoutListRegister, vector<ComponentHandle>& inoutListPostLoad )
    {
        _pState->_deferredRegistrations.swap( inoutListRegister, inoutListPostLoad );
    }

    void GameObjectManager::appendDeferredRegistration( const vector<ComponentHandle>& listRegister, const vector<ComponentHandle>& listPostLoad )
    {
        _pState->_deferredRegistrations.append( listRegister, listPostLoad );
    }

    void GameObjectManager::stageGameObjects( span<const uint64> listObjectID )
    {
        State&                 state = *_pState;
        unique_lock<spin_lock> lock{ state._mutex };
        vector<GameObject*>    listMoved;
        state.moveListedLocked( listObjectID, state._listPendingAdd, state._listStagedObject, true, listMoved );
    }

    void GameObjectManager::releaseStagedGameObjects( span<const uint64> listObjectID )
    {
        State&              state = *_pState;
        vector<GameObject*> listUnstaged;
        {
            unique_lock<spin_lock> lock{ state._mutex };
            state.moveListedLocked( listObjectID, state._listStagedObject, state._listPendingAdd, false, listUnstaged );
        }
        // 드러난 컴포넌트로 틱 항목을 다시 만든다 — 숨어 있는 동안 만든 항목에는 빠져 있다.
        for ( GameObject* pTarget : listUnstaged )
        {
            getTickRegistry().markObjectDirty( pTarget );
        }
    }

    void GameObjectManager::beginDeferredRegistration()
    {
        _pState->_deferredRegistrations.begin();
    }

    void GameObjectManager::endDeferredRegistration()
    {
        if ( _pState->_deferredRegistrations.end() )
            (void)processQueuedRegistration( FrameCountLimit{}, FrameTimeBudget{} );
    }

    bool GameObjectManager::processDeferredRegistration( const FrameCountLimit limit, const FrameTimeBudget& budget )
    {
        [[maybe_unused]] const bool bLastScope = _pState->_deferredRegistrations.end(); // 훅이 만든 컴포넌트는 미루지 않고 바로 등록한다(한 번에 부를 때와 같다)
        SW_ASSERT( bLastScope );
        const bool bDone = processQueuedRegistration( limit, budget );
        if ( bDone == false )
            _pState->_deferredRegistrations.begin();
        return bDone;
    }

    bool GameObjectManager::processQueuedRegistration( const FrameCountLimit limit, const FrameTimeBudget& budget )
    {
        // 묶음을 꺼내 들고 부른다 — 훅이 프리팹을 지으면 이 함수가 다시 불리는데, 그 안쪽 미루기는 제 묶음만 끝내야 한다.
        DeferredRegistrationQueue::Batch batch = _pState->_deferredRegistrations.takeBatch();
        // 예산은 하나를 부른 뒤부터 본다 — 닳은 예산으로 불러도 멈춰 있지 않는다.
        uint32 calledCount = 0;
        while ( batch.isEmpty() == false )
        {
            const bool bStopped = calledCount == limit.getMaxCount() || ( calledCount != 0 && budget.isExhausted() );
            if ( bStopped )
            {
                _pState->_deferredRegistrations.returnBatch( std::move( batch ) );
                return false;
            }
            const bool            bRegister = batch.hasRegister();
            const ComponentHandle handle    = batch.takeNext();
            ++calledCount;
            if ( handle.getComponentID() == 0 ) // 오브젝트 자신의 태그다(`registerObjectTags`)
            {
                GameObject* const pObject = findGameObjectByID( handle.objectID() );
                if ( pObject != nullptr && pObject->isPendingDestroy() == false )
                    applyObjectTags( *pObject ); // 컴포넌트처럼 바로 부른다 — 워커가 세운 임시 씬(`SceneCellSplitter`)은 미룬 줄도 워커에서 끝낸다
                continue;
            }
            Component* const pComp = resolveComponent( handle );
            if ( pComp == nullptr || pComp->isPendingDestroy() )
                continue; // 받기 전에 파괴가 정해졌다 — 등록하지 않으므로 해체도 해제를 부르지 않는다
            if ( bRegister )
                pComp->dispatchRegister( *this );
            else
                pComp->dispatchPostLoad();
        }
        _pState->_deferredRegistrations.recycleBatch( std::move( batch ) );
        return true;
    }
} // namespace sw
