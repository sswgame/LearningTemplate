/**
 * @file SceneTickScheduler.cpp
 * @brief 컴포넌트 틱 디스패치 — 그룹마다 모드(Task 태스크 · Batch 파도 · Main 게임 스레드) · 선행 조건 스테이지 · 스테이지 경계의 트랜스폼 적용입니다.
 */
#include "pch.h"

#include "Engine/World/Object/GameObject/Tick/SceneTickScheduler.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneTransformHierarchy.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Object/GameObject/Tick/StructuralChangeBuffer.h"
#include "Engine/World/Object/GameObject/Tick/TickBatchRegistrySubsystem.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

namespace sw
{
    namespace
    {
        struct SceneTickSchedulerInternal
        {
            /**
             * @brief 병렬 분배 임계값입니다: 항목이 이 수보다 적으면 나누지 않고 이 스레드가 돕니다.
             * @details 잰 비용으로 고르는 분배(`ParallelSchedule::byCost`)도 재 봤으나 실제 게임 여덟 개 중 이득은 한 곳뿐이고 일곱 곳은 같거나 느렸다 — 상용 엔진(언리얼 틱 태스크)도 정적 그레인 크기다.
             */
            static constexpr uint32 kParallelThreshold = 16;

            /** @brief [0, count) 를 고정 임계값으로 병렬 분배합니다. */
            static void dispatch( uint32 count, const ParallelBlockDelegate& body ) { EngineThreadAccess::parallelFor( count, ParallelSchedule::serialBelow( kParallelThreshold ), body ); }

            /** @brief 그룹마다 이름 하나로 계측 지점을 등록합니다. */
            template <typename E>
            static EnumArray<E, ProfileScopeID> registerScopeSites( const EnumArray<E, const utf8*>& arrName )
            {
                EnumArray<E, ProfileScopeID> arrScopeID{};
                for ( const E group : EnumRange<E>{} )
                {
                    arrScopeID[group] = FrameProfilerSubsystem::registerEngineScopeSite( arrName[group] );
                }
                return arrScopeID;
            }

            /** @brief 항목 하나를 일괄 길과 같은 검사(`TickBatchUtil::tickElement`)로 돌립니다. 소유 오브젝트는 보지 않습니다(레지스트리 칸 설명). */
            static void runTickItemIfLive( const SceneTickScheduler::DispatchContext& dispatch, const TickItem& item, const uint16 clock )
            {
                Component* const pComp = item._pComponent;
                if ( pComp == nullptr )
                    return;
                const TickBatchCall call{ dispatch._time, item._subTickID, item._interval, dispatch._listClockTime };
                // 게임 스레드 서브틱은 칸 길(Task · Main 모드 · 기준 길)에서도 파도 · 스테이지와 같은 함수로 틱 뒤 큐에 간다.
                if ( item._subTickID != 0 && pComp->getSubTicks().isGameThread( item._subTickID ) )
                {
                    const TickBatchElement element{ pComp, &pComp->getOwner(), clock };
                    TickBatchUtil::tickOnGameThread( StructuralChangeBuffer::getThreadState(), &element, 1, call );
                    return;
                }
                (void)TickBatchUtil::tickElement<ReflectAccess<ComponentTickAccessTag>>( *pComp, pComp->getOwner(), clock, call );
            }

            /**
             * @brief 레지스트리 칸 하나(오브젝트 하나의 그룹 항목)를 순서대로 틱합니다. 워커에서 불립니다.
             * @details 게임 오브젝트를 읽지 않습니다. 계층에서 꺼진 오브젝트는 칸이 없고(목록 소속이 곧 활성), 틱 중의 `setActive` 는 틱
             *          뒤로 미뤄지며, 파괴는 컴포넌트마다 삭제 표시를 세웁니다 — 그래서 컴포넌트의 표시만 보면 됩니다. 언리얼 틱 함수가 대상
             *          컴포넌트만 보고 액터는 보지 않는 것과 같습니다(오브젝트를 읽으면 큐브 8000 개 프로파일에서 틱 CPU 의 절반이 이 루프다).
             */
            static void tickEntry( TickThreadState& threadState, const SceneTickScheduler::DispatchContext& dispatch, const TickObjectEntry& entry )
            {
                // 이 오브젝트의 항목은 이 스레드만 돈다. 그동안 그 씬 컴포넌트의 세터는 칸에 바로 쓴다(`SceneComponent::writeTickTransform`).
                threadState._pTickingObject = entry._pObject;
                threadState._pTickWriter    = entry._pObject;
                for ( uint32 index = 0; index < entry._itemCount; ++index )
                {
                    runTickItemIfLive( dispatch, entry._pItem[index], entry._clock );
                }
            }

