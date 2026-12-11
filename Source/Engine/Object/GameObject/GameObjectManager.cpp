/**
 * @file GameObjectManager.cpp
 * @brief GameObjectManager 의 소유 · 비우기, 이름으로 컴포넌트 만들기, 프레임 경로(tick 의 단계 · 물리 · 트랜스폼 전달)입니다. 저장소는 `GameObjectRegistry`, 디스패치는 `SceneTickScheduler` 입니다.
 */
#include "pch.h"

#include "Engine/Object/GameObject/GameObjectManager.inl"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_map.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Graphics/DebugDraw/IDebugDrawQueue.h"
#include "Engine/Object/Component/CameraComponent.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Object/Component/ComponentStateCodec.h"
#include "Engine/Object/Component/SceneMoveDispatch.h"
#include "Engine/Object/Component/SceneTransformHierarchy.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectRegistry.h"
#include "Engine/Object/GameObject/ObjectIDAllocatorSubsystem.h"
#include "Engine/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/Object/GameObject/Registry/TagIndex.h"
#include "Engine/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/Object/GameObject/Subsystem/SubsystemSimulationChunks.h"
#include "Engine/Object/GameObject/Tick/ISceneFrameSystem.h"
#include "Engine/Object/GameObject/Tick/SceneTickScheduler.h"
#include "Engine/Object/GameObject/Tick/TickContext.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Profiling/ProfileStatGroup.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

// FrameSystemParallelPlan
namespace sw
{
    namespace
    {
        constexpr bool intersects( const SceneDataKindSet& left, const SceneDataKindSet& right )
        {
            return left.intersect( right ).isEmpty() == false;
        }

        /** @brief 프레임 단계 하나와 그 본문입니다. 표는 본문이 private 이라 `GameObjectManager::update` 안에 둔다. */
        struct SceneFrameStepBody
        {
            SceneFrameStep _step;
            void ( GameObjectManager::*_pfnRun )( float32 );
        };

        /** @brief 단계 표가 열거자마다 한 칸씩 열거자 순서대로 들었으면 true 입니다. 칸이 빠지거나 차례가 바뀌면 `update` 의 `static_assert` 가 막는다. */
        template <size_t N>
        constexpr bool isFrameStepTableInOrder( const SceneFrameStepBody ( &arrBody )[N] )
        {
            if ( N != static_cast<size_t>( SceneFrameStep::Count ) )
                return false;
            for ( size_t index = 0; index < N; ++index )
            {
                if ( arrBody[index]._step != static_cast<SceneFrameStep>( index ) )
                    return false;
            }
            return true;
        }
    } // namespace

    bool SceneFrameAccess::hasConflictWith( const SceneFrameAccess& later ) const
    {
        // 쓰기 · 쓰기, 쓰기 · 읽기(이번 프레임 · 지난 프레임 모두), 읽기 · 쓰기가 겹침이다. 읽기 · 읽기는 겹치지 않는다.
        if ( intersects( _writes, later._writes ) || intersects( _writes, later._reads ) || intersects( _writes, later._readsPrevious ) )
            return true;
        return intersects( _reads, later._writes ) || intersects( _readsPrevious, later._writes );
    }

    void FrameSystemParallelPlan::build( span<const SceneFrameAccess> listAccess )
    {
        // 파도 벡터는 비우되 안의 용량은 프레임 사이에 둔다(`_listSystem` 만 비운다).
        for ( FrameSystemWave& wave : _listWave )
        {
            wave._listSystem.clear();
        }
        uint32 waveCount = 0;
        // 앞 시스템의 파도 번호 — 계획은 입력 순서로 한 번 훑어 만든다(앞 시스템이 이미 정해져 있다).
        vector<uint32>& listWaveOf = _listWaveOf;
        listWaveOf.clear();
        listWaveOf.reserve( listAccess.size() );
        for ( size_t systemIndex = 0; systemIndex < listAccess.size(); ++systemIndex )
        {
            uint32 wave = 0;
            for ( size_t earlierIndex = 0; earlierIndex < systemIndex; ++earlierIndex )
            {
                if ( listAccess[earlierIndex].hasConflictWith( listAccess[systemIndex] ) )
                    wave = MathUtil::max( wave, listWaveOf[earlierIndex] + 1 );
            }
            listWaveOf.push_back( wave );
            if ( _listWave.size() <= wave )
                _listWave.resize( wave + 1 );
            _listWave[wave]._listSystem.push_back( static_cast<uint32>( systemIndex ) );
            waveCount = MathUtil::max( waveCount, wave + 1 );
        }
        _listWave.resize( waveCount );
    }
} // namespace sw

namespace sw
{
    namespace
    {
        struct GameObjectManagerInternal
        {
            /**
             * @brief 이름으로 컴포넌트를 만들 타입을 리플렉션 표에서 찾습니다. 없으면 nullptr 입니다.
             * @details 짧은 이름 · FQN · 옛 이름(`REFLECT( Alias = Old )`)을 `findType` 이 모두 받는다. 못 찾으면 `이름#번호` 꼬리(같은 타입 둘째 컴포넌트의
             *          저장 이름)를 떼고 한 번 더 찾는다.
             */
            static const TypeInfo* findComponentType( hashed_string typeName )
            {
                const TypeRegistry& registry = engine::getSubsystem<TypeRegistry>();
                const TypeInfo*     pType    = registry.findType( typeName );
                if ( pType != nullptr )
                    return pType;

                const utf8* pRawName = typeName.c_str();
                if ( pRawName == nullptr )
                    return nullptr;
                const utf8* pHash = nullptr;
                for ( const utf8* pCursor = pRawName; *pCursor != '\0'; ++pCursor )
                {
                    if ( *pCursor == '#' )
                        pHash = pCursor;
                }
                if ( pHash == nullptr || pHash == pRawName )
                    return nullptr;
                return registry.findType( hashed_string( pRawName, static_cast<uint32>( pHash - pRawName ) ) );
            }

