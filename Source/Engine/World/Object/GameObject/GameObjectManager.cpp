/**
 * @file GameObjectManager.cpp
 * @brief GameObjectManager 의 소유 · 비우기, 이름으로 컴포넌트 만들기, 프레임 경로(tick 의 단계 · 물리 · 트랜스폼 전달)입니다. 저장소는 `GameObjectRegistry`, 디스패치는 `SceneTickScheduler` 입니다.
 */
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObjectManager.inl"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/unordered_map.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/SceneIterationKey.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Diagnostics/Profiling/ProfileStatGroup.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Rendering/Graphics/DebugDraw/IDebugDrawQueue.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/IDestroyHandler.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneLinkTransform.h"
#include "Engine/World/Object/Component/SceneMoveQueue.h"
#include "Engine/World/Object/Component/SceneTransformHierarchy.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectRegistry.h"
#include "Engine/World/Object/GameObject/ObjectIDAllocatorSubsystem.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Object/GameObject/SpawnedChildRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SubsystemSimulationChunks.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"
#include "Engine/World/Object/GameObject/Tick/ISceneFrameSystem.h"
#include "Engine/World/Object/GameObject/Tick/SceneFrameSystemList.h"
#include "Engine/World/Object/GameObject/Tick/SceneTickScheduler.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        constexpr bool intersects( const SceneDataTypeSet& left, const SceneDataTypeSet& right )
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
        : SceneJobContext{ *self._pOwnerManager, self._pOwnerManager->_structuralChangeBuffer, deltaTime } // 디스패치 안이라 getMutableManager(틱 단언)를 지나지 않는다
        , _pSelf{ &self }
        , _pSceneManager{ self._pOwnerManager }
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

    /**
     * @brief 이 매니저가 만든 씬 서브시스템과 그 범위입니다 — 만들기 · 의존 순서 · 단계마다의 갱신 · 프레임 일의 대기와 마침을 맡습니다.
     * @details 코어는 서비스 타입을 모르고 등록 줄(`SceneSubsystemRegistration`)만 본다(언리얼 `FSubsystemCollection` 자리).
     */
    class SceneSubsystemList
    {
    public:
        explicit SceneSubsystemList( const ISubsystemLocator* pEngineScope );

        /** @brief 등록된 서비스를 모두 만들어 의존 순서로 세웁니다. 서비스가 생성자에서 매니저를 읽으므로 매니저의 다른 부품이 선 뒤에 부릅니다. */
        void create( GameObjectManager& manager );
        /** @brief 등록 줄의 단계가 @p step 인 서비스를 의존 순서로 갱신합니다. `update` 가 모든 단계 끝에 부른다 — 본문은 부르지 않는다. */
        void update( SceneFrameStep step, GameSeconds deltaTime );
        /** @brief 등록 줄의 마치는 단계가 @p step 인 서비스의 프레임 일을 모두 기다린 뒤 마칩니다(`completeFrameJob`). `update` 가 모든 단계 본문 앞에 부른다. */
        void completeJobs( SceneFrameStep step );
        /** @brief 넘긴 프레임 일을 모두 기다립니다(결과는 남긴다). 컴포넌트를 틱 밖에서 지우기 앞(씬 비우기 · 모듈 내림)에 부른다. */
        void waitJobs();

        /** @brief 서비스마다 의존 순서로 @p func( ISceneSubsystem& ) 를 부릅니다. */
        template <typename TFunc>
        void forEach( TFunc&& func ) const
        {
            for ( const Entry& entry : _listEntry )
            {
                func( *entry._pService );
            }
        }
        const SubsystemCollection& getScope() const { return _scope; }

    private:
        struct Entry
        {
            const SceneSubsystemRegistration* _pRegistration;
            ISceneSubsystem*                  _pService;
            ProfileScopeID                    _updateScopeID;   ///< `update` 구간(`GT.Scene.service.<이름>`) — 서비스 이름으로 만들 때 한 번 받는다
            ProfileScopeID                    _completeScopeID; ///< `completeFrameJob` 구간(`GT.Scene.serviceJob.<이름>`)
        };
        /**
         * @brief 프레임 일의 등록 줄이 맞는지 봅니다(만들 때 한 번) — 다음 프레임에 마치는 일(마치는 단계가 넘기는 단계 이하)은 씬 접근 선언이 비었는가, 사이가 겹치는 두 서비스의 일이 겹치는 접근을 선언하지 않았는가.
         * @details 어긋나면 오류로 남긴다. 서비스는 그대로 만든다 — 등록 줄은 정적 데이터라 고칠 곳은 그 줄이고, 이 검사는 그 줄을 쓴 사람이 첫 실행에서 보게 하는 자리다.
         */
        void validateJobs() const;

    private:
        SubsystemCollection _scope;     ///< 기능 서비스(물리 · 오디오 · 내비게이션 …)를 소유한다. 부모는 엔진 범위
        vector<Entry>       _listEntry; ///< 범위의 초기화 순서
    };

    /** @brief 이번 프레임의 화면 뷰 · 곧 볼 카메라 · 틱 전에 뜬 시점입니다. 카메라는 핸들로만 들고, 푸는 것은 매니저가 한다. */
    class SceneViewSet
    {
    public:
        SceneViewSet();

        /** @brief `GameObjectManager::collectFrameViews` 의 본문입니다. */
        void collect( const CameraComponent* pPrimary, const CameraRegistry& registry );
        /** @brief 시점을 떠 둡니다 — 화면 카메라 @p pFrameCamera, 없으면 게임 카메라, 그것도 없으면 등록된 첫 카메라. 게임 스레드, 틱 전. */
        void               capturePose( const CameraComponent* pFrameCamera, const CameraRegistry& registry );
        [[nodiscard]] bool tryGetPose( float3& outPosition, float3& outForward ) const;
        void               setPending( ComponentHandle camera ) { _pendingCamera = camera; }
        ComponentHandle    getPending() const { return _pendingCamera; }
        uint32             getCount() const { return static_cast<uint32>( _listCamera.size() ); }
        /** @brief @p index 번째 화면 뷰의 카메라입니다. 범위 밖이면 빈 핸들입니다. */
        ComponentHandle getCamera( uint32 index ) const { return index < _listCamera.size() ? _listCamera[index] : ComponentHandle{}; }

    private:
        vector<ComponentHandle> _listCamera;    ///< 화면 뷰 카메라. 첫 칸이 주 화면
        ComponentHandle         _pendingCamera; ///< 곧 볼 카메라. 없으면 빈 핸들
        float3                  _position;      ///< `capturePose` 가 뜬 시점
        float3                  _forward;
        uint8                   _bHasPose : 1; ///< 시점이 채워졌다
    };

    /** @brief 미룬 컴포넌트 등록 · 로드 뒤 처리의 줄입니다(붙은 순서). 핸들만 든다 — 훅을 부르는 것은 매니저다(`GameObjectManager::processQueuedRegistration`). */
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

    private:
        uint32                  _depth;
        vector<ComponentHandle> _listRegister;
        vector<ComponentHandle> _listPostLoad;
        Batch                   _pollBatch; ///< 나눠 부르는 중인 묶음. 비어 있으면 나누는 중이 아니다
    };

    /**
     * @brief 매니저가 드는 씬 부품입니다(`GameObjectManager::_pState`). 선언 순서가 생성 순서다 — 틱 스케줄러가 계층 · 프리미티브 레지스트리를,
     *        저장소가 틱 스케줄러를 참조하므로 그 뒤에 선다. 소멸은 역순이라 씬 범위(서비스)가 저장소보다 먼저 사라진다.
     */
    struct GameObjectManager::State
    {
        SceneTimeClocks         _timeClocks;  ///< 씬의 시계 트리(`getTimeClocks`). 컴포넌트가 정지 구독을 쥐므로 맨 앞에 둔다(가장 늦게 사라진다)
        WorldOrigin             _worldOrigin; ///< 오브젝트 자리가 기준한 월드 원점(`getWorldOrigin`)
        SceneTransformHierarchy _transformHierarchy;
        SceneMoveQueue          _moveDispatch; ///< 구독자(씬 서브시스템)보다 먼저 서고 나중에 내려간다
        PrimitiveRegistry       _primitiveRegistry;
        CameraRegistry          _cameraRegistry;
        TagIndex                _tagIndex;
        SceneTickScheduler      _tickScheduler;
        /** @brief 타입별 컴포넌트 레지스트리입니다(빛 포함). */
        ComponentRegistry _componentRegistry;
        /** @brief 오브젝트 저장소(생성 · 이름 · id 표 · 조회 · 지연 파괴 · 컴포넌트 풀 · 시작 줄)입니다. 게임이 부르는 API 는 매니저의 전달 함수입니다. */
        GameObjectRegistry _registry;
#if defined( SW_DO_CHECKS )
        vector<ObjectPoolUsage> _listExternalPool{}; ///< `recordExternalPool` 이 적은 풀
        uint64                  _lastExternalPoolKey{ 0 };
#endif
        SceneSubsystemList        _sceneSubsystems;       ///< 기능 서비스. 저장소보다 먼저 내려간다
        SceneViewSet              _views;                 ///< 화면 뷰 · 시점(`collectFrameViews` · `tryGetViewPose`)
        DeferredRegistrationQueue _deferredRegistrations; ///< 미룬 등록 · 로드 뒤 처리(`beginDeferredRegistration`)
        /** @brief 파생 장부(누가 · 어떤 열쇠로 세웠나)와 읽고 아직 입히지 않은 파생 몸 상태입니다. */
        SpawnedChildRegistry _derivedSpawns;
        /** @brief `FrameSystems` 단계가 붙인 순서대로 부르는 시스템입니다. 마지막 칸이라 오브젝트 저장소보다 먼저 내려간다(시스템이 컴포넌트를 가리킬 수 있다). */
        SceneFrameSystemList _frameSystems;
        /** @brief 지연 파괴가 놓은 오브젝트 id 입니다(`processDeferredDestruction` 이 알린 뒤 비운다 — 용량은 남겨 프레임마다 할당하지 않는다). */
        vector<uint64> _listDestroyedObjectID;
        /** @brief 남긴 컴포넌트 참조의 키 해시 → 키 글입니다(`rememberComponentKey`). */
        unordered_map<uint64, string> _mapComponentKey;

        State( GameObjectManager& manager, StructuralChangeBuffer& structuralChangeBuffer, ObjectIDAllocatorSubsystem& objectIDAllocator, const SceneEngineSubsystems& services )
            : _timeClocks{}
            , _worldOrigin{}
            , _transformHierarchy{}
            , _moveDispatch{}
            , _primitiveRegistry{}
            , _cameraRegistry{ _componentRegistry } // 참조만 쥔다 — 타입별 레지스트리는 바로 아래 칸에서 선다
            , _tagIndex{}
            , _tickScheduler{ manager, _transformHierarchy, _primitiveRegistry, structuralChangeBuffer }
            , _componentRegistry{}
            , _registry{ manager, _tickScheduler, structuralChangeBuffer, objectIDAllocator }
            , _sceneSubsystems{ services._pEngineSubsystems }
            , _views{}
            , _deferredRegistrations{}
            , _derivedSpawns{ _registry }
            , _frameSystems{}
            , _listDestroyedObjectID{}
            , _mapComponentKey{}
        {
        }

        /** @brief 저장소가 `_listDestroyedObjectID` 에 모은 놓은 오브젝트를 장부와 서비스에 알리고 목록을 비웁니다. 지연 파괴를 부르는 길마다 끝에 부른다. */
        void notifyObjectsDestroyed()
        {
            if ( _listDestroyedObjectID.empty() )
                return;
            // 놓은 뒤에 알린다(저장소 잠금 밖) — 받는 쪽은 id 로 찾으면 이미 없고, 제 잠금을 잡아도 된다(언리얼 `UWorld::AddOnActorDestroyedHandler` 자리).
            const span<const uint64> destroyed{ _listDestroyedObjectID.data(), _listDestroyedObjectID.size() };
            _derivedSpawns.removeObjects( destroyed );
            _sceneSubsystems.forEach( [&destroyed]( ISceneSubsystem& service )
            { service.onObjectsDestroyed( destroyed ); } );
            _listDestroyedObjectID.clear();
        }
    };

    SceneSubsystemList::SceneSubsystemList( const ISubsystemLocator* pEngineScope )
        : _scope{ pEngineScope }
        , _listEntry{}
    {
    }

    void SceneSubsystemList::create( GameObjectManager& manager )
    {
        // 기능 서비스는 기능 폴더가 정적 초기화에서 올린 줄로 만든다 — 코어는 그 타입을 모른다(`ISceneSubsystem.h`). 씬 범위가 소유하고 의존 순서로 세운다.
        const vector<const SceneSubsystemRegistration*>& listRegistration = SceneSubsystemRegistry::getAll();
        vector<Entry>                                    listCreated;
        listCreated.reserve( listRegistration.size() );
        for ( const SceneSubsystemRegistration* pRegistration : listRegistration )
        {
            ISceneSubsystem& service = pRegistration->_pCreate( manager, _scope );
            // 구간은 서비스 이름으로 여기서 한 번 받는다 — 서비스마다 손으로 구간을 걸지 않아도 새 서비스가 계측에서 빠지지 않는다.
            const utf8* pName = service.getSubsystemName();
            // 프레임 일이 없는 서비스는 `completeFrameJob` 구간을 받지 않는다(불리지 않는다 — 구간 슬롯을 아낀다).
            const ProfileScopeID updateScopeID   = FrameProfilerSubsystem::registerEngineNamedScope( "GT.Scene.service.", pName, &ProfileStatGroup::kSceneService );
            const ProfileScopeID completeScopeID = pRegistration->hasFrameJob() ? FrameProfilerSubsystem::registerEngineNamedScope( "GT.Scene.serviceJob.", pName, nullptr ) : ProfileScopeID{};
            listCreated.push_back( Entry{ pRegistration, &service, updateScopeID, completeScopeID } );
        }
        // 한 단계 안에서는 프레임 일을 넘기는 서비스가 먼저 돈다 — 일이 같은 단계의 뒤 서비스와 겹친다. 의존은 "일 없는 쪽 → 일 있는 쪽" 뿐이라 접근 선언이 무엇이든 순환이 생기지 않는다
        // (일을 넘기는 서비스가 같은 단계의 일 없는 서비스에 기대면 순환 오류다). 뒤 서비스가 일의 데이터를 고치면 `validateJobs` 가 알린다.
        for ( const Entry& job : listCreated )
        {
            if ( job._pRegistration->hasFrameJob() == false )
                continue;
            for ( const Entry& plain : listCreated )
            {
                if ( plain._pRegistration->hasFrameJob() == false && plain._pRegistration->_frameStep == job._pRegistration->_frameStep )
                    _scope.addDependency( *plain._pService, *job._pService );
            }
        }
        if ( _scope.initializeAll( SubsystemHostMask::All ) == false )
            SW_LOG_ERROR_ID( "GameObjectManager.SceneSubsystemsFailedStart", "Scene subsystems failed to start: %#", _scope.getError().c_str() );
        // 갱신도 초기화 순서다 — 같은 단계의 서비스가 서로 기대면 의존으로 적는다.
        _listEntry.reserve( listCreated.size() );
        for ( const uint32 index : _scope.getInitializeOrder() )
        {
            const Subsystem& subsystem = _scope.getSubsystem( index );
            for ( const Entry& entry : listCreated )
            {
                if ( entry._pService == &subsystem )
                    _listEntry.push_back( entry );
            }
        }
        validateJobs();
    }

    void SceneSubsystemList::validateJobs() const
    {
        for ( size_t serviceIndex = 0; serviceIndex < _listEntry.size(); ++serviceIndex )
        {
            const SceneSubsystemRegistration& registration = *_listEntry[serviceIndex]._pRegistration;
            if ( registration.hasFrameJob() == false )
                continue;
            const utf8* pName = _listEntry[serviceIndex]._pService->getSubsystemName();
            if ( _listEntry[serviceIndex]._pService->findFrameJob() == nullptr )
                SW_LOG_ERROR_ID( "GameObjectManager.FrameJobMissing", "Scene service '%#' is registered with a frame job but findFrameJob() returns none - the manager cannot wait for it", pName );
            // 마치는 단계가 넘기는 단계 뒤가 아니면 일은 다음 프레임의 그 단계 앞에서 마친다. 그 사이 씬이 통째로 바뀌므로 일은 씬 데이터를 읽지 않아야 한다(제 사본만).
            const SceneFrameStep completeStep = *registration._completeStep;
            if ( completeStep <= registration._frameStep )
            {
                const SceneFrameAccess& jobAccess     = registration._jobAccess;
                const bool              bReadsNothing = jobAccess._reads.isEmpty() && jobAccess._readsPrevious.isEmpty();
                const bool              bNoAccess     = jobAccess._writes.isEmpty() && bReadsNothing;
                if ( bNoAccess == false )
                {
                    SW_LOG_ERROR_ID( "GameObjectManager.NextFrameJobAccess", "Scene service '%#' completes its frame job at step %# of the next frame but declares scene data access - a job that spans frames may only read its own copy",
                                     pName, EnumNameCache::getEnumName( completeStep ) );
                }
                continue;
            }
            for ( size_t otherIndex = serviceIndex + 1; otherIndex < _listEntry.size(); ++otherIndex )
            {
                const SceneSubsystemRegistration& other = *_listEntry[otherIndex]._pRegistration;
                // 두 일의 사이(넘긴 단계 끝 ~ 마치는 단계 앞)가 겹치면 같이 돈다 — 겹치는 접근이면 워커끼리 경합한다.
                const bool bWindowsOverlap = other.hasFrameJob() && other._frameStep < completeStep && registration._frameStep < *other._completeStep;
                if ( bWindowsOverlap == false || registration._jobAccess.hasConflictWith( other._jobAccess ) == false )
                    continue;
                SW_LOG_ERROR_ID( "GameObjectManager.FrameJobAccessConflict", "Scene services '%#' and '%#' run frame jobs at the same time with conflicting scene data access - move one completion step or split the data",
                                 pName, _listEntry[otherIndex]._pService->getSubsystemName() );
            }
            // 일이 도는 사이(넘긴 단계의 뒤 서비스 ~ 마치는 단계 앞)에 다른 서비스의 갱신이 겹치는 데이터를 고치거나 일이 쓰는 데이터를 읽으면 경합이다 — 갱신의 접근 선언을 읽는 자리.
            for ( size_t otherIndex = 0; otherIndex < _listEntry.size(); ++otherIndex )
            {
                const SceneSubsystemRegistration& other         = *_listEntry[otherIndex]._pRegistration;
                const bool                        bAfterLaunch  = other._frameStep == registration._frameStep && otherIndex > serviceIndex;
                const bool                        bInsideWindow = registration._frameStep < other._frameStep && other._frameStep < completeStep;
                const bool                        bDuringJob    = otherIndex != serviceIndex && ( bAfterLaunch || bInsideWindow );
                if ( bDuringJob == false || other._updateAccess.hasConflictWith( registration._jobAccess ) == false )
                    continue;
                SW_LOG_ERROR_ID( "GameObjectManager.ServiceUpdateDuringFrameJob", "Scene service '%#' updates at step %# while the frame job of '%#' runs with conflicting scene data access - move the update or the job's completion step",
                                 _listEntry[otherIndex]._pService->getSubsystemName(), EnumNameCache::getEnumName( other._frameStep ), pName );
            }
        }
    }

    void SceneSubsystemList::waitJobs()
    {
        for ( Entry& entry : _listEntry )
        {
            if ( FrameJob* const pJob = entry._pService->findFrameJob() )
                pJob->wait();
        }
    }

    void SceneSubsystemList::completeJobs( SceneFrameStep step )
    {
        // 이 단계에서 마치는 일을 모두 기다린 뒤 결과를 쓴다 — 한 서비스의 쓰기(씬)가 아직 도는 다른 일의 읽기와 겹치지 않는다.
        for ( Entry& entry : _listEntry )
        {
            if ( entry._pRegistration->_completeStep != step )
                continue;
            if ( FrameJob* const pJob = entry._pService->findFrameJob() )
            {
                const ScopedFrameProfile serviceScope{ entry._completeScopeID }; // 서비스 구간은 기다림까지 센다
                SW_PROFILE_SCOPE( "GT.Scene.serviceJob.wait" );
                pJob->wait();
            }
        }
        for ( Entry& entry : _listEntry )
        {
            if ( entry._pRegistration->_completeStep != step )
                continue;
            const ScopedFrameProfile serviceScope{ entry._completeScopeID };
            const ScopedMemoryTag    serviceMemoryTag{ entry._pService->getSubsystemMemoryTag() };
            entry._pService->completeFrameJob();
        }
    }

    void SceneSubsystemList::update( SceneFrameStep step, GameSeconds deltaTime )
    {
        for ( Entry& entry : _listEntry )
        {
            if ( entry._pRegistration->_frameStep != step )
                continue;
            const ScopedFrameProfile serviceScope{ entry._updateScopeID };
            const ScopedMemoryTag    serviceMemoryTag{ entry._pService->getSubsystemMemoryTag() }; // 서비스가 태그를 적지 않는다(물리 · 내비게이션은 형식이 가린다)
            entry._pService->update( deltaTime );
        }
    }

    SceneViewSet::SceneViewSet()
        : _listCamera{}
        , _pendingCamera{}
        , _position{}
        , _forward{}
        , _bHasPose{ SW_FALSE }
    {
    }

    void SceneViewSet::collect( const CameraComponent* pPrimary, const CameraRegistry& registry )
    {
        _listCamera.clear();
        if ( pPrimary == nullptr )
            return;
        static constexpr size_t                                    kInlineRectViewCount = 4; // 분할 화면 4 인까지 할당 없이
        small_vector<const CameraComponent*, kInlineRectViewCount> listRectView;
        for ( const CameraComponent* pCamera : registry.getAll() )
        {
            const bool bRectView = pCamera != pPrimary && CameraRegistry::isUsableCamera( pCamera ) && pCamera->getRole() != CameraRole::Viewport &&
                                   pCamera->getRenderOutput()._target == CameraOutputTarget::ScreenRect;
            if ( bRectView )
                listRectView.push_back( pCamera );
        }
        VectorUtil::sort( listRectView, []( const CameraComponent* pLeft, const CameraComponent* pRight )
        { return pLeft->getPriority() != pRight->getPriority() ? pLeft->getPriority() > pRight->getPriority() : pLeft->getComponentID() < pRight->getComponentID(); } );
        _listCamera.push_back( pPrimary->getHandle() );
        for ( const CameraComponent* pCamera : listRectView )
        {
            _listCamera.push_back( pCamera->getHandle() );
        }
    }

    void SceneViewSet::capturePose( const CameraComponent* pFrameCamera, const CameraRegistry& registry )
    {
        const CameraComponent* pCamera = pFrameCamera; // 시퀀서 컷 · 덮어쓰기를 포함해 화면이 그리는 카메라가 먼저다 — 다른 곳에서 LOD 를 고르면 컷마다 튄다
        if ( pCamera == nullptr )
            pCamera = registry.selectCamera( CameraRole::Game );
        if ( pCamera == nullptr && registry.getAll().empty() == false )
            pCamera = registry.getAll()[0];
        _bHasPose = pCamera != nullptr ? SW_TRUE : SW_FALSE;
        if ( pCamera == nullptr )
            return;
        _position = pCamera->getCameraPosition();
        _forward  = pCamera->getCameraForward();
    }

    bool SceneViewSet::tryGetPose( float3& outPosition, float3& outForward ) const
    {
        if ( _bHasPose == SW_FALSE )
            return false;
        outPosition = _position;
        outForward  = _forward;
        return true;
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
        , _pState{ make_unique<State>( *this, _structuralChangeBuffer, *_pObjectIDAllocator, services ) }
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

    void GameObjectManager::collectFrameViews( const CameraComponent* pPrimary )
    {
        _pState->_views.collect( pPrimary, getCameraRegistry() );
    }

    const CameraComponent* GameObjectManager::getFrameView( uint32 index ) const
    {
        return static_cast<const CameraComponent*>( resolveComponent( _pState->_views.getCamera( index ) ) ); // 칸에는 카메라만 넣는다
    }

    uint32 GameObjectManager::getFrameViewCount() const
    {
        return _pState->_views.getCount();
    }

    bool GameObjectManager::tryGetViewPose( float3& outPosition, float3& outForward ) const
    {
        return _pState->_views.tryGetPose( outPosition, outForward );
    }

    void GameObjectManager::setPendingViewCamera( const CameraComponent* pCamera )
    {
        _pState->_views.setPending( pCamera != nullptr ? pCamera->getHandle() : ComponentHandle{} );
    }

    const CameraComponent* GameObjectManager::getPendingViewCamera() const
    {
        return static_cast<const CameraComponent*>( resolveComponent( _pState->_views.getPending() ) ); // 칸에는 카메라만 넣는다
    }

    GameObjectManager::~GameObjectManager()
    {
        clear( ObjectDestructionKey{} );
    }

    GameObject* GameObjectManager::createGameObject()
    {
        return _pState->_registry.createGameObject( hashed_string( GameObject::kDefaultName ) );
    }

    GameObject* GameObjectManager::createGameObject( const hashed_string& name )
    {
        return _pState->_registry.createGameObject( name );
    }

    uint32 GameObjectManager::destroyComponentsOfModule( string_view moduleName, const ObjectDestructionKey& /*key*/ )
    {
        _pState->_sceneSubsystems.waitJobs(); // 넘긴 일이 지울 컴포넌트를 읽는다
        // 나눠 짓던 것을 먼저 버린다 — 숨긴 오브젝트(`stageGameObjects`)는 순회에 보이지 않아 아래에서 거둘 수 없다. 버린 오브젝트는 아래 지연 파괴가 해체한다.
        _pState->_sceneSubsystems.forEach( [moduleName]( ISceneSubsystem& service )
        { service.onModuleUnloading( moduleName ); } );
        if ( _structuralChangeBuffer.isComponentDestroyDeferred() == false )
            _structuralChangeBuffer.flushUntilEmpty( *this );
        const uint32 count = _pState->_registry.destroyComponentsOfModule( moduleName, _pState->_listDestroyedObjectID );
        _pState->notifyObjectsDestroyed(); // 모듈 컴포넌트의 콜백이 지운 오브젝트도 같은 알림을 받는다
        return count;
    }

    void GameObjectManager::visitGameObjects( void ( *pVisit )( void* pContext, GameObject* pTarget ), void* pContext ) const
    {
        _pState->_registry.visitGameObjects( pVisit, pContext );
    }

    void GameObjectManager::visitComponentsOfType( const TypeInfo* pToType, void ( *pVisit )( void* pContext, Component* pComp ), void* pContext ) const
    {
        _pState->_registry.visitComponentsOfType( pToType, pVisit, pContext );
    }

    GameObject* GameObjectManager::createGameObjectWithID( const hashed_string& name, uint64 objectID )
    {
        return _pState->_registry.createGameObjectWithID( name, objectID );
    }

    void GameObjectManager::notifyNameChanged( GameObject* pTarget, const hashed_string& oldName, const hashed_string& newName )
    {
        _pState->_registry.notifyNameChanged( pTarget, oldName, newName );
    }

    void GameObjectManager::collectGameObjectsByBaseName( string_view baseName, vector<GameObject*>& outListGameObject )
    {
        _pState->_registry.collectGameObjectsByBaseName( hashed_string( baseName.data(), static_cast<uint32>( baseName.size() ) ), outListGameObject );
    }

    void GameObjectManager::collectGameObjectsByBaseName( string_view baseName, vector<const GameObject*>& outListGameObject ) const
    {
        _pState->_registry.collectGameObjectsByBaseName( hashed_string( baseName.data(), static_cast<uint32>( baseName.size() ) ), outListGameObject );
    }

    string_view GameObjectManager::computeBaseName( string_view name )
    {
        return GameObjectRegistry::computeBaseName( name );
    }

    GameObject* GameObjectManager::findGameObjectByName( const hashed_string& name )
    {
        return _pState->_registry.findGameObjectByName( name );
    }

    const GameObject* GameObjectManager::findGameObjectByName( const hashed_string& name ) const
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

    void GameObjectManager::getAllGameObjects( const SceneIterationKey& /*key*/, vector<GameObject*>& outListGameObject ) const
    {
        _pState->_registry.getAllGameObjects( outListGameObject );
    }

    uint64 GameObjectManager::getStructureGeneration() const
    {
        return _pState->_registry.getStructureGeneration();
    }

#if defined( SW_DO_CHECKS )
    void GameObjectManager::collectPoolUsage( vector<ObjectPoolUsage>& outListUsage ) const
    {
        _pState->_registry.appendPoolUsage( outListUsage );
        outListUsage.insert( outListUsage.end(), _pState->_listExternalPool.begin(), _pState->_listExternalPool.end() );
    }

    uint64 GameObjectManager::recordExternalPool( uint64 key, string_view name, uint32 usedCount, uint32 idleCount )
    {
        vector<ObjectPoolUsage>& listPool = _pState->_listExternalPool;
        size_t                   index    = 0;
        while ( index < listPool.size() && listPool[index]._key != key )
        {
            ++index;
        }
        if ( usedCount == 0 && idleCount == 0 )
        {
            if ( index < listPool.size() )
                VectorUtil::removeAtSwap( listPool, index );
            return key;
        }
        if ( index == listPool.size() )
        {
            if ( key == 0 )
                key = ++_pState->_lastExternalPoolKey;
            listPool.push_back( ObjectPoolUsage{ string{ name }, 0, 0, 0, key } );
        }
        listPool[index]._usedCount     = usedCount;
        listPool[index]._capacityCount = uint64{ usedCount } + idleCount;
        return key;
    }
#endif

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
        return const_cast<Component*>( static_cast<const GameObjectManager*>( this )->resolveComponent( handle ) );
    }

    const Component* GameObjectManager::resolveComponent( ComponentHandle handle ) const
    {
        const Component* pComponent = _pState->_registry.resolveComponent( handle );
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
        return _pState->_registry.resolveGameObject( handle );
    }

    const GameObject* GameObjectManager::resolveGameObject( GameObjectHandle handle ) const
    {
        return _pState->_registry.resolveGameObject( handle );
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
        _pState->_registry.destroyGameObject( pTarget );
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
        _pState->_registry.destroyGameObject( pTarget );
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
        destroyGameObject( _pState->_registry.resolveGameObject( handle ) );
    }

    void GameObjectManager::removeGameObject( GameObject* pTarget, const ObjectRemovalKey& /*key*/ )
    {
        if ( pTarget == nullptr )
            return;
        if ( StructuralChangeBuffer::isInParallelTick() )
        {
            _structuralChangeBuffer.deferPostTick( *this, SW_DELEGATE_LAMBDA( DeferredDelegateQueue::SceneCallback, [target = pTarget->getHandle()]( GameObjectManager& manager )
            { manager._pState->_registry.destroyGameObject( manager.resolveGameObject( target ) ); } ) );
            return;
        }
        _pState->_registry.destroyGameObject( pTarget );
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
        _pState->_registry.destroyComponent( pComp );
    }

    void GameObjectManager::destroyComponentInstance( Component* pComp )
    {
        _pState->_registry.destroyComponentInstance( pComp );
    }

    void GameObjectManager::processDeferredDestruction( const ObjectDestructionKey& /*key*/ )
    {
        _pState->_registry.processDeferredDestruction( _pState->_listDestroyedObjectID );
        _pState->notifyObjectsDestroyed();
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
        vector<SpawnedChildRegistry::MatchedState> listApply;
        state._derivedSpawns.takeMatchedStates( listApply );
        for ( const SpawnedChildRegistry::MatchedState& restored : listApply )
        {
            GameObject* const pObject = state._registry.resolveGameObject( restored._object );
            if ( pObject != nullptr && pObject->isPendingDestroy() == false )
                ComponentStateCodec::restoreObject( *pObject, restored._state._bytes, restored._state._pRemap );
        }
        const bool bStarted = state._registry.dispatchPendingBeginPlay();
        // 시작(onBeginPlay)의 스폰 초기화(시작 자리 · 시작 값 · 빙의)가 입힌 칸을 바꿨으면 그 칸만 다시 입힌다. 읽은 상태가 이긴다.
        // 언리얼 리플레이에서 스폰한 액터도 BeginPlay 뒤에 오는 스트림 값이 스폰 값을 덮는다. 컴포넌트마다 "되살린 것인가" 를 묻게 하지 않는다(28cd5c50e6 에서 지운 깃발).
        vector<uint8> bytesAfter;
        for ( const SpawnedChildRegistry::MatchedState& restored : listApply )
        {
            GameObject* const pObject = state._registry.resolveGameObject( restored._object );
            if ( pObject == nullptr || pObject->isPendingDestroy() )
                continue;
            // 못 뜬 오브젝트는 견줄 수 없다(이유는 코덱이 알렸다). 비운 바이트와 견주면 읽은 상태 전부를 다시 입히므로 다시 입히지 않고 둔다.
            if ( ComponentStateCodec::captureObject( *pObject, bytesAfter ) == false || bytesAfter == restored._state._bytes )
                continue;
            ComponentStateCodec::restoreChangedEntries( *pObject, restored._state._bytes, bytesAfter, restored._state._pRemap );
            if constexpr ( build::kDoChecks )
            {
                // 옮긴 id 는 저장 바이트와 달라 견줄 수 없다.
                if ( restored._state._pRemap != nullptr )
                    continue;
                // 다시 입혀도 다르면 코덱이 쓴 바이트를 읽지 못한다(앞의 SavedStateUnreadable 경고). 키 복원 · 리플레이가 첫 틱에서 갈린다.
                const bool bCaptured = ComponentStateCodec::captureObject( *pObject, bytesAfter );
                if ( bCaptured && bytesAfter != restored._state._bytes )
                {
                    SW_LOG_ERROR_ID( "GameObjectManager.DerivedStateOverwritten",
                                     "Derived object '%#': its restored component state does not come back after its start (onBeginPlay) in %# - the state codec does not read the bytes it wrote (see the warning above)",
                                     pObject->getName().c_str(), ComponentStateCodec::describeChangedEntries( restored._state._bytes, bytesAfter ).c_str() );
                }
            }
        }
        return bStarted || listApply.empty() == false; // 입힌 상태가 또 파생을 세웠을 수 있다 — 상태 복원은 false 가 될 때까지 부른다
    }

    void GameObjectManager::recordSpawnedChildKey( GameObject& derived, const Component& spawner, SpawnedChildKey key )
    {
        _pState->_derivedSpawns.record( derived, spawner.getHandle(), key );
    }

    void GameObjectManager::collectDerivedSpawnsOf( const Component& spawner, vector<SpawnedChildRecord>& outListRecord ) const
    {
        _pState->_derivedSpawns.collectOf( spawner.getHandle(), outListRecord );
    }

    bool GameObjectManager::hasDerivedStateOf( const Component& spawner ) const
    {
        return _pState->_derivedSpawns.hasStateOf( spawner.getHandle() );
    }

    void GameObjectManager::restoreDerivedStates( const Component& spawner, vector<SpawnedChildState>&& listState )
    {
        _pState->_derivedSpawns.restoreStates( spawner.getHandle(), std::move( listState ) );
    }

    bool GameObjectManager::hasRestoredDerivedState( const Component& spawner, SpawnedChildKey key ) const
    {
        return _pState->_derivedSpawns.hasRestoredState( spawner.getHandle(), key );
    }

    void GameObjectManager::collectRestoredDerivedStates( const Component& spawner, vector<SpawnedChildState>& outListState ) const
    {
        _pState->_derivedSpawns.collectRestoredStates( spawner.getHandle(), outListState );
    }

    void GameObjectManager::collectDerivedSpawns( vector<SpawnedChildRecord>& outListRecord ) const
    {
        _pState->_derivedSpawns.collectAll( outListRecord );
    }

    void GameObjectManager::queueBeginPlay( ComponentHandle handle )
    {
        _pState->_registry.queueBeginPlay( handle );
    }

    ComponentPoolEntry* GameObjectManager::getOrCreateComponentPoolEntry( const TypeInfo* pTypeInfo, size_t typeSize, size_t alignment )
    {
        return _pState->_registry.getOrCreateComponentPoolEntry( pTypeInfo, typeSize, alignment );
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

    SceneMoveQueue& GameObjectManager::getMoveDispatch()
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

    void GameObjectManager::clear( const ObjectDestructionKey& /*key*/ )
    {
        _pState->_sceneSubsystems.waitJobs(); // 넘긴 일이 지울 컴포넌트를 읽는다
        // 프레임 시스템이 먼저다 — 지울 컴포넌트를 가리킬 수 있다. 컴포넌트의 해제는 시스템이 없으면 할 일이 없다.
        _pState->_frameSystems.clear();
        // 저장소가 오브젝트를 지우기 전에 미룬 일 · 루트 목록을 버린다 — 지울 오브젝트를 가리킨다.
        _structuralChangeBuffer.clear();
        _pState->_transformHierarchy.clear();
        _pState->_registry.clear();
        _pState->_tickScheduler.getTickRegistry().clear();
        markTickStagesDirty();
        _pState->_derivedSpawns.clear();
        // 컴포넌트가 바디 · 등록을 놓았다 — 서비스가 남은 것을 버린다(물리는 빈 씬과 쌓인 시간을 버리고 다음 씬은 처음 쓸 때 새로 만든다).
        _pState->_sceneSubsystems.forEach( []( ISceneSubsystem& service )
        { service.onSceneCleared(); } );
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
        _pState->_registry.getAllGameObjects( listObject );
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

    void GameObjectManager::collectSubsystemLights( const SceneLightPhase phase, vector<GPULight>& inoutList ) const
    {
        _pState->_sceneSubsystems.forEach( [phase, &inoutList]( ISceneSubsystem& service )
        { service.contributeLights( phase, inoutList ); } );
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

    ISceneFrameSystem* GameObjectManager::findFrameSystem( const hashed_string& key ) const
    {
        return _pState->_frameSystems.find( key );
    }

    bool GameObjectManager::addFrameSystem( const hashed_string& key, unique_ptr<ISceneFrameSystem> pSystem )
    {
        return _pState->_frameSystems.add( key, std::move( pSystem ) );
    }

    ISceneFrameSystem& GameObjectManager::attachFrameSystem( const hashed_string& key, unique_ptr<ISceneFrameSystem> pSystem )
    {
        if ( _pState->_frameSystems.add( key, std::move( pSystem ) ) == false )
            FatalFormat::reportFatalError( "Frame system '%#' could not be attached (duplicate key, null, or access order conflict - see the error above)", key.c_str() );
        return *_pState->_frameSystems.findLast(); // 붙인 것은 끝에 선다
    }

    void GameObjectManager::removeFrameSystem( const hashed_string& key )
    {
        _pState->_frameSystems.remove( key );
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
        const Component* pComponent = _pState->_registry.resolveComponent( handle );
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
        const ScopedParallelForHook parallelForHook{ &StructuralChangeBuffer::runParallelWithTickState };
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
        _pState->_views.capturePose( findFrameCamera(), getCameraRegistry() ); // 틱이 돌기 전, 게임 스레드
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
                dispatchPendingBeginPlay();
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
                if ( _pState->_registry.hasMergedObjects() )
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
                if ( _pState->_registry.hasMergedObjects() )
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

    void GameObjectManager::beginDeferredRegistration()
    {
        _pState->_deferredRegistrations.begin();
    }

    void GameObjectManager::endDeferredRegistration()
    {
        if ( _pState->_deferredRegistrations.end() )
            (void)processQueuedRegistration( 0, FrameTimeBudget{} );
    }

    bool GameObjectManager::processDeferredRegistration( uint32 maxCount, const FrameTimeBudget& budget )
    {
        [[maybe_unused]] const bool bLastScope = _pState->_deferredRegistrations.end(); // 훅이 만든 컴포넌트는 미루지 않고 바로 등록한다(한 번에 부를 때와 같다)
        SW_ASSERT( bLastScope );
        const bool bDone = processQueuedRegistration( maxCount, budget );
        if ( bDone == false )
            _pState->_deferredRegistrations.begin();
        return bDone;
    }

    bool GameObjectManager::processQueuedRegistration( uint32 maxCount, const FrameTimeBudget& budget )
    {
        // 묶음을 꺼내 들고 부른다 — 훅이 프리팹을 지으면 이 함수가 다시 불리는데, 그 안쪽 미루기는 제 묶음만 끝내야 한다.
        DeferredRegistrationQueue::Batch batch = _pState->_deferredRegistrations.takeBatch();
        // 예산은 하나를 부른 뒤부터 본다 — 닳은 예산으로 불러도 멈춰 있지 않는다.
        uint32 calledCount = 0;
        while ( batch.isEmpty() == false )
        {
            const bool bStopped = ( maxCount != 0 && calledCount == maxCount ) || ( calledCount != 0 && budget.isExhausted() );
            if ( bStopped )
            {
                _pState->_deferredRegistrations.returnBatch( std::move( batch ) );
                return false;
            }
            const bool       bRegister = batch.hasRegister();
            Component* const pComp     = resolveComponent( batch.takeNext() );
            ++calledCount;
            if ( pComp == nullptr || pComp->isPendingDestroy() )
                continue; // 받기 전에 파괴가 정해졌다 — 등록하지 않으므로 해체도 해제를 부르지 않는다
            if ( bRegister )
                pComp->dispatchRegister( *this );
            else
                pComp->dispatchPostLoad();
        }
        return true;
    }
} // namespace sw