            /**
             * @brief 청크 하나의 틱 상태 구간입니다 — 이 스레드의 틱 상태에 대기 칸 목록 · 디스패치 순번을 넣고, 끝날 때 들어올 때의 상태로 되돌립니다. 틱 본문이 부르는 병렬 for 도 이 상태를 물려받는다.
             * @details 틱 본문 안의 중첩 `parallelFor` 이 기다리며 다른 틱 청크를 도울 수 있다. 예전에는 그 청크의 끝이 상태를 비워, 돌아온 바깥 틱의 남은
             *          세터가 주인 없는 쓰기(writerID 0)가 되어 순서 키가 틀어졌다. 되돌리기로 중첩이 바깥 상태를 지우는 모양 자체를 없앤다.
             */
            struct ScopedTickThread
            {
                TickThreadState&         _threadState;
                TickThreadState          _saved;
                ScopedParallelForWrapper _parallelForWrapper;

                explicit ScopedTickThread( const SceneTickScheduler::DispatchContext& dispatch )
                    : _threadState{ StructuralChangeBuffer::getThreadState() }
                    , _saved{ _threadState }
                    , _parallelForWrapper{ &StructuralChangeBuffer::runParallelWithTickState }
                {
                    _threadState._pListPendingSlot   = dispatch._pHierarchy->findPendingSlotList();
                    _threadState._pHierarchy         = dispatch._pHierarchy;
                    _threadState._dispatchOrdinal    = dispatch._dispatchOrdinal;
                    _threadState._parallelTickGroup  = dispatch._group;
                    _threadState._parallelBlockStart = TickThreadState::kNoParallelBlock; // 청크를 나눈 병렬 for 는 틱이 부른 것이 아니다
                    _threadState._parallelForDepth   = 0;
                }
                ~ScopedTickThread() { _threadState = _saved; }

                ScopedTickThread( const ScopedTickThread& )            = delete;
                ScopedTickThread& operator=( const ScopedTickThread& ) = delete;
            };

            /**
             * @brief 파도 · 선행 조건 스테이지 하나의 일괄 목록을 이은 번호 [start, end) 를 도는 잡 본문입니다. 워커는 포인터만 받습니다.
             * @details 번호 공간은 파도의 일괄 목록을 차례로 이어 붙인 것이다(`_pBatchStart`). 한 원소는 한 오브젝트의 항목 하나라 나눠지지 않는다.
             *          겹치는 목록마다 그 (타입 함수, 서브틱 id) 를 한 번 부른다.
             */
            struct BatchListTick
            {
                const TickBatchList*                _pBatchList{ nullptr };
                const uint32*                       _pBatchStart{ nullptr }; ///< 일괄 목록마다 시작 번호, 끝에 전체 수(`_batchListCount + 1` 개)
                uint32                              _batchListCount{ 0 };
                SceneTickScheduler::DispatchContext _dispatch{};

                void tickRange( uint32 start, uint32 end )
                {
                    SW_PROFILE_SCOPE( "GT.Scene.tick.waveRange" );
                    const ScopedTickThread scope{ _dispatch };
                    // start 를 담은 목록: 시작 번호가 start 보다 큰 첫 목록의 바로 앞(빈 목록은 시작 번호가 같아 건너뛰어진다).
                    uint32 listIndex = static_cast<uint32>( std::upper_bound( _pBatchStart, _pBatchStart + _batchListCount, start ) - _pBatchStart ) - 1u;
                    for ( uint32 cursor = start; cursor < end && listIndex < _batchListCount; ++listIndex )
                    {
                        const TickBatchList& batchList = _pBatchList[listIndex];
                        const uint32         rangeEnd  = MathUtil::min( end, _pBatchStart[listIndex + 1] );
                        if ( cursor < rangeEnd )
                        {
                            const ScopedFrameProfile typeScope{ batchList._scopeID };
                            batchList._pFunction( scope._threadState, batchList._listElement.data() + ( cursor - _pBatchStart[listIndex] ), rangeEnd - cursor,
                                                  TickBatchCall{ _dispatch._time, batchList._subTickID, batchList._interval, _dispatch._listClockTime } );
                        }
                        cursor = MathUtil::max( cursor, rangeEnd );
                    }
                }
            };
        };
    } // namespace