            /**
             * @brief 스레드마다 둔 이름 → 타입 조회 캐시입니다. 타입 표의 캐시일 뿐 레지스트리가 아닙니다 — 표의 세대가 바뀌면 통째로 버립니다.
             * @details 씬 · 프리팹 로드는 컴포넌트마다 이름으로 찾는다. 표 조회는 공유 잠금 + 해시 두 번(짧은 이름 → FQN → 줄)이라
             *          컴포넌트 하나에 10 ns 남짓을 더했다(Release `GameObjectBenchTest.AddComponentByName`). `TypeInfo` 는 레지스트리가 사는 동안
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
            inline static thread_local ComponentTypeCache s_typeCache{};

            /** @brief `findComponentType` 의 캐시 앞단입니다. 못 찾은 이름은 적지 않습니다(다음 등록이 세대를 올리기 전이라도 매번 다시 찾는다). */
            static const TypeInfo* findComponentTypeCached( hashed_string typeName )
            {
                ComponentTypeCache& cache      = s_typeCache;
                const uint32        generation = engine::getSubsystem<TypeRegistry>().getGeneration();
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

        /** @brief 같은 파도의 워커 스레드 묶음입니다 — 구간마다 시스템의 `runOnAnyThread` 를 잡 컨텍스트(매니저 읽기 전용 + 틱 뒤 큐)로 부른다. */
        struct FrameSystemParallelJob
        {
            const GameObjectManager*        _pManager;
            StructuralChangeBuffer*         _pCommandBuffer;
            const FrameSystemParallelEntry* _arrEntry;
            float32                         _deltaTime;

            void runRange( uint32 start, uint32 end ) const
            {
                SceneJobContext context{ *_pManager, *_pCommandBuffer, GameSeconds{ _deltaTime } };
                for ( uint32 jobIndex = start; jobIndex < end; ++jobIndex )
                {
                    const ScopedFrameProfile systemScope{ _arrEntry[jobIndex]._scopeID };
                    _arrEntry[jobIndex]._pSystem->runOnAnyThread( context );
                }
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    void SceneJobContext::deferPostTick( Callback func )
    {
        // 늘 큐로 간다 — 병렬 시스템은 워커에서 돌 수 있어, 얼지 않았다고 바로 실행하면(`executeOrDeferPostTick`) 워커가 씬을 바꾼다.
        _pCommandBuffer->deferPostTick( std::move( func ) );
    }

    TickContext::TickContext( GameObject& self, GameSeconds deltaTime )
        : SceneJobContext{ *self._pOwnerManager, self._pOwnerManager->_structuralChangeBuffer, deltaTime } // 디스패치 안이라 getMutableManager(틱 단언)를 지나지 않는다
        , _pSelf{ &self }
        , _pSceneManager{ self._pOwnerManager }
        , _intervalCount{ 1 }
    {
    }

    TickContext::TickContext( GameObject& self, const TickTurn& turn )
        : TickContext{ self, GameSeconds{ turn._deltaTime } }
    {
        _intervalCount = turn._intervalCount;
    }

    void ISceneParallelFrameSystem::runMain( GameObjectManager& manager, float32 deltaTime )
    {
        SceneJobContext context{ manager, manager._structuralChangeBuffer, GameSeconds{ deltaTime } };
        runOnAnyThread( context );
    }

    struct GameObjectManager::SceneSubsystemEntry
    {
        const SceneSubsystemRegistration* _pRegistration;
        ISceneSubsystem*                  _pService;
        ProfileScopeID                    _updateScopeID;   ///< `update` 구간(`GT.Scene.service.<이름>`) — 서비스 이름으로 만들 때 한 번 받는다
        ProfileScopeID                    _completeScopeID; ///< `completeFrameJob` 구간(`GT.Scene.serviceJob.<이름>`)
    };

    /**
     * @brief 매니저가 드는 씬 부품입니다(`GameObjectManager::_pState`). 선언 순서가 생성 순서다 — 틱 스케줄러가 계층 · 프리미티브 레지스트리를,
     *        저장소가 틱 스케줄러를 참조하므로 그 뒤에 선다. 소멸은 역순이라 씬 범위(서비스)가 저장소보다 먼저 사라진다.
     */
    struct GameObjectManager::State
    {
        WorldOrigin             _worldOrigin; ///< 오브젝트 자리가 기준한 월드 원점(`getWorldOrigin`)
        SceneTransformHierarchy _transformHierarchy;
        SceneMoveDispatch       _moveDispatch; ///< 구독자(씬 서브시스템)보다 먼저 서고 나중에 내려간다
        PrimitiveRegistry       _primitiveRegistry;
        CameraRegistry          _cameraRegistry;
        TagIndex                _tagIndex;
        SceneTickScheduler      _tickScheduler;
        /** @brief 타입별 컴포넌트 레지스트리입니다(빛 포함). */
        ComponentRegistry _componentRegistry;
        /** @brief 오브젝트 저장소(생성 · 이름 · id 표 · 조회 · 지연 파괴 · 컴포넌트 풀 · 시작 줄)입니다. 게임이 부르는 API 는 매니저의 전달 함수입니다. */
        GameObjectRegistry _registry;
        /** @brief 씬 범위입니다 — 레지스트리(`SceneSubsystemRegistry`)에서 만든 기능 서비스(물리 · 오디오 · 내비게이션 …)를 소유한다. 부모는 엔진 범위. */
        SubsystemCollection _sceneScope;
        /** @brief 씬 서브시스템을 범위의 초기화 순서로 든 목록입니다. 코어는 타입을 모르고 단계마다 `update` 만 부른다. */
        vector<SceneSubsystemEntry> _listSceneSubsystem;
        static constexpr size_t     kMinDerivedSpawnCompactThreshold = 64; ///< 덜어 내기를 이보다 자주 돌지 않는다
        /** @brief 파생 오브젝트 id → 세운 주인 · 차례(`recordDerivedSpawn`)입니다. 오브젝트마다 칸을 두면 풀 블록이 커져 파생만 따로 든다. 지워진 것은 다음 기록이 덜어 낸다. */
        unordered_map<uint64, DerivedSpawnRecord> _mapDerivedSpawn;
        /** @brief 주인 컴포넌트 id → 그 주인이 세운 파생 오브젝트 id 입니다(`collectDerivedSpawnsOf`). 주인이 바뀐 것 · 지워진 것은 읽을 때 거르고, 덜어 내기가 다시 짓는다. */
        unordered_map<uint64, vector<uint64>> _mapSpawnerDerived;
        /** @brief 읽고 아직 입히지 않은 파생 몸 상태 하나입니다(`restoreDerivedStates`). `_object` 가 있으면 주인이 그 열쇠로 다시 세웠다. */
        struct RestoredDerivedState
        {
            ComponentHandle  _spawner{};
            GameObjectHandle _object{};
            DerivedBodyState _state{};
        };
        vector<RestoredDerivedState> _listRestoredDerived;
        size_t                       _derivedSpawnCompactThreshold{ kMinDerivedSpawnCompactThreshold }; ///< 표가 이 수를 넘으면 지워진 것을 덜어 낸다
        mutable mutex                _derivedSpawnMutex;                                                ///< 틱 중 스폰(구조 변경 큐)도 적는다

        State( GameObjectManager& manager, StructuralChangeBuffer& structuralChangeBuffer, ObjectIDAllocatorSubsystem& objectIDAllocator, const SceneEngineSubsystems& services )
            : _worldOrigin{}
            , _transformHierarchy{}
            , _moveDispatch{}
            , _primitiveRegistry{}
            , _cameraRegistry{}
            , _tagIndex{}
            , _tickScheduler{ manager, _transformHierarchy, _primitiveRegistry, structuralChangeBuffer }
            , _componentRegistry{}
            , _registry{ manager, _tickScheduler, structuralChangeBuffer, objectIDAllocator }
            , _sceneScope{ services._pEngineSubsystems }
            , _listSceneSubsystem{}
            , _mapDerivedSpawn{}
            , _mapSpawnerDerived{}
            , _listRestoredDerived{}
            , _derivedSpawnMutex{}
        {
        }
    };

    GameObjectManager::GameObjectManager()
        : GameObjectManager( SceneEngineSubsystems::makeFromBoundEngine() )
    {
    }

    GameObjectManager::GameObjectManager( TransientTag )
        : GameObjectManager( SceneEngineSubsystems::makeFromBoundEngine() )
    {
        _bTransient = SW_TRUE;
    }

    GameObjectManager::GameObjectManager( const SceneEngineSubsystems& services )
        : _pOwnedObjectIDAllocator{ services._pObjectIDAllocator == nullptr ? make_unique<ObjectIDAllocatorSubsystem>() : nullptr } // 엔진 범위가 없으면 이 매니저가 번호 공간의 주인이다
        , _pObjectIDAllocator{ services._pObjectIDAllocator != nullptr ? services._pObjectIDAllocator : _pOwnedObjectIDAllocator.get() }
        , _structuralChangeBuffer{}
        , _pState{ make_unique<State>( *this, _structuralChangeBuffer, *_pObjectIDAllocator, services ) }
        , _frameCamera{}
        , _listFrameSystem{}
        , _frameSystemParallelPlan{}
        , _listFrameAccess{}
        , _listParallelJob{}
        , _listRetiredFrameSystem{}
        , _services{ services }
        , _bRunningFrameSystems{ SW_FALSE }
        , _bPhysicsStepEnabled{ SW_TRUE }
        , _bTransient{ SW_FALSE }
        , _bBuiltOnWorker{ static_cast<uint8>( TaskSubsystem::isOnPoolWorkerThread() ? SW_TRUE : SW_FALSE ) }
        , _updateCount{ 0 }
        , _runningUpdateCount{ 0 }
        , _deferredRegistrationDepth{ 0 }
        , _listDeferredRegister{}
        , _listDeferredPostLoad{}
        , _pollBatch{}
    {
        // 기능 서비스는 기능 폴더가 정적 초기화에서 올린 줄로 만든다 — 코어는 그 타입을 모른다(`ISceneSubsystem.h`). 씬 범위가 소유하고 의존 순서로 세운다.
        const vector<const SceneSubsystemRegistration*>& listRegistration = SceneSubsystemRegistry::getAll();
        vector<SceneSubsystemEntry>                      listCreated;
        listCreated.reserve( listRegistration.size() );
        for ( const SceneSubsystemRegistration* pRegistration : listRegistration )
        {
            ISceneSubsystem& service = pRegistration->_pCreate( *this, _pState->_sceneScope );
            // 구간은 서비스 이름으로 여기서 한 번 받는다 — 서비스마다 손으로 구간을 걸지 않아도 새 서비스가 계측에서 빠지지 않는다.
            const utf8* pName = service.getSubsystemName();
            // 프레임 일이 없는 서비스는 `completeFrameJob` 구간을 받지 않는다(불리지 않는다 — 슬롯 수 `FrameProfilerSubsystem::kMaxScope` 를 아낀다).
            const ProfileScopeID updateScopeID   = FrameProfilerSubsystem::registerEngineNamedScope( "GT.Scene.service.", pName, &ProfileStatGroup::kSceneService, __func__, __FILE__, __LINE__ );
            const ProfileScopeID completeScopeID = pRegistration->hasFrameJob() ? FrameProfilerSubsystem::registerEngineNamedScope( "GT.Scene.serviceJob.", pName, nullptr, __func__, __FILE__, __LINE__ ) : ProfileScopeID{};
            listCreated.push_back( SceneSubsystemEntry{ pRegistration, &service, updateScopeID, completeScopeID } );
        }
        SubsystemCollection& collection = _pState->_sceneScope;
        if ( collection.initializeAll( SubsystemHostMask::All ) == false )
            SW_LOG_ERROR_ID( "GameObjectManager.SceneSubsystemsFailedStart", "Scene subsystems failed to start: %#", collection.getError().c_str() );
        // 갱신도 초기화 순서다 — 같은 단계의 서비스가 서로 기대면 의존으로 적는다.
        _pState->_listSceneSubsystem.reserve( listCreated.size() );
        for ( const uint32 index : collection.getInitializeOrder() )
        {
            const Subsystem& subsystem = collection.getSubsystem( index );
            for ( const SceneSubsystemEntry& entry : listCreated )
            {
                if ( entry._pService == &subsystem )
                    _pState->_listSceneSubsystem.push_back( entry );
            }
        }
        validateSceneSubsystemJobs();
    }

    void GameObjectManager::setFrameCamera( const CameraComponent* pCamera )
    {
        _frameCamera = pCamera != nullptr ? pCamera->getHandle() : ComponentHandle{};
    }

    const CameraComponent* GameObjectManager::getFrameCamera() const
    {
        return static_cast<const CameraComponent*>( resolveComponent( _frameCamera ) ); // 칸에는 카메라만 넣는다
    }

    void GameObjectManager::validateSceneSubsystemJobs() const
    {
        for ( size_t serviceIndex = 0; serviceIndex < _pState->_listSceneSubsystem.size(); ++serviceIndex )
        {
            const SceneSubsystemRegistration& registration = *_pState->_listSceneSubsystem[serviceIndex]._pRegistration;
            if ( registration.hasFrameJob() == false )
                continue;
            const utf8* pName = _pState->_listSceneSubsystem[serviceIndex]._pService->getSubsystemName();
            if ( registration._completeStep <= registration._frameStep )
            {
                SW_LOG_ERROR_ID( "GameObjectManager.FrameJobCompleteStep", "Scene service '%#' completes its frame job at step %# which is not after its update step %# - the job would be waited a frame late",
                                 pName, getEnumName( registration._completeStep ), getEnumName( registration._frameStep ) );
                continue;
            }
            for ( size_t otherIndex = serviceIndex + 1; otherIndex < _pState->_listSceneSubsystem.size(); ++otherIndex )
            {
                const SceneSubsystemRegistration& other = *_pState->_listSceneSubsystem[otherIndex]._pRegistration;
                // 두 일의 사이(넘긴 단계 끝 ~ 마치는 단계 앞)가 겹치면 같이 돈다 — 겹치는 접근이면 워커끼리 경합한다.
                const bool bWindowsOverlap = other.hasFrameJob() && other._frameStep < registration._completeStep && registration._frameStep < other._completeStep;
                if ( bWindowsOverlap == false || registration._jobAccess.hasConflictWith( other._jobAccess ) == false )
                    continue;
                SW_LOG_ERROR_ID( "GameObjectManager.FrameJobAccessConflict", "Scene services '%#' and '%#' run frame jobs at the same time with conflicting scene data access - move one completion step or split the data",
                                 pName, _pState->_listSceneSubsystem[otherIndex]._pService->getSubsystemName() );
            }
            // 일이 도는 사이(넘긴 단계의 뒤 서비스 ~ 마치는 단계 앞)에 다른 서비스의 갱신이 겹치는 데이터를 고치거나 일이 쓰는 데이터를 읽으면 경합이다 — 갱신의 접근 선언을 읽는 자리.
            for ( size_t otherIndex = 0; otherIndex < _pState->_listSceneSubsystem.size(); ++otherIndex )
            {
                const SceneSubsystemRegistration& other         = *_pState->_listSceneSubsystem[otherIndex]._pRegistration;
                const bool                        bAfterLaunch  = other._frameStep == registration._frameStep && otherIndex > serviceIndex;
                const bool                        bInsideWindow = registration._frameStep < other._frameStep && other._frameStep < registration._completeStep;
                if ( otherIndex == serviceIndex || ( bAfterLaunch == false && bInsideWindow == false ) || other._updateAccess.hasConflictWith( registration._jobAccess ) == false )
                    continue;
                SW_LOG_ERROR_ID( "GameObjectManager.ServiceUpdateDuringFrameJob", "Scene service '%#' updates at step %# while the frame job of '%#' runs with conflicting scene data access - move the update or the job's completion step",
                                 _pState->_listSceneSubsystem[otherIndex]._pService->getSubsystemName(), getEnumName( other._frameStep ), pName );
            }
        }
    }

    GameObjectManager::~GameObjectManager()
    {
        clear();
    }

    GameObject* GameObjectManager::createGameObject()
    {
        return _pState->_registry.createGameObject( hashed_string( GameObject::kDefaultName ) );
    }

    GameObject* GameObjectManager::createGameObject( hashed_string name )
    {
        return _pState->_registry.createGameObject( name );
    }

    vector<GameObject*> GameObjectManager::getAllGameObjects( const SceneIterationKey& /*key*/ ) const
    {
        vector<GameObject*> listAllGameObject;
        _pState->_registry.getAllGameObjects( listAllGameObject );
        return listAllGameObject;
    }

    uint32 GameObjectManager::destroyComponentsOfModule( string_view moduleName )
    {
        // 나눠 짓던 것을 먼저 버린다 — 숨긴 오브젝트(`stageGameObjects`)는 순회에 보이지 않아 아래에서 거둘 수 없다. 버린 오브젝트는 아래 지연 파괴가 해체한다.
        for ( SceneSubsystemEntry& entry : _pState->_listSceneSubsystem )
        {
            entry._pService->onModuleUnloading( moduleName );
        }
        if ( _structuralChangeBuffer.isComponentDestroyDeferred() == false )
            _structuralChangeBuffer.flushUntilEmpty( *this );
        return _pState->_registry.destroyComponentsOfModule( moduleName );
    }

    void GameObjectManager::visitGameObjects( void ( *pVisit )( void* pContext, GameObject* pTarget ), void* pContext ) const
    {
        _pState->_registry.visitGameObjects( pVisit, pContext );
    }

    void GameObjectManager::visitComponentsOfType( const TypeInfo* pToType, void ( *pVisit )( void* pContext, Component* pComp ), void* pContext ) const
    {
        _pState->_registry.visitComponentsOfType( pToType, pVisit, pContext );
    }

    GameObject* GameObjectManager::createGameObjectWithID( hashed_string name, uint64 objectID )
    {
        return _pState->_registry.createGameObjectWithID( name, objectID );
    }

    void GameObjectManager::notifyNameChanged( GameObject* pTarget, hashed_string oldName, hashed_string newName )
    {
        _pState->_registry.notifyNameChanged( pTarget, oldName, newName );
    }

    void GameObjectManager::findGameObjectsByBaseName( string_view baseName, vector<GameObject*>& outListGameObject )
    {
        _pState->_registry.findGameObjectsByBaseName( hashed_string( baseName.data(), static_cast<uint32>( baseName.size() ) ), outListGameObject );
    }

    void GameObjectManager::findGameObjectsByBaseName( string_view baseName, vector<const GameObject*>& outListGameObject ) const
    {
        _pState->_registry.findGameObjectsByBaseName( hashed_string( baseName.data(), static_cast<uint32>( baseName.size() ) ), outListGameObject );
    }

    string_view GameObjectManager::computeBaseName( string_view name )
    {
        return GameObjectRegistry::computeBaseName( name );
    }

    GameObject* GameObjectManager::findGameObjectByName( hashed_string name )
    {
        return _pState->_registry.findGameObjectByName( name );
    }

    const GameObject* GameObjectManager::findGameObjectByName( hashed_string name ) const
    {
        return _pState->_registry.findGameObjectByName( name );
    }

    GameObject* GameObjectManager::findGameObjectByID( uint64 objectID )
    {
        return _pState->_registry.findGameObjectByID( objectID );
    }

    const GameObject* GameObjectManager::findGameObjectByID( uint64 objectID ) const
    {
        return _pState->_registry.findGameObjectByID( objectID );
    }

    uint32 GameObjectManager::getOverflowObjectCount() const
    {
        return _pState->_registry.getOverflowObjectCount();
    }

    void GameObjectManager::getAllGameObjects( const SceneIterationKey& /*key*/, vector<GameObject*>& outListGameObject ) const
    {
        _pState->_registry.getAllGameObjects( outListGameObject );
    }

    uint32 GameObjectManager::getTypedComponentBucketCount() const
    {
        return _pState->_registry.getTypedComponentBucketCount();
    }

    uint64 GameObjectManager::getStructureGeneration() const
    {
        return _pState->_registry.getStructureGeneration();
    }

    void GameObjectManager::notifyStructureChanged()
    {
        _pState->_registry.notifyStructureChanged();
    }

    void GameObjectManager::beginPlay()
    {
        _pState->_registry.beginPlay();
    }

    void GameObjectManager::endPlay()
    {
        _pState->_registry.endPlay();
    }

    bool GameObjectManager::hasBegunPlay() const
    {
        return _pState->_registry.hasBegunPlay();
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
        Component* pComponent = _pState->_registry.resolveComponent( handle );
#if defined( SW_DO_CHECKS )
        if ( pComponent != nullptr && pComponent->getOwner() != nullptr )
            pComponent->getOwner()->assertParallelTickRead(); // 병렬 틱의 남 찾기는 멈춘다 — 남 읽기는 `TickContext::readOther`
#endif
        return pComponent;
    }

    const Component* GameObjectManager::resolveComponent( ComponentHandle handle ) const
    {
        const Component* pComponent = _pState->_registry.resolveComponent( handle );
#if defined( SW_DO_CHECKS )
        if ( pComponent != nullptr && pComponent->getOwner() != nullptr )
            pComponent->getOwner()->assertParallelTickRead();
#endif
        return pComponent;
    }

    GameObject* GameObjectManager::resolveGameObject( GameObjectHandle handle )
    {
        return _pState->_registry.resolveGameObject( handle );
    }

    const GameObject* GameObjectManager::resolveGameObject( GameObjectHandle handle ) const
    {
        return _pState->_registry.resolveGameObject( handle );
    }

    const SubsystemCollection& GameObjectManager::getSceneScope() const
    {
        return _pState->_sceneScope;
    }

    void GameObjectManager::destroyGameObject( GameObject* pTarget )
    {
        _pState->_registry.destroyGameObject( pTarget );
    }

    void GameObjectManager::destroyGameObject( GameObjectHandle handle )
    {
        _pState->_registry.destroyGameObject( _pState->_registry.resolveGameObject( handle ) );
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
        _pState->_registry.destroyComponent( pComp );
    }

    void GameObjectManager::destroyComponentInstance( Component* pComp )
    {
        _pState->_registry.destroyComponentInstance( pComp );
    }

    void GameObjectManager::processDeferredDestruction()
    {
        _pState->_registry.processDeferredDestruction();
    }

    void GameObjectManager::mergePendingAdds()
    {
        _pState->_registry.mergePendingAdds();
    }

    bool GameObjectManager::dispatchPendingBeginPlay()
    {
        State& state = *_pState;
        // 주인이 다시 세운 파생 몸에 읽은 상태를 입힌다. 이 단계 앞의 일(틱 뒤 큐 · 상태 복원)이 몸을 세우고 꾸민 뒤라, 그 꾸미기가 입힌 칸을 덮지 못한다.
        // 언리얼 리플레이가 스폰한 액터에 스트림 상태를 `PostNetInit` 앞, 스폰 코드가 끝난 뒤에 넣는 자리다.
        vector<State::RestoredDerivedState> listApply;
        {
            ScopedLock<mutex>                    lock{ state._derivedSpawnMutex };
            vector<State::RestoredDerivedState>& listRestored = state._listRestoredDerived;
            size_t                               keptCount    = 0;
            for ( size_t index = 0; index < listRestored.size(); ++index )
            {
                State::RestoredDerivedState& restored = listRestored[index];
                if ( restored._object.isValid() )
                {
                    listApply.push_back( std::move( restored ) );
                    continue;
                }
                const Component* const pSpawner = state._registry.resolveComponent( restored._spawner );
                if ( pSpawner == nullptr || pSpawner->isPendingDestroy() || pSpawner->hasBegunPlay() )
                    continue; // 주인이 시작했는데 그 열쇠를 다시 세우지 않았다(저장 뒤 사라진 몸)
                if ( keptCount != index )
                    listRestored[keptCount] = std::move( restored );
                ++keptCount;
            }
            listRestored.resize( keptCount );
        }
        for ( const State::RestoredDerivedState& restored : listApply )
        {
            GameObject* const pObject = state._registry.resolveGameObject( restored._object );
            if ( pObject != nullptr && pObject->isPendingDestroy() == false )
                ComponentStateCodec::restoreObject( *pObject, restored._state._bytes );
        }
        const bool bStarted = state._registry.dispatchPendingBeginPlay();
        // 시작(onBeginPlay)의 스폰 초기화(시작 자리 · 시작 값 · 빙의)가 입힌 칸을 바꿨으면 그 칸만 다시 입힌다. 읽은 상태가 이긴다.
        // 언리얼 리플레이에서 스폰한 액터도 BeginPlay 뒤에 오는 스트림 값이 스폰 값을 덮는다. 컴포넌트마다 "되살린 것인가" 를 묻게 하지 않는다(28cd5c50e6 에서 지운 깃발).
        vector<uint8> bytesAfter;
        for ( const State::RestoredDerivedState& restored : listApply )
        {
            GameObject* const pObject = state._registry.resolveGameObject( restored._object );
            if ( pObject == nullptr || pObject->isPendingDestroy() )
                continue;
            ComponentStateCodec::captureObject( *pObject, bytesAfter );
            if ( bytesAfter == restored._state._bytes )
                continue;
            ComponentStateCodec::restoreChangedEntries( *pObject, restored._state._bytes, bytesAfter );
            if constexpr ( build::kDoChecks )
            {
                // 다시 입혀도 다르면 코덱이 쓴 바이트를 읽지 못한다(앞의 SavedStateUnreadable 경고). 키 복원 · 리플레이가 첫 틱에서 갈린다.
                ComponentStateCodec::captureObject( *pObject, bytesAfter );
                if ( bytesAfter != restored._state._bytes )
                {
                    SW_LOG_ERROR_ID( "GameObjectManager.DerivedStateOverwritten",
                                     "Derived object '%#': its restored component state does not come back after its start (onBeginPlay) in %# - the state codec does not read the bytes it wrote (see the warning above)",
                                     pObject->getName().c_str(), ComponentStateCodec::describeChangedEntries( restored._state._bytes, bytesAfter ).c_str() );
                }
            }
        }
        return bStarted || listApply.empty() == false; // 입힌 상태가 또 파생을 세웠을 수 있다 — 상태 복원은 false 가 될 때까지 부른다
    }

    void GameObjectManager::recordDerivedSpawn( GameObject& derived, const Component& spawner, uint64 orderKey )
    {
        derived.setTransient( true );
        State&                state         = *_pState;
        const ComponentHandle spawnerHandle = spawner.getHandle();
        ScopedLock<mutex>     lock{ state._derivedSpawnMutex };
        const auto            found                   = state._mapDerivedSpawn.find( derived.getObjectID() );
        const bool            bIndexed                = found != state._mapDerivedSpawn.end() && found->second._spawner == spawnerHandle; // 같은 주인이 풀에서 다시 꺼냈다
        state._mapDerivedSpawn[derived.getObjectID()] = DerivedSpawnRecord{ derived.getHandle(), spawnerHandle, orderKey };
        if ( bIndexed == false )
            state._mapSpawnerDerived[spawnerHandle.componentID()].push_back( derived.getObjectID() );
        for ( State::RestoredDerivedState& restored : state._listRestoredDerived )
        {
            if ( restored._spawner == spawnerHandle && restored._state._orderKey == orderKey )
                restored._object = derived.getHandle(); // 입히기는 다음 시작 단계 머리다(`dispatchPendingBeginPlay`)
        }
        if ( state._mapDerivedSpawn.size() < state._derivedSpawnCompactThreshold )
            return;
        // 스스로 사라지는 파생(투사체 · 조각)의 줄이 쌓이지 않게 지워진 것을 덜어 낸다. 지울 때 빼지 않는 까닭은 병렬 틱의 지우기가 저장소 잠금 밖에서 돌기 때문이다.
        vector<uint64> listDead;
        for ( const auto& entry : state._mapDerivedSpawn )
        {
            if ( state._registry.resolveGameObject( entry.second._object ) == nullptr )
                listDead.push_back( entry.first );
        }
        for ( const uint64 objectID : listDead )
        {
            state._mapDerivedSpawn.erase( objectID );
        }
        state._mapSpawnerDerived.clear();
        for ( const auto& entry : state._mapDerivedSpawn )
        {
            state._mapSpawnerDerived[entry.second._spawner.componentID()].push_back( entry.first );
        }
        state._derivedSpawnCompactThreshold = MathUtil::max( State::kMinDerivedSpawnCompactThreshold, state._mapDerivedSpawn.size() * 2 );
    }

    void GameObjectManager::collectDerivedSpawnsOf( const Component& spawner, vector<DerivedSpawnRecord>& outListRecord ) const
    {
        outListRecord.clear();
        const State&          state         = *_pState;
        const ComponentHandle spawnerHandle = spawner.getHandle();
        {
            ScopedLock<mutex> lock{ state._derivedSpawnMutex };
            const auto        found = state._mapSpawnerDerived.find( spawnerHandle.componentID() );
            if ( found == state._mapSpawnerDerived.end() )
                return;
            for ( const uint64 objectID : found->second )
            {
                const auto record = state._mapDerivedSpawn.find( objectID );
                if ( record == state._mapDerivedSpawn.end() || record->second._spawner != spawnerHandle )
                    continue; // 다른 주인이 다시 꺼냈다
                const GameObject* const pDerived = state._registry.resolveGameObject( record->second._object );
                if ( pDerived != nullptr && pDerived->isPendingDestroy() == false && pDerived->isActive() )
                    outListRecord.push_back( record->second );
            }
        }
        VectorUtil::sort( outListRecord, []( const DerivedSpawnRecord& lhs, const DerivedSpawnRecord& rhs )
        { return lhs._orderKey < rhs._orderKey; } );
    }

    bool GameObjectManager::hasDerivedStateOf( const Component& spawner ) const
    {
        const State&          state         = *_pState;
        const ComponentHandle spawnerHandle = spawner.getHandle();
        ScopedLock<mutex>     lock{ state._derivedSpawnMutex };
        const auto            found = state._mapSpawnerDerived.find( spawnerHandle.componentID() );
        if ( found != state._mapSpawnerDerived.end() && found->second.empty() == false )
            return true;
        for ( const State::RestoredDerivedState& restored : state._listRestoredDerived )
        {
            if ( restored._spawner == spawnerHandle )
                return true;
        }
        return false;
    }

    void GameObjectManager::restoreDerivedStates( const Component& spawner, vector<DerivedBodyState>&& listState )
    {
        State&                state         = *_pState;
        const ComponentHandle spawnerHandle = spawner.getHandle();
        ScopedLock<mutex>     lock{ state._derivedSpawnMutex };
        VectorUtil::removeIf( state._listRestoredDerived, [spawnerHandle]( const State::RestoredDerivedState& restored )
        { return restored._spawner == spawnerHandle; } );
        for ( DerivedBodyState& body : listState )
        {
            State::RestoredDerivedState& restored = state._listRestoredDerived.emplace_back();
            restored._spawner                     = spawnerHandle;
            restored._state                       = std::move( body );
        }
    }

    bool GameObjectManager::hasRestoredDerivedState( const Component& spawner, uint64 orderKey ) const
    {
        const State&          state         = *_pState;
        const ComponentHandle spawnerHandle = spawner.getHandle();
        ScopedLock<mutex>     lock{ state._derivedSpawnMutex };
        for ( const State::RestoredDerivedState& restored : state._listRestoredDerived )
        {
            if ( restored._spawner == spawnerHandle && restored._state._orderKey == orderKey )
                return true;
        }
        return false;
    }

    void GameObjectManager::collectRestoredDerivedStates( const Component& spawner, vector<DerivedBodyState>& outListState ) const
    {
        const State&          state         = *_pState;
        const ComponentHandle spawnerHandle = spawner.getHandle();
        ScopedLock<mutex>     lock{ state._derivedSpawnMutex };
        for ( const State::RestoredDerivedState& restored : state._listRestoredDerived )
        {
            if ( restored._spawner == spawnerHandle )
                outListState.push_back( restored._state );
        }
    }

    void GameObjectManager::collectDerivedSpawns( vector<DerivedSpawnRecord>& outListRecord ) const
    {
        outListRecord.clear();
        const State&      state = *_pState;
        ScopedLock<mutex> lock{ state._derivedSpawnMutex };
        for ( const auto& entry : state._mapDerivedSpawn )
        {
            const GameObject* const pDerived = state._registry.resolveGameObject( entry.second._object );
            const Component* const  pSpawner = pDerived != nullptr ? state._registry.resolveComponent( entry.second._spawner ) : nullptr;
            const bool              bLive    = pDerived != nullptr && pDerived->isPendingDestroy() == false && pDerived->isActive();
            if ( bLive && pSpawner != nullptr && pSpawner->isPendingDestroy() == false )
                outListRecord.push_back( entry.second );
        }
    }

    void GameObjectManager::queueBeginPlay( ComponentHandle handle )
    {
        _pState->_registry.queueBeginPlay( handle );
    }

    ComponentPoolEntry* GameObjectManager::getOrCreateComponentPoolEntry( const TypeInfo* pTypeInfo, size_t typeSize )
    {
        return _pState->_registry.getOrCreateComponentPoolEntry( pTypeInfo, typeSize );
    }

    void GameObjectManager::registerTypedComponent( Component* pComp )
    {
        _pState->_registry.registerTypedComponent( pComp );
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

    SceneMoveDispatch& GameObjectManager::getMoveDispatch()
    {
        return _pState->_moveDispatch;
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

    const TickRegistry& GameObjectManager::getTickRegistry() const
    {
        return _pState->_tickScheduler.getTickRegistry();
    }

    uint32 GameObjectManager::tickFixedStepGroup( FixedStepGroup group, const FixedStepContext& context, const StructuralFreezeScope& freeze )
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

    void GameObjectManager::notifyTransformDirty()
    {
        _pState->_transformHierarchy.notifyDirty();
    }

    uint64 GameObjectManager::getTransformGeneration() const
    {
        return _pState->_transformHierarchy.getGeneration();
    }

    void GameObjectManager::clear()
    {
        // 프레임 시스템이 먼저다 — 지울 컴포넌트를 가리킬 수 있다. 컴포넌트의 해제는 시스템이 없으면 할 일이 없다.
        _listFrameSystem.clear();
        _listRetiredFrameSystem.clear();
        // 저장소가 오브젝트를 지우기 전에 미룬 일 · 루트 목록을 버린다 — 지울 오브젝트를 가리킨다.
        _structuralChangeBuffer.clear();
        _pState->_transformHierarchy.clear();
        _pState->_registry.clear();
        _pState->_tickScheduler.getTickRegistry().clear();
        markTickStagesDirty();
        {
            ScopedLock<mutex> lock{ _pState->_derivedSpawnMutex };
            _pState->_listRestoredDerived.clear(); // 읽은 몸 상태의 주인이 지워졌다 — 다음 복원이 새로 둔다
        }
        // 컴포넌트가 바디 · 등록을 놓았다 — 서비스가 남은 것을 버린다(물리는 빈 씬과 쌓인 시간을 버리고 다음 씬은 처음 쓸 때 새로 만든다).
        for ( SceneSubsystemEntry& entry : _pState->_listSceneSubsystem )
        {
            entry._pService->onSceneCleared();
        }
    }

    void GameObjectManager::notifySceneLoading( const string_view sourcePath )
    {
        for ( SceneSubsystemEntry& entry : _pState->_listSceneSubsystem )
        {
            entry._pService->onSceneLoading( sourcePath );
        }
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
        IDebugDrawQueue* const pDebugDraw = engine::findSubsystem<IDebugDrawQueue>();
        if ( pDebugDraw != nullptr )
            pDebugDraw->shiftOrigin( delta );
        for ( SceneSubsystemEntry& entry : _pState->_listSceneSubsystem )
        {
            entry._pService->onWorldOriginShifted( delta );
        }
        vector<GameObject*> listObject;
        _pState->_registry.getAllGameObjects( listObject );
        for ( const GameObject* pObject : listObject )
        {
            if ( pObject == nullptr || pObject->isPendingDestroy() )
                continue;
            for ( Component* pComponent : pObject->getComponents() )
            {
                if ( pComponent != nullptr && pComponent->isPendingDestroy() == false )
                    pComponent->onWorldOriginShifted( delta );
            }
        }
    }

    void GameObjectManager::applyPreviewPolicy( const ScenePreviewPolicy& policy )
    {
        for ( SceneSubsystemEntry& entry : _pState->_listSceneSubsystem )
        {
            entry._pService->applyPreviewPolicy( policy );
        }
    }

    void GameObjectManager::collectSubsystemLights( const SceneLightPhase phase, vector<GPULight>& inoutList ) const
    {
        for ( const SceneSubsystemEntry& entry : _pState->_listSceneSubsystem )
        {
            entry._pService->contributeLights( phase, inoutList );
        }
    }

    void GameObjectManager::collectServiceParticles( ISceneParticleSink& sink ) const
    {
        for ( const SceneSubsystemEntry& entry : _pState->_listSceneSubsystem )
        {
            entry._pService->contributeParticles( sink );
        }
    }

    void GameObjectManager::collectSimulationStateEntries( vector<SubsystemSimulationEntry>& outListEntry ) const
    {
        outListEntry.clear();
        outListEntry.reserve( _pState->_listSceneSubsystem.size() );
        for ( const SceneSubsystemEntry& entry : _pState->_listSceneSubsystem )
        {
            outListEntry.push_back( SubsystemSimulationEntry{ entry._pService, entry._pService->getSimulationState() } );
        }
    }

    bool GameObjectManager::writeSimulationState( vector<uint8>& outBytes ) const
    {
        vector<SubsystemSimulationEntry> listEntry;
        collectSimulationStateEntries( listEntry );
        return SubsystemSimulationChunks::write( listEntry, outBytes );
    }

    bool GameObjectManager::restoreSimulationState( span<const uint8> bytes, const SubsystemSimulationRestoreContext& context )
    {
        vector<SubsystemSimulationEntry> listEntry;
        collectSimulationStateEntries( listEntry );
        return SubsystemSimulationChunks::restore( bytes, listEntry, context );
    }

    ISceneFrameSystem* GameObjectManager::findFrameSystem( const hashed_string& key ) const
    {
        for ( const FrameSystemEntry& entry : _listFrameSystem )
        {
            if ( entry._pSystem != nullptr && entry._key == key )
                return entry._pSystem.get();
        }
        return nullptr;
    }

    bool GameObjectManager::addFrameSystem( const hashed_string& key, unique_ptr<ISceneFrameSystem> pSystem )
    {
        if ( pSystem == nullptr || findFrameSystem( key ) != nullptr )
            return false;
        // 붙인 순서가 실행 순서다 — 이미 붙은 시스템이 이번 프레임의 값을 보아야 하는 종류를 새 시스템이 쓰면, 쓰는 쪽이 읽는 쪽 뒤에 서게 되므로 붙이지 않는다.
        // 워커에서 돌 시스템은 오브젝트 · 컴포넌트를 만들거나 지울 수 없다(생성 · 파괴는 게임 스레드 전용이다) — 구조를 쓰는 시스템이 병렬 안전을 선언하면 모순이라 붙이지 않는다.
        const SceneFrameAccess newAccess = pSystem->getFrameAccess();
        if ( pSystem->findParallelSystem() != nullptr && newAccess._writes.contains( SceneDataKind::Structure ) )
        {
            SW_LOG_ERROR_ID( "FrameSystem.ParallelStructure", "Frame system '%#' is rejected: it declares itself lane-safe (worker thread) but writes Structure", key.c_str() );
            return false;
        }
        const SceneDataKindSet newWrites = pSystem->getFrameAccess()._writes;
        for ( const FrameSystemEntry& entry : _listFrameSystem )
        {
            if ( entry._pSystem == nullptr )
                continue;
            const SceneDataKind conflictKind = entry._pSystem->getFrameAccess()._reads.intersect( newWrites ).getFirstKind();
            if ( conflictKind == SceneDataKind::Count )
                continue;
            SW_LOG_ERROR_ID( "FrameSystem.AccessOrder", "Frame system '%#' is rejected: it writes %# but the attached system '%#' reads it and would run first (attach the writer before the reader)",
                             key.c_str(), getEnumName( conflictKind ), entry._key.c_str() );
            return false;
        }
        _listFrameSystem.push_back( FrameSystemEntry{ key, std::move( pSystem ), FrameProfilerSubsystem::registerEngineNamedScope( "GT.Scene.frameSystem.", key.c_str(), nullptr, __func__, __FILE__, __LINE__ ) } );
        return true;
    }

    ISceneFrameSystem& GameObjectManager::attachFrameSystem( const hashed_string& key, unique_ptr<ISceneFrameSystem> pSystem )
    {
        if ( addFrameSystem( key, std::move( pSystem ) ) == false )
            reportFatalError( "Frame system '%#' could not be attached (duplicate key, null, or access order conflict - see the error above)", key.c_str() );
        return *_listFrameSystem.back()._pSystem; // 붙인 것은 끝에 선다
    }

    void GameObjectManager::removeFrameSystem( const hashed_string& key )
    {
        for ( auto it = _listFrameSystem.begin(); it != _listFrameSystem.end(); ++it )
        {
            if ( it->_pSystem == nullptr || it->_key != key )
                continue;
            // 도는 중이면 객체는 단계가 끝날 때까지 살려 두고 빈 칸만 남긴다(지금 도는 시스템일 수 있고, 지우면 뒤 칸의 자리가 당겨진다).
            if ( _bRunningFrameSystems )
            {
                _listRetiredFrameSystem.push_back( std::move( it->_pSystem ) );
                it->_key = hashed_string{};
            }
            else
            {
                _listFrameSystem.erase( it );
            }
            return;
        }
    }

    Component* GameObjectManager::addComponentByName( GameObject* pGameObject, hashed_string typeName, bool bLogWarning )
    {
        if ( pGameObject == nullptr )
            return nullptr;
        if ( engine::isEveryEngineSubsystemBound() == false )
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
        if ( engine::isEveryEngineSubsystemBound() == false )
            return listName;
        engine::getSubsystem<TypeRegistry>().forEachType( [&listName]( const TypeInfo& info )
        {
            if ( info._addComponent != nullptr )
                listName.push_back( info._name );
        } );
        return listName;
    }

    bool GameObjectManager::isComponentOfType( const Component& component, const TypeInfo* pToType )
    {
        return isTypeDerivedFrom( component.findCachedTypeInfo(), pToType );
    }

    TypedHandleResult GameObjectManager::resolveTypedHandleResult( ComponentHandle handle, const TypeInfo* pToType ) const
    {
        if ( handle.isValid() == false )
            return TypedHandleResult::Success;
        const utf8*      pExpected  = pToType != nullptr ? pToType->_fullyQualifiedName.c_str() : "(no type)";
        const Component* pComponent = _pState->_registry.resolveComponent( handle );
        if ( pComponent == nullptr )
        {
            SW_LOG_ERROR_ID( "GameObjectManager.TypedHandleCouldNot", "Typed handle to '%#' could not be made: component %#:%# does not exist (destroyed or pending destroy)", pExpected, handle.objectID(),
                             handle.componentID() );
            return TypedHandleResult::TargetMissing;
        }
        if ( isComponentOfType( *pComponent, pToType ) == false )
        {
            const TypeInfo* pActual = pComponent->findCachedTypeInfo();
            SW_LOG_ERROR_ID( "GameObjectManager.TypedHandleCouldNot2", "Typed handle to '%#' could not be made: component %#:%# is a '%#'", pExpected, handle.objectID(), handle.componentID(),
                             pActual != nullptr ? pActual->_fullyQualifiedName.c_str() : "(type unloaded)" );
            return TypedHandleResult::TypeMismatch;
        }
        return TypedHandleResult::Success;
    }

    void GameObjectManager::reportTypedResolveMismatch( ComponentHandle handle, const Component& found, const TypeInfo* pToType ) const
    {
        // 핸들이 가리키던 id 를 다른 타입이 받았다. 타입 핸들의 전제(한 핸들의 대상 타입은 바뀌지 않는다)가 깨졌으므로 결함이다.
        const TypeInfo* pActual = found.findCachedTypeInfo();
        SW_LOG_ERROR_ID( "GameObjectManager.TypedHandleExpectedBut", "Typed handle %#:%# expected '%#' but resolved to a '%#' - returning nothing", handle.objectID(), handle.componentID(),
                         pToType != nullptr ? pToType->_fullyQualifiedName.c_str() : "(no type)", pActual != nullptr ? pActual->_fullyQualifiedName.c_str() : "(type unloaded)" );
        SW_ASSERT( false && "typed component handle resolved to another type" );
    }

    void GameObjectManager::update( float32 deltaTime )
    {
        ++_updateCount;
        if ( deltaTime > 0.0f )
            ++_runningUpdateCount;
        // 순서는 `SceneFrameStep` 의 열거자 순서이고, 표가 어긋나면 아래 static_assert 가 막는다.
        static constexpr SceneFrameStepBody kArrFrameStepBody[] = {
            {   SceneFrameStep::MainThreadTasks,    &GameObjectManager::runFrameStepMainThreadTasks},
            {           SceneFrameStep::Destroy,            &GameObjectManager::runFrameStepDestroy},
            {             SceneFrameStep::Merge,              &GameObjectManager::runFrameStepMerge},
            {         SceneFrameStep::BeginPlay,          &GameObjectManager::runFrameStepBeginPlay},
            {      SceneFrameStep::AssetArrival,       &GameObjectManager::runFrameStepAssetArrival},
            {      SceneFrameStep::FrameSystems,       &GameObjectManager::runFrameStepFrameSystems},
            {    SceneFrameStep::TickPrePhysics,     &GameObjectManager::runFrameStepTickPrePhysics},
            {   SceneFrameStep::ApplyPrePhysics,    &GameObjectManager::runFrameStepApplyPrePhysics},
            {        SceneFrameStep::Navigation,         &GameObjectManager::runFrameStepNavigation},
            {         SceneFrameStep::Animation,          &GameObjectManager::runFrameStepAnimation},
            {SceneFrameStep::FlushPostAnimation, &GameObjectManager::runFrameStepFlushPostAnimation},
            {           SceneFrameStep::Physics,            &GameObjectManager::runFrameStepPhysics},
            {  SceneFrameStep::FlushPostPhysics,   &GameObjectManager::runFrameStepFlushPostPhysics},
            {      SceneFrameStep::SpatialIndex,       &GameObjectManager::runFrameStepSpatialIndex},
            {   SceneFrameStep::TickPostPhysics,    &GameObjectManager::runFrameStepTickPostPhysics},
            {  SceneFrameStep::ApplyPostPhysics,   &GameObjectManager::runFrameStepApplyPostPhysics},
            {          SceneFrameStep::FlushEnd,           &GameObjectManager::runFrameStepFlushEnd},
            {       SceneFrameStep::DestroyPost,        &GameObjectManager::runFrameStepDestroyPost},
        };
        static_assert( isFrameStepTableInOrder( kArrFrameStepBody ), "kArrFrameStepBody must hold one body per SceneFrameStep in enumerator order" );
        // 단계마다 본문 뒤에 그 단계에 등록한 씬 서브시스템을 부른다. 본문이 부르게 두면 부르지 않는 단계에 등록한 서비스가 조용히 돌지 않는다.
        // 본문 앞에는 이 단계에서 마치기로 한 서비스의 프레임 일을 마친다(워커 일 결과를 쓴다). 본문(트랜스폼 펼치기 등)이 그 결과를 본다.
        for ( const SceneFrameStepBody& body : kArrFrameStepBody )
        {
            completeSceneSubsystemJobs( body._step );
            ( this->*body._pfnRun )( deltaTime );
            updateSceneSubsystems( body._step, deltaTime );
        }
    }

    void GameObjectManager::runFrameStepMainThreadTasks( float32 /*deltaTime*/ )
    {
        if ( engine::isEveryEngineSubsystemBound() )
            engine::getSubsystem<TaskSubsystem>().dispatchMainThreadTasks();
    }

    void GameObjectManager::runFrameStepDestroy( float32 /*deltaTime*/ )
    {
        SW_PROFILE_SCOPE( "GT.Scene.tick.destroy" );
        processDeferredDestruction();
        _pState->_tagIndex.releaseRetiredSnapshots(); // 틱이 없는 자리 — 옛 태그 스냅샷을 읽는 질의가 없다
    }

    void GameObjectManager::runFrameStepMerge( float32 /*deltaTime*/ )
    {
        SW_PROFILE_SCOPE( "GT.Scene.tick.merge" );
        mergePendingAdds();
    }

    void GameObjectManager::runFrameStepBeginPlay( float32 /*deltaTime*/ )
    {
        SW_PROFILE_SCOPE( "GT.Scene.tick.beginPlay" );
        dispatchPendingBeginPlay();
    }

    void GameObjectManager::runFrameStepAssetArrival( float32 deltaTime )
    {
        if ( _pState->_primitiveRegistry.countAssetWaiters() == 0 )
            return;
        SW_PROFILE_SCOPE( "GT.Scene.tick.assetArrival" );
        _pState->_primitiveRegistry.updateAssetWaiters( deltaTime );
    }

    void GameObjectManager::runFrameStepFrameSystems( float32 deltaTime )
    {
        if ( _listFrameSystem.empty() )
            return;
        SW_PROFILE_SCOPE( "GT.Scene.tick.frameSystems" );
        // 시스템은 컴포넌트 날 포인터를 든 채 게임 코드를 부를 수 있다. 그 안의 컴포넌트 제거는 고정 스텝 · 물리 사건과 같이 파괴 단계까지 미룬다.
        const StructuralFreezeScope freeze = freezeComponentDestroy();
        // 시스템이 시스템을 붙이거나 뗄 수 있다 — 붙인 것은 다음 프레임부터(개수를 먼저 센다), 뗀 것은 빈 칸으로 남았다가 끝에 걷힌다.
        _bRunningFrameSystems = SW_TRUE;
        const size_t count    = _listFrameSystem.size();
        // 파도 계획 — 붙인 순서를 지키되 접근이 겹치지 않는 시스템끼리 한 파도에 묶는다(`FrameSystemParallelPlan`). 뗀 칸은 빈 접근이라 아무와도 겹치지 않는다.
        // 언리얼 Task Graph 의 선행 있는 태스크, 유니티 Job System 의 JobHandle 의존과 같다. 파도는 차례로 돌고, 같은 파도의 병렬 시스템(`ISceneParallelFrameSystem`)은 `TaskSubsystem` 가 병렬로 돌린다.
        _listFrameAccess.clear();
        for ( size_t systemIndex = 0; systemIndex < count; ++systemIndex )
        {
            const ISceneFrameSystem* pSystem = _listFrameSystem[systemIndex]._pSystem.get();
            _listFrameAccess.push_back( pSystem != nullptr ? pSystem->getFrameAccess() : SceneFrameAccess{} );
        }
        _frameSystemParallelPlan.build( span<const SceneFrameAccess>( _listFrameAccess.data(), _listFrameAccess.size() ) );
        for ( const FrameSystemWave& wave : _frameSystemParallelPlan._listWave )
        {
            _listParallelJob.clear();
            for ( const uint32 systemIndex : wave._listSystem )
            {
                ISceneFrameSystem* pSystem = _listFrameSystem[systemIndex]._pSystem.get();
                if ( pSystem == nullptr )
                    continue;
                // 워커로 보내지 않는 것은 이 스레드가 먼저 돈다 — 같은 파도의 다른 시스템과 접근이 겹치지 않으므로 순서는 결과에 영향이 없다.
                const ProfileScopeID       scopeID         = _listFrameSystem[systemIndex]._scopeID;
                ISceneParallelFrameSystem* pParallelSystem = pSystem->findParallelSystem();
                if ( pParallelSystem != nullptr )
                {
                    _listParallelJob.push_back( FrameSystemParallelEntry{ pParallelSystem, scopeID } );
                }
                else
                {
                    const ScopedFrameProfile systemScope{ scopeID };
                    pSystem->runMain( *this, deltaTime );
                }
            }
            if ( _listParallelJob.empty() )
                continue;
            // 병렬 시스템 하나뿐이면 나눌 일이 없다(`serialThreshold` 2). 본문은 시스템 포인터만 읽는다 — 이 목록은 파도가 끝날 때까지 바뀌지 않는다.
            // 워커는 트랜스폼 캐시를 읽기만 해야 한다 — 더티 노드를 읽으면 `SceneComponent::ensureWorldCache` 가 계층을 합성해 쓰므로, 트랜스폼을 읽는 병렬 시스템이
            // 둘 이상 같이 돌기 전에 게임 스레드가 한 번 펼쳐 둔다(이 파도의 다른 시스템은 선언상 트랜스폼을 쓰지 않는다).
            if ( _listParallelJob.size() >= 2 && hasDirtySceneTransforms() )
            {
                for ( const uint32 systemIndex : wave._listSystem )
                {
                    const SceneFrameAccess& parallelAccess = _listFrameAccess[systemIndex];
                    const bool              bParallel      = _listFrameSystem[systemIndex]._pSystem != nullptr && _listFrameSystem[systemIndex]._pSystem->findParallelSystem() != nullptr;
                    if ( bParallel && ( parallelAccess._reads.contains( SceneDataKind::Transform ) || parallelAccess._readsPrevious.contains( SceneDataKind::Transform ) ) )
                    {
                        flushSceneTransforms();
                        break;
                    }
                }
            }
            FrameSystemParallelJob job{ this, &_structuralChangeBuffer, _listParallelJob.data(), deltaTime };
            engine::parallelFor( static_cast<uint32>( _listParallelJob.size() ), ParallelSchedule::serialBelow( 2 ), SW_DELEGATE_METHOD( ParallelBlockDelegate, &FrameSystemParallelJob::runRange, &job ) );
        }
        _bRunningFrameSystems = SW_FALSE;
        if ( _listRetiredFrameSystem.empty() )
            return;
        size_t keptCount = 0;
        for ( size_t systemIndex = 0; systemIndex < _listFrameSystem.size(); ++systemIndex )
        {
            if ( _listFrameSystem[systemIndex]._pSystem == nullptr )
                continue;
            if ( keptCount != systemIndex )
                _listFrameSystem[keptCount] = std::move( _listFrameSystem[systemIndex] );
            ++keptCount;
        }
        _listFrameSystem.resize( keptCount );
        _listRetiredFrameSystem.clear();
    }

    void GameObjectManager::runFrameStepTickPrePhysics( float32 deltaTime )
    {
        _pState->_tickScheduler.advanceTime( deltaTime ); // 두 틱 단계가 같은 프레임 시간을 본다 — 오브젝트가 없어도 흐른다(주기의 위상이 씬의 시간이다)
        // 오브젝트가 없으면 컴포넌트 틱만 건너뛴다(적용 · 병합 · 파괴는 늘 돈다).
        if ( _pState->_registry.hasMergedObjects() )
            _pState->_tickScheduler.tickPhase( 0, static_cast<uint32>( TickGroup::PostPhysics ) );
    }

    void GameObjectManager::runFrameStepApplyPrePhysics( float32 /*deltaTime*/ )
    {
        _structuralChangeBuffer.flush( *this );
    }

    void GameObjectManager::runFrameStepNavigation( float32 /*deltaTime*/ )
    {
        // 내비게이션(`SceneNavigationSubsystem`)은 이 단계에 등록된 씬 서브시스템다(`update` 가 단계 끝에 부른다). 끝난 타일 재베이크 · 비동기 경로 결과를 끼우고, 군중 진행을 워커에 넘긴다.
        // 군중 결과(자리 · 컨트롤러 속도)는 `FlushPostAnimation` 본문 앞(`completeFrameJob`)에서 쓴다 — 그 사이 애니메이션이 군중과 겹쳐 돈다.
    }

    void GameObjectManager::completeSceneSubsystemJobs( SceneFrameStep step )
    {
        for ( SceneSubsystemEntry& entry : _pState->_listSceneSubsystem )
        {
            if ( entry._pRegistration->_completeStep != step )
                continue;
            const ScopedFrameProfile serviceScope{ entry._completeScopeID };
            const ScopedMemoryTag    serviceMemoryTag{ entry._pService->getSubsystemMemoryTag() };
            entry._pService->completeFrameJob();
        }
    }

    void GameObjectManager::updateSceneSubsystems( SceneFrameStep step, float32 deltaTime )
    {
        for ( SceneSubsystemEntry& entry : _pState->_listSceneSubsystem )
        {
            if ( entry._pRegistration->_frameStep != step )
                continue;
            const ScopedFrameProfile serviceScope{ entry._updateScopeID };
            const ScopedMemoryTag    serviceMemoryTag{ entry._pService->getSubsystemMemoryTag() }; // 서비스가 태그를 적지 않는다(물리 · 내비게이션은 형식이 가린다)
            entry._pService->update( deltaTime );
        }
    }

    void GameObjectManager::runFrameStepAnimation( float32 /*deltaTime*/ )
    {
        // 애니메이션 평가(`AnimationSubsystem`)는 이 단계에 등록된 씬 서브시스템다. 래그돌의 바디 자세는 물리 뒤에 읽혀 다음 포즈에 섞인다.
    }

    void GameObjectManager::runFrameStepFlushPostAnimation( float32 /*deltaTime*/ )
    {
        if ( hasDirtySceneTransforms() )
        {
            SW_PROFILE_SCOPE( "GT.Scene.tick.flushTransformsPost" );
            flushSceneTransforms();
        }
    }

    void GameObjectManager::runFrameStepPhysics( float32 /*deltaTime*/ )
    {
        // 물리 서비스(`ScenePhysicsSubsystem`) — 강체와 2D 콜라이더(센서)가 이 프레임에 적용된 월드 자리로 겹침을 측정한다(고정 스텝 · 보간한 자리를 트랜스폼에 쓰고
        // 접촉 이벤트를 나눠 준다). 단계 끝에 부르고, 끈 씬(`setPhysicsStepEnabled( false )`)은 서비스가 건너뛴다. 이벤트 처리가 지운 것은 마지막 단계가 놓는다.
    }

    void GameObjectManager::runFrameStepFlushPostPhysics( float32 /*deltaTime*/ )
    {
        // 물리가 쓴 자리가 이번 프레임의 그림과 PostPhysics 틱에 들게 바로 펼친다.
        if ( hasDirtySceneTransforms() )
            flushSceneTransforms();
    }

    void GameObjectManager::runFrameStepSpatialIndex( float32 /*deltaTime*/ )
    {
        // 공간 색인(`SceneSpatialGridSubsystem`)은 이 단계에 등록된 씬 서브시스템다. 단계를 따로 둔 것은 같은 단계 안의 서비스 순서(의존)가 아니라 표가 접촉 처리(`ScenePhysicsEventsSubsystem`) 뒤를 정하게 하려는 것이다.
    }

    void GameObjectManager::runFrameStepTickPostPhysics( float32 /*deltaTime*/ )
    {
        if ( _pState->_registry.hasMergedObjects() )
            _pState->_tickScheduler.tickPhase( static_cast<uint32>( TickGroup::PostPhysics ), TickRegistry::kGroupCount );
    }

    void GameObjectManager::runFrameStepApplyPostPhysics( float32 /*deltaTime*/ )
    {
        _structuralChangeBuffer.flush( *this );
    }

    void GameObjectManager::runFrameStepFlushEnd( float32 /*deltaTime*/ )
    {
        if ( hasDirtySceneTransforms() )
        {
            SW_PROFILE_SCOPE( "GT.Scene.tick.flushTransformsEnd" );
            flushSceneTransforms();
        }
    }

    void GameObjectManager::runFrameStepDestroyPost( float32 /*deltaTime*/ )
    {
        SW_PROFILE_SCOPE( "GT.Scene.tick.destroyPost" );
        processDeferredDestruction();
        // 놓은 오브젝트의 기록을 거두는 서비스(`PrefabInstanceRegistrySubsystem`)가 이 본문 뒤에 돈다 — 파괴를 처리한 뒤라야 무엇이 없어졌는지 안다.
    }

    uint32 GameObjectManager::applyTransformBatch( const SceneTransformWrite* pWrite, uint32 count )
    {
        return _pState->_transformHierarchy.applyBatch( *this, pWrite, count );
    }

    void GameObjectManager::queueTransformWrite( const SceneTransformWrite& write )
    {
        // 순서 키는 이 쓰기를 낸 틱의 주인 오브젝트다 — 여러 오브젝트의 틱이 한 컴포넌트에 쓰면 id 가 큰 쪽이 이긴다. 같은 주인의 건끼리는 디스패치 순번이 선후다.
        const TickThreadState& threadState = StructuralChangeBuffer::getThreadState();
        const uint64           writerID    = ( threadState._pTickWriter != nullptr ) ? threadState._pTickWriter->getObjectID() : 0;
        if ( _pState->_transformHierarchy.queueWriteParallel( write, writerID, threadState._dispatchOrdinal ) )
            return;

        // 이 스레드가 스크래치 슬롯을 받지 못했다(도우미 칸이 다 찬 드문 경우). 계층 변경과 같은 지연 경로로 가서, 틱 뒤에 한 건짜리 배치로 적용한다.
        // 그 건이 단계 끝에 적용되므로, 뒤에 부른 쓰기가 스테이지 경계에서 먼저 적용되어 이 건에 지지 않게 계층 변경으로 센다.
        deferHierarchyChange( [this, write]()
        {
            _pState->_transformHierarchy.applyBatch( *this, &write, 1 );
        } );
    }

    void GameObjectManager::registerRootSceneComponent( SceneComponent* pComp )
    {
        _pState->_transformHierarchy.registerRoot( pComp );
    }

    void GameObjectManager::unregisterRootSceneComponent( SceneComponent* pComp )
    {
        _pState->_transformHierarchy.unregisterRoot( pComp );
    }

    void GameObjectManager::registerComponent( Component& comp )
    {
        if ( _bTransient == SW_TRUE )
            return; // 씬 밖 오브젝트는 게임에 들지 않는다 — 훅이 없다
        if ( _deferredRegistrationDepth != 0 )
        {
            _listDeferredRegister.push_back( comp.getHandle() );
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
        if ( _deferredRegistrationDepth != 0 )
        {
            comp.markPostLoadPending();
            _listDeferredPostLoad.push_back( comp.getHandle() );
            return;
        }
        SW_ASSERT( _bBuiltOnWorker == SW_FALSE || TaskSubsystem::isOnPoolWorkerThread() == false ); // `registerComponent` 와 같은 규칙
        comp.dispatchPostLoad();
    }

    void GameObjectManager::swapDeferredRegistration( vector<ComponentHandle>& inoutRegister, vector<ComponentHandle>& inoutPostLoad )
    {
        SW_ASSERT( _deferredRegistrationDepth != 0 );
        _listDeferredRegister.swap( inoutRegister );
        _listDeferredPostLoad.swap( inoutPostLoad );
    }

    void GameObjectManager::appendDeferredRegistration( const vector<ComponentHandle>& listRegister, const vector<ComponentHandle>& listPostLoad )
    {
        SW_ASSERT( _deferredRegistrationDepth != 0 );
        _listDeferredRegister.insert( _listDeferredRegister.end(), listRegister.begin(), listRegister.end() );
        _listDeferredPostLoad.insert( _listDeferredPostLoad.end(), listPostLoad.begin(), listPostLoad.end() );
    }

    void GameObjectManager::stageGameObjects( span<const uint64> listObjectID )
    {
        _pState->_registry.stageGameObjects( listObjectID );
    }

    void GameObjectManager::releaseStagedGameObjects( span<const uint64> listObjectID )
    {
        vector<GameObject*> listUnstaged;
        _pState->_registry.releaseStagedGameObjects( listObjectID, listUnstaged );
        // 드러난 컴포넌트로 틱 항목을 다시 만든다 — 숨어 있는 동안 만든 항목에는 빠져 있다.
        for ( GameObject* pTarget : listUnstaged )
        {
            pTarget->markTickOrderDirty();
        }
    }

    void GameObjectManager::endDeferredRegistration()
    {
        SW_ASSERT( _deferredRegistrationDepth != 0 );
        if ( --_deferredRegistrationDepth != 0 )
            return;
        (void)processQueuedRegistration( 0 );
    }

    bool GameObjectManager::processDeferredRegistration( uint32 maxCount )
    {
        SW_ASSERT( _deferredRegistrationDepth == 1 );
        --_deferredRegistrationDepth; // 훅이 만든 컴포넌트는 미루지 않고 바로 등록한다(한 번에 부를 때와 같다)
        const bool bDone = processQueuedRegistration( maxCount );
        if ( bDone == false )
            ++_deferredRegistrationDepth;
        return bDone;
    }

    bool GameObjectManager::processQueuedRegistration( uint32 maxCount )
    {
        // 묶음을 꺼내 들고 부른다 — 훅이 프리팹을 지으면 이 함수가 다시 불리는데, 그 안쪽 미루기는 제 묶음만 끝내야 한다.
        DeferredRegistrationBatch batch = std::move( _pollBatch );
        _pollBatch                      = DeferredRegistrationBatch{};
        batch._listRegister.insert( batch._listRegister.end(), _listDeferredRegister.begin(), _listDeferredRegister.end() );
        batch._listPostLoad.insert( batch._listPostLoad.end(), _listDeferredPostLoad.begin(), _listDeferredPostLoad.end() );
        _listDeferredRegister.clear();
        _listDeferredPostLoad.clear();
        if ( batch.poll( *this, maxCount ) )
            return true;
        _pollBatch = std::move( batch );
        return false;
    }

    bool GameObjectManager::DeferredRegistrationBatch::poll( GameObjectManager& manager, uint32 maxCount )
    {
        // 등록을 모두 끝낸 뒤 로드 뒤 처리를 부른다 — 바로 붙이던 때와 같이 `onPostLoad` 가 같은 배치의 다른 컴포넌트가 등록된 뒤를 본다.
        uint32 calledCount = 0;
        while ( _registerCursor < _listRegister.size() )
        {
            if ( maxCount != 0 && calledCount == maxCount )
                return false;
            Component* pComp = manager.resolveComponent( _listRegister[_registerCursor++] );
            if ( pComp != nullptr && pComp->isPendingDestroy() == false ) // 받기 전에 파괴가 정해졌다 — 등록하지 않으므로 해체도 해제를 부르지 않는다
                pComp->dispatchRegister( manager );
            ++calledCount;
        }
        while ( _postLoadCursor < _listPostLoad.size() )
        {
            if ( maxCount != 0 && calledCount == maxCount )
                return false;
            Component* pComp = manager.resolveComponent( _listPostLoad[_postLoadCursor++] );
            if ( pComp != nullptr && pComp->isPendingDestroy() == false )
                pComp->dispatchPostLoad();
            ++calledCount;
        }
        return true;
    }
} // namespace sw
