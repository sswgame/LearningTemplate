#include "pch.h"

#include "Editor/Panels/Diagnostics/Profiler/Model/ProfilerViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Diagnostics/MemoryProfiler.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/Profiling/Memory/RHIMemoryReport.h"
#include "Dev/Tools/World/Interface/DevSceneIterationAccess.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/NetPlay/EditorNetPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/View/EditorRenderViewSubsystem.h"
#include "Editor/Panels/Diagnostics/Profiler/Model/EditorTracyLauncher.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/Scene.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 호출 스택 표를 다시 뜨는 주기입니다. 프레임마다 뜨면 표 전체를 복사 · 정렬하고 그동안 할당이 잠금을 기다린다. */
        constexpr Duration kTopCallStackInterval = Duration::fromMilliseconds( 500 );
    } // namespace

    ProfilerViewModel::ProfilerViewModel()
        : _tracyError{}
    {
    }

    MemoryProfiler* ProfilerViewModel::findMemoryProfiler()
    {
        return editor::EditorSubsystem::findSubsystem<MemoryProfiler>();
    }

    bool ProfilerViewModel::gatherMemory( ProfilerMemoryViewState& outState )
    {
        outState._listTag.clear(); // 행 저장소는 다시 쓴다
        MemoryProfiler* pProfiler = findMemoryProfiler();
        if ( pProfiler == nullptr )
            return false;
        outState._liveBytes         = pProfiler->getLiveAllocatedBytes();
        outState._bTracking         = pProfiler->isTrackingEnabled() ? SW_TRUE : SW_FALSE;
        outState._bDetailedTracking = pProfiler->isDetailedTrackingEnabled() ? SW_TRUE : SW_FALSE;
        outState._bLeakSpanOpen     = pProfiler->getLeakSpan().isOpen() ? SW_TRUE : SW_FALSE;
        for ( const MemoryTag tag : pProfiler->makeTagOrderByLiveBytes() )
        {
            const MemoryProfileStats stats = pProfiler->getStats( tag );
            if ( tag != MemoryTag::Unknown && stats._totalAllocatedBytes == 0 )
                continue;
            outState._listTag.push_back( ProfilerMemoryViewState::TagRow{ tag, stats } );
        }
        return true;
    }

    void ProfilerViewModel::gatherTopCallStacks( ProfilerMemoryViewState& outState )
    {
        const MemoryProfiler* pProfiler = findMemoryProfiler();
        if ( pProfiler == nullptr )
            return;
        const MonotonicNanoseconds now    = MonotonicClock::now();
        const bool                 bFresh = outState._listTopStack.empty() == false && now - outState._topStackTime < kTopCallStackInterval;
        if ( bFresh )
            return;
        outState._listTopStack = pProfiler->getTopCallStacks();
        outState._topStackTime = now;
        outState._mapStackText.clear(); // 못 푼 채 주소만 남은 글과 모듈 리로드 전 주소의 글이 남지 않는다
    }

    void ProfilerViewModel::setMemoryTracking( bool bEnabled )
    {
        if ( MemoryProfiler* pProfiler = findMemoryProfiler() )
            pProfiler->setTrackingEnabled( bEnabled );
    }

    void ProfilerViewModel::setDetailedMemoryTracking( bool bEnabled )
    {
        if ( MemoryProfiler* pProfiler = findMemoryProfiler() )
            pProfiler->setDetailedTrackingEnabled( bEnabled );
    }

    void ProfilerViewModel::restartLeakSpan( LeakSpanReport& outReport )
    {
        MemoryProfiler* pProfiler = findMemoryProfiler();
        if ( pProfiler == nullptr )
            return;
        MemoryProfiler::LeakSpan& leakSpan = pProfiler->getLeakSpan();
        if ( leakSpan.isOpen() )
            outReport = leakSpan.close();
        leakSpan.open( LeakSpanDetail::FullStacks );
    }

    IRHIDevice* ProfilerViewModel::findRHIDevice()
    {
        return editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>().getRHIDevice();
    }

    bool ProfilerViewModel::gatherGPUMemory( ProfilerGPUMemoryViewState& outState )
    {
        const IRHIDevice* const pDevice = findRHIDevice();
        if ( pDevice == nullptr )
            return false;
        const RHIMemoryTracker& tracker = pDevice->getMemoryTracker();
        outState._backendName           = pDevice->getBackendName();
        outState._summary               = tracker.makeSummary();
        outState._listRow.clear();
        // 로그 보고와 같은 순서(바이트가 큰 항목부터)와 같은 이름을 쓴다.
        for ( const RHIMemoryType type : RHIMemoryReport::makeTypeOrderByLiveBytes( tracker ) )
        {
            outState._listRow.push_back( ProfilerGPUMemoryViewState::Row{ type, tracker.getStats( type ) } );
        }
        return true;
    }

    uint32 ProfilerViewModel::getWorkerCount()
    {
        return editor::EditorSubsystem::getSubsystem<TaskSubsystem>().getWorkerCount();
    }

    AbsolutePath ProfilerViewModel::takeMergedNetPlayTrace()
    {
        return editor::EditorSubsystem::getSubsystem<EditorNetPlaySessionSubsystem>().takeUnopenedMergedTrace();
    }

    void ProfilerViewModel::gatherScene( ProfilerSceneViewState& outState ) const
    {
        Scene*             pScene   = editor::EditorSceneUtil::getActiveScene();
        GameObjectManager* pManager = pScene != nullptr ? pScene->getObjectManager() : nullptr;
        // 구조 세대는 오브젝트 · 컴포넌트를 붙이고 떼고 지울 때 오른다(`GameObject::addComponent` 등). 같은 세대면 집계가 그대로라 프레임마다 씬 전체를 훑지 않는다.
        const bool bGathered = outState._bHasScene == SW_TRUE && pManager != nullptr;
        if ( bGathered && outState._structureGeneration == pManager->getStructureGeneration() )
            return;
        outState._listRow.clear(); // 행 저장소는 다시 쓴다
        outState._objectCount         = 0;
        outState._rootCount           = 0;
        outState._componentCount      = 0;
        outState._structureGeneration = 0;
        outState._bHasScene           = SW_FALSE;
        if ( pManager == nullptr )
            return;
        outState._bHasScene           = SW_TRUE;
        outState._structureGeneration = pManager->getStructureGeneration();

        // 타입 이름으로 묶으므로 게임 · 키트의 컴포넌트도 표에 나온다. 한 오브젝트에 같은 타입이 여럿이면 그 수만큼 센다("Active Instances").
        // 키는 타입 포인터다 — 컴포넌트마다 이름 글을 만들어 글 키 맵을 찾지 않고 이름은 타입 수만큼만 만든다.
        unordered_map<const TypeInfo*, uint32> mapTypeToCount;
        pManager->forEachGameObject( DevSceneIterationAccess::getKey(), [&]( GameObject* pObject )
        {
            if ( pObject == nullptr )
                return;
            ++outState._objectCount;
            if ( pObject->getParent() == nullptr )
                ++outState._rootCount;
            pObject->forEachComponent( [&]( Component* pComp )
            {
                if ( pComp == nullptr )
                    return;
                ++outState._componentCount;
                const TypeInfo* pTypeInfo = pComp->getTypeInfo();
                if ( pTypeInfo != nullptr )
                    ++mapTypeToCount[pTypeInfo];
            } );
        } );

        outState._listRow.reserve( mapTypeToCount.size() );
        for ( const auto& [pTypeInfo, count] : mapTypeToCount )
        {
            outState._listRow.push_back( ProfilerSceneViewState::ComponentRow{ string{ pTypeInfo->_name.c_str() }, count } );
        }
        // 많은 것부터 보여 주고, 수가 같으면 이름순으로 둔다.
        VectorUtil::sort( outState._listRow, []( const ProfilerSceneViewState::ComponentRow& lhs, const ProfilerSceneViewState::ComponentRow& rhs )
        {
            if ( lhs._instanceCount != rhs._instanceCount )
                return lhs._instanceCount > rhs._instanceCount;
            return lhs._typeName < rhs._typeName;
        } );
    }

    void ProfilerViewModel::openTracyViewer()
    {
        const EditorTracyLaunchResult result = EditorTracyLauncher::openViewer();
        _tracyError                          = result == EditorTracyLaunchResult::Launched ? string{} : string{ LocalizedText::findEnum( result ) };
    }
} // namespace sw::editor