    void SceneTickScheduler::EntryTask::run() const
    {
        SW_PROFILE_SCOPE( "GT.Scene.tick.taskEntry" );
        const SceneTickSchedulerInternal::ScopedTickThread scope{ _dispatch };
        SceneTickSchedulerInternal::tickEntry( scope._threadState, _dispatch, *_pEntry );
    }

    void SceneTickScheduler::EntryTask::tickRange( uint32 start, uint32 end ) const
    {
        // 청크 하나의 CPU 시간이다. 모든 스레드의 합이라 `GT.Scene.tick.components`(벽시계)와 비교하면 병렬 효율이 보인다.
        SW_PROFILE_SCOPE( "GT.Scene.tick.objectRange" );
        const SceneTickSchedulerInternal::ScopedTickThread scope{ _dispatch };
        uint32                                             itemCount = 0;
        for ( uint32 index = start; index < end; ++index )
        {
            SceneTickSchedulerInternal::tickEntry( scope._threadState, _dispatch, _pEntry[index] );
            itemCount += _pEntry[index]._itemCount;
        }
        SW_PROFILE_COUNT_VERBOSE( "GT.Scene.tick.virtualTicks", itemCount ); // 칸 길은 항목마다 가상 호출이다
    }

    void SceneTickScheduler::StageItemTask::run()
    {
        SW_PROFILE_SCOPE( "GT.Scene.tick.stageTask" );
        const SceneTickSchedulerInternal::ScopedTickThread scope{ _dispatch };
        const TickBatchList&                               batchList = *_pBatchList;
        if ( batchList._listElement.empty() == false )
        {
            batchList._pFunction( scope._threadState, batchList._listElement.data(), static_cast<uint32>( batchList._listElement.size() ),
                                  TickBatchCall{ _dispatch._time, batchList._subTickID, batchList._interval, _dispatch._listClockTime } );
        }
    }

    SceneTickScheduler::SceneTickScheduler( GameObjectManager& manager, SceneTransformHierarchy& hierarchy, PrimitiveRegistry& primitiveRegistry,
                                            StructuralChangeBuffer& structuralChangeBuffer )
        : _pManager{ &manager }
        , _pHierarchy{ &hierarchy }
        , _pPrimitiveRegistry{ &primitiveRegistry }
        , _pStructuralChangeBuffer{ &structuralChangeBuffer }
        , _frameTime{}
        , _listClockTime{}
        , _tickRegistry{}
        , _fixedStepTickList{}
        , _listBatchStart{}
        , _listEntryTask{}
        , _listStageItemTask{}
        , _dispatchOrdinal{ 0 }
    {
    }

    void SceneTickScheduler::setFrameTimes( span<const TickFrameTime> listClockTime )
    {
        _listClockTime = listClockTime;
        _frameTime     = listClockTime[SceneTimeClocks::kWorldClock];
    }

    void SceneTickScheduler::tickPhase( uint32 firstGroup, uint32 endGroup )
    {
        {
            SW_PROFILE_SCOPE( "GT.Scene.tick.flushTransforms" );
            _pHierarchy->flush();
        }

        // 틱 중의 세터가 쓸 대기 칸 목록 · 쓰기 큐를 슬롯 수만큼 미리 잡아 둔다(워커는 자기 칸만 만진다).
        _pHierarchy->beginTickWrites();
        const ScopedStructuralFreeze freeze{ *_pStructuralChangeBuffer, ScopedStructuralFreeze::Type::ParallelTick };
        {
            // 씬 틱은 자기가 낸 일만 기다린다. 틱의 병렬 일은 `parallelFor` 이 합류까지, Task 모드는 자기 태스크 그룹(`waitTaskGroup`)를 기다린다.
            // 주의: `TaskSubsystem::waitAll()` 은 엔진 전체의 태스크(렌더 스레드의 패스 기록, 에셋 스트리밍, 비동기 씬 로드, 오디오 재생)가 빌 때까지
            // 게임 스레드를 세운다. onTick 이 낸 태스크가 틱 뒤 단계 전에 끝나야 하면 자기 태스크 그룹을 만들어 `waitTaskGroup` 로 기다린다.
            // 두 단계가 같은 구간에 쌓여 프레임 합이 된다 — 감시 값 `Scene.ComponentTickMs` 의 재료(`kComponentTickScopeName`).
            SW_PROFILE_SCOPE( kComponentTickScopeName );
            tickGroups( firstGroup, endGroup );
        }
    }

    uint32 SceneTickScheduler::tickFixedStepGroup( FixedStepGroup group, const FixedStepContext& context, const ScopedStructuralFreeze& freeze )
    {
        static constexpr auto                                  kArrGroupScopeName = EnumArray<FixedStepGroup, const utf8*>::makeKeyed( {
            {FixedStepGroup::FrameBegin, "GT.Scene.fixedStep.FrameBegin"},
            {   FixedStepGroup::PreStep,    "GT.Scene.fixedStep.PreStep"},
            {  FixedStepGroup::PostStep,   "GT.Scene.fixedStep.PostStep"},
            {  FixedStepGroup::FrameEnd,   "GT.Scene.fixedStep.FrameEnd"},
        } );
        static const EnumArray<FixedStepGroup, ProfileScopeID> kArrGroupScopeID   = SceneTickSchedulerInternal::registerScopeSites( kArrGroupScopeName );
        const ScopedFrameProfile                               groupScope{ kArrGroupScopeID[group] };
        return _fixedStepTickList.run( group, context, freeze );
    }

    void SceneTickScheduler::tickGroups( uint32 firstGroup, uint32 endGroup )
    {
        {
            // 멤버십이 바뀐 오브젝트만 항목을 다시 짓는다. 씬 전체를 훑지 않는다.
            SW_PROFILE_SCOPE( "GT.Scene.tick.registry" );
            (void)_tickRegistry.refresh( *_pManager ); // 다시 지은 횟수는 레지스트리의 계측(`GT.Scene.tick.stageRebuilds`)이 센다
        }

        // 그룹마다: Task 모드 태스크를 띄움 → 파도(Batch 모드)를 키 순으로, 파도마다 한 번의 포크-조인 → Task 모드를 기다림 → Main 모드(게임 스레드)
        // → 그 그룹의 선행 조건 스테이지. 오브젝트 안 순서는 파도 장벽(Batch) · 한 태스크(Task) · 게임 스레드(Main)가 지키고, 스테이지는 앞 모드가 모두
        // 끝난 뒤라 선행 조건이 어느 모드의 항목이어도 순서가 맞다. 일괄 경로를 끄면 모든 오브젝트가 칸 목록 한 번의 포크-조인이다(기준 길).
        const vector<TickStage>& listStage  = _tickRegistry.getStages();
        size_t                   stageIndex = 0;
        // 그룹마다 구간 하나(모드 + 그 그룹의 스테이지) — 두 단계가 같은 `GT.Scene.tick.components` 에 섞여 PrePhysics 와 PostPhysics 가 갈리지 않았다.
        static constexpr auto kArrGroupScopeName = EnumArray<TickGroup, const utf8*>::makeKeyed( {
            {   TickGroup::PrePhysics,    "GT.Scene.tick.group.PrePhysics"},
            {TickGroup::DuringPhysics, "GT.Scene.tick.group.DuringPhysics"},
            {  TickGroup::PostPhysics,   "GT.Scene.tick.group.PostPhysics"},
            {   TickGroup::PostUpdate,    "GT.Scene.tick.group.PostUpdate"},
        } );
        static_assert( kEnumCount<TickGroup> == TickRegistry::kGroupCount, "the tick registry keeps one list per TickGroup" );
        static const EnumArray<TickGroup, ProfileScopeID> kArrGroupScopeID = SceneTickSchedulerInternal::registerScopeSites( kArrGroupScopeName );
        for ( uint32 group = firstGroup; group < endGroup && group < TickRegistry::kGroupCount; ++group )
        {
            const ScopedFrameProfile groupScope{ kArrGroupScopeID[static_cast<TickGroup>( group )] };
            tickGroupModes( group );

            // 스테이지는 그룹 순서로 지어진다(한 스테이지 = 한 그룹).
            while ( stageIndex < listStage.size() && listStage[stageIndex]._group < group )
            {
                ++stageIndex;
            }
            for ( ; stageIndex < listStage.size() && listStage[stageIndex]._group == group; ++stageIndex )
            {
                const TickStage& stage = listStage[stageIndex];
                if ( stage._listItem.empty() ) // 증분 갱신이 비워 둔 스테이지는 돌 것도 적용할 것도 없다
                    continue;
                // 앞에서 돈 선행 조건(앞 스테이지 · 모드)이 쓴 트랜스폼을 이 스테이지가 같은 프레임에 읽게 한다. 기다리는 스테이지 앞에서만.
                if ( stage._bApplyBefore == SW_TRUE )
                    applyStageTransforms();
                // 순서만 간선이 있으면 항목마다 태스크(간선 = runAfter), 없으면 파도와 같은 잡이다 — 이웃한 같은 (타입 함수, 서브틱 id) 항목은 함수 한 번에 넘어간다
                // (`TickStageGraph::refreshStageBatches`).
                SW_PROFILE_COUNT( "GT.Scene.tick.stageLists", static_cast<uint32>( stage._listBatch.size() ) ); // 스테이지의 함수 호출 단위 수 — 항목 수보다 작을수록 잘 묶였다
                if ( stage._listEdge.empty() == false )
                    dispatchStageGraph( stage );
                else
                    (void)dispatchBatchLists( stage._listBatch, stage._group );
            }
        }
    }

    void SceneTickScheduler::tickGroupModes( uint32 group )
    {
        const vector<TickObjectEntry>&    listTask  = _tickRegistry.getEntries( group );
        const vector<TickObjectEntry>&    listMain  = _tickRegistry.getMainEntries( group );
        const vector<TickRegistry::Wave>& listWave  = _tickRegistry.getWaves( group );
        const uint32                      taskCount = static_cast<uint32>( listTask.size() );

        // 일괄 경로를 끈 기준 길은 칸 목록 한 번의 포크-조인이다(예전 길 그대로 — 동등성 테스트가 이것과 파도 길을 맞댄다).
        if ( _tickRegistry.isBatchPathEnabled() == false )
        {
            if ( taskCount == 0 )
                return;
            SW_PROFILE_COUNT( "GT.Scene.tick.objectEntries", taskCount );
            EntryTask job{ listTask.data(), makeDispatch( ++_dispatchOrdinal, static_cast<uint8>( group ) ) };
            SceneTickSchedulerInternal::dispatch( taskCount, SW_DELEGATE_METHOD( ParallelBlockDelegate, &EntryTask::tickRange, &job ) );
            return;
        }

        // Task 모드: 오브젝트마다 태스크 하나를 먼저 띄운다 — 파도 장벽에 묶이지 않고 파도와 겹쳐 돈다. 작업 풀이 없으면(엔진 없는 테스트) 파도 뒤에 차례로 돈다.
        const TaskSubsystem* const pTasks      = engine::EngineScopeUtil::findSubsystem<TaskSubsystem>();
        const bool                 bAsyncTask  = taskCount > 0 && pTasks != nullptr && pTasks->getWorkerCount() > 0;
        const uint32               taskOrdinal = ++_dispatchOrdinal;
        TaskGroupHandle            taskStage{};
        if ( bAsyncTask )
        {
            TaskSubsystem& taskManager = engine::EngineScopeUtil::getSubsystem<TaskSubsystem>();
            _listEntryTask.clear();
            _listEntryTask.resize( taskCount ); // 태스크가 원소 주소를 들므로 띄우기 전에 크기를 정한다
            taskStage = taskManager.createTaskGroup();
            TaskSubsystem::SubmitBatch batch{ taskManager }; // 모두 넣은 뒤 한 번만 깨운다 — 오브젝트마다 깨우면 깨우기가 오브젝트 수만큼 게임 스레드에 든다
            for ( uint32 index = 0; index < taskCount; ++index )
            {
                EntryTask& task   = _listEntryTask[index];
                task              = EntryTask{ &listTask[index], makeDispatch( taskOrdinal, static_cast<uint8>( group ) ) };
                TaskHandle handle = taskManager.emplaceTask( "GT.Scene.tick.task", SW_DELEGATE_METHOD( TaskDelegate, &EntryTask::run, &task ) );
                taskStage.addTask( handle );
                batch.submit( handle );
            }
        }

        // Batch 모드: 파도 키 순으로 파도마다 한 번의 포크-조인 — 사이가 장벽이라 한 오브젝트의 앞 파도 항목이 다음 파도 항목보다 먼저다.
        uint32 elementCount = 0;
        for ( const TickRegistry::Wave& wave : listWave )
        {
            const uint32 waveCount = dispatchBatchLists( wave._listBatch, group );
            if ( waveCount == 0 )
                continue;
            elementCount += waveCount;
            SW_PROFILE_COUNT( "GT.Scene.tick.waves", 1 ); // 프레임당 장벽 수 — 규모와 무관한 구조 지표
        }
        SW_PROFILE_COUNT( "GT.Scene.tick.batchElements", elementCount );

        if ( bAsyncTask )
        {
            engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().joinTaskGroup( taskStage, "SceneTickScheduler" );
        }
        else if ( taskCount > 0 )
        {
            // 작업 풀이 없어 차례로 돌 뿐 Task 모드의 약속(병렬)은 같다 — 병렬 그룹을 건다.
            const EntryTask job{ listTask.data(), makeDispatch( taskOrdinal, static_cast<uint8>( group ) ) };
            job.tickRange( 0, taskCount );
        }
        SW_PROFILE_COUNT( "GT.Scene.tick.taskEntries", taskCount );

        // Main 모드: 게임 스레드에서 차례로 — 메인 전용 API 를 만지는 틱이 워커로 새지 않는다.
        const uint32 mainCount = static_cast<uint32>( listMain.size() );
        if ( mainCount > 0 )
        {
            SW_PROFILE_COUNT( "GT.Scene.tick.mainEntries", mainCount );
            // 병렬 그룹을 걸지 않는다 — Main 모드는 게임 스레드에서 차례로 돌아 남 읽기를 허용한다.
            const EntryTask job{ listMain.data(), makeDispatch( ++_dispatchOrdinal, TickThreadState::kNoParallelTick ) };
            job.tickRange( 0, mainCount );
        }
    }

    uint32 SceneTickScheduler::dispatchBatchLists( const vector<TickBatchList>& listBatch, uint32 group )
    {
        uint32 totalCount = 0;
        _listBatchStart.clear();
        for ( const TickBatchList& batchList : listBatch )
        {
            _listBatchStart.push_back( totalCount );
            totalCount += static_cast<uint32>( batchList._listElement.size() );
        }
        _listBatchStart.push_back( totalCount );
        if ( totalCount == 0 )
            return 0;
        SceneTickSchedulerInternal::BatchListTick job{ listBatch.data(), _listBatchStart.data(), static_cast<uint32>( listBatch.size() ),
                                                       makeDispatch( ++_dispatchOrdinal, static_cast<uint8>( group ) ) };
        SceneTickSchedulerInternal::dispatch( totalCount, SW_DELEGATE_METHOD( ParallelBlockDelegate, &SceneTickSchedulerInternal::BatchListTick::tickRange, &job ) );
        return totalCount;
    }

    void SceneTickScheduler::dispatchStageGraph( const TickStage& stage )
    {
        SW_PROFILE_SCOPE( "GT.Scene.tick.stageGraph" );
        const uint32 itemCount = static_cast<uint32>( stage._listBatch.size() );
        SW_ASSERT( itemCount == stage._listItem.size() ); // 간선 있는 스테이지는 항목마다 목록 하나다(`TickStageGraph::refreshStageBatches`)

        const vector<uint32>& listOrder = stage._listRunOrder; // 위상 순서는 스테이지를 고칠 때 한 번 정했다(`TickStageGraph::refreshStageBatches`)
        SW_ASSERT( listOrder.size() == itemCount );

        const uint32 firstOrdinal = _dispatchOrdinal + 1;
        _dispatchOrdinal += itemCount;
        _listStageItemTask.clear();
        _listStageItemTask.resize( itemCount ); // 태스크가 원소 주소를 들므로 띄우기 전에 크기를 정한다
        for ( uint32 rank = 0; rank < itemCount; ++rank )
        {
            _listStageItemTask[listOrder[rank]] = StageItemTask{ &stage._listBatch[listOrder[rank]], makeDispatch( firstOrdinal + rank, stage._group ) };
        }

        // 작업 풀이 없으면(엔진 없는 테스트) 위상 순으로 이 스레드가 돈다.
        const TaskSubsystem* const pTasks = engine::EngineScopeUtil::findSubsystem<TaskSubsystem>();
        const bool                 bAsync = pTasks != nullptr && pTasks->getWorkerCount() > 0;
        if ( bAsync == false )
        {
            for ( const uint32 index : listOrder )
            {
                _listStageItemTask[index].run();
            }
            return;
        }

        TaskSubsystem&  taskManager = engine::EngineScopeUtil::getSubsystem<TaskSubsystem>();
        TaskGroupHandle taskStage   = taskManager.createTaskGroup();
        // 간선 있는 스테이지마다 프레임마다 돈다 — 항목 핸들은 인라인 버퍼에 든다(스테이지마다 힙을 잡지 않는다).
        static constexpr size_t                         kInlineStageItemCount = 64;
        small_vector<TaskHandle, kInlineStageItemCount> listHandle( itemCount );
        for ( uint32 index = 0; index < itemCount; ++index )
        {
            listHandle[index] = taskManager.emplaceTask( "GT.Scene.tick.stageTask", SW_DELEGATE_METHOD( TaskDelegate, &StageItemTask::run, &_listStageItemTask[index] ) );
            taskStage.addTask( listHandle[index] );
        }
        for ( const TickStage::Edge& edge : stage._listEdge )
        {
            // 레지스트리가 DAG 로 지었으니 거절(순환)은 결함이다 — 걸지 못한 간선은 순서가 깨진다.
            [[maybe_unused]] const bool bLinked = listHandle[edge._target].runAfter( listHandle[edge._source] );
            SW_ASSERT( bLinked );
        }
        {
            TaskSubsystem::SubmitBatch batch{ taskManager }; // 모두 넣은 뒤 한 번만 깨운다. 기다리기 전에 닫혀야 한다
            for ( const TaskHandle& handle : listHandle )
            {
                batch.submit( handle );
            }
        }
        taskManager.joinTaskGroup( taskStage, "SceneTickScheduler" );
    }

    void SceneTickScheduler::applyStageTransforms()
    {
        // 부른 순서: 계층 변경(attach · detach)이 이번 단계에서 미뤄졌으면 그 뒤에 부른 쓰기는 그 변경 뒤에 적용돼야 한다(`KeepWorld` 는
        // 붙이기 전 월드에서 로컬을 다시 구한다). 구조 변경은 단계 끝에서만 돌므로, 그때부터는 쓰기도 단계 끝까지 둔다.
        if ( _pStructuralChangeBuffer->hasDeferredHierarchyChange() )
            return;
        SW_PROFILE_SCOPE( "GT.Scene.tick.stageTransforms" ); // 적용 횟수는 이 구간의 호출 수다(런타임 칸으로 세지 않는다)
        // 스테이지 사이엔 워커가 돌지 않는다 — 틱 뒤 적용과 같은 길(대기 칸 → 쓰기 큐 → 잎 루트 합성 · 더티 루트)에 플러시까지 해서
        // 다음 스테이지가 로컬 · 월드 값을 모두 읽게 한다. 동결은 그대로다(구조 변경 · 스폰은 여전히 단계 끝).
        _pHierarchy->applyTickWrites( *_pPrimitiveRegistry );
        if ( _pHierarchy->hasDirty() )
            _pHierarchy->flush();
    }
} // namespace sw
