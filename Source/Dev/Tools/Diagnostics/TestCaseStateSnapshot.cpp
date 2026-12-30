#include "pch.h"

#include "Dev/Tools/Diagnostics/TestCaseStateSnapshot.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Hash/Hash.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Task/TaskSubsystem.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Diagnostics/Interface/EngineStateCounts.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kTestCaseStateField{};
        template <>
        constexpr PrivateField<&DeterministicRunPolicy::_fixedFrameDelta> kTestCaseStateField<struct FixedFrameDelta>{};
        template <>
        constexpr PrivateField<&DeterministicRunPolicy::_clockStart> kTestCaseStateField<struct ClockStart>{};
        template <>
        constexpr PrivateField<&DeterministicRunPolicy::_unixStart> kTestCaseStateField<struct UnixStart>{};

        struct TestCaseStateSnapshotInternal
        {
            static void addGrowth( vector<string>& outListLeak, string_view name, uint64 before, uint64 after )
            {
                if ( after <= before )
                    return;
                StringBuilder<constant::buffer::kMax256>::emplaceFormatTo( outListLeak, "%#: %# -> %#", name, before, after );
            }

            static void addChange( vector<string>& outListLeak, string_view name, uint64 before, uint64 after )
            {
                if ( after != before )
                    outListLeak.emplace_back( name );
            }

            static uint64 hashTexts( const vector<string>& listText )
            {
                uint64 hash = 0;
                for ( const string& text : listText )
                {
                    hash = Hash::compute<HashAlgorithm::Local>( hash, Hash::compute<HashAlgorithm::Local>( text ) );
                }
                return hash;
            }

            /** @brief 결정적 실행 정책 칸 모두의 해시입니다. 케이스 사이에 정책이 새지 않았는지 본다. */
            static uint64 hashPolicy( const DeterministicRunPolicy& policy )
            {
                const uint64 flags    = uint64{ policy.shouldFinishAssetJobsEachFrame() } | ( uint64{ policy.shouldWaitForAnimationClips() } << 1 ) |
                                        ( uint64{ policy.shouldFreezeEnvironmentTime() } << 2 ) | ( uint64{ policy.shouldSkipLoadingScreenMinimum() } << 3 );
                const uint64 pointers = Hash::compute<HashAlgorithm::Local>( reinterpret_cast<uintptr_t>( policy.getClock().findBorrowedClock() ),
                                                                             reinterpret_cast<uintptr_t>( policy.getFrameBarrier() ) );
                const uint64 times    = Hash::compute<HashAlgorithm::Local>( kTestCaseStateField<FixedFrameDelta>.read( policy ).toNanoseconds(),
                                                                             kTestCaseStateField<ClockStart>.read( policy ).count(),
                                                                             kTestCaseStateField<UnixStart>.read( policy ).value_or( UnixMilliseconds{} ).count() );
                return Hash::compute<HashAlgorithm::Local>( flags, times, pointers );
            }
        };
    } // namespace

    TestCaseStateSnapshot::TestCaseStateSnapshot()
        : _before{}
        , _listVariable{}
        , _listVariableName{}
        , _listVariableText{}
        , _listSubsystemScratch{}
        , _listDomainScratch{}
        , _listKnownState{}
        , _variableGeneration{ 0 }
        , _bStarted{ SW_FALSE }
    {
    }

    uint64 TestCaseStateSnapshot::hashVariables()
    {
        const uint64 generation = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().getRegistrationGeneration();
        if ( generation != _variableGeneration || _listVariable.empty() )
        {
            _variableGeneration = generation;
            collectVariableList();
        }
        uint64 hash = 0;
        for ( const GlobalVariableInfo* pInfo : _listVariable )
        {
            hash = Hash::compute<HashAlgorithm::Local>( hash, pInfo->computeValueHash() );
        }
        return hash;
    }

    void TestCaseStateSnapshot::refreshVariableTexts( vector<string>* pOutListLeak )
    {
        vector<string> listText;
        listText.reserve( _listVariable.size() );
        for ( size_t index = 0; index < _listVariable.size(); ++index )
        {
            listText.push_back( _listVariable[index]->getValueAsString() );
            if ( pOutListLeak == nullptr || listText.back() == _listVariableText[index] )
                continue;
            StringBuilder<constant::buffer::kMax256>::emplaceFormatTo( *pOutListLeak, "global variable %#: '%#' -> '%#'", _listVariable[index]->_name, _listVariableText[index], listText.back() );
        }
        _listVariableText = std::move( listText );
    }

    void TestCaseStateSnapshot::collectVariableList()
    {
        // 케이스 도중 등록이 바뀌어도(모듈 올림 · 내림) 그 케이스가 바꾼 값을 지금 값으로 덮으면 흘림을 놓친다 — 남은 이름은 앞 기준 글을 잇는다.
        engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().collectVariables( _listVariable );
        vector<string> listName;
        vector<string> listText;
        listName.reserve( _listVariable.size() );
        listText.reserve( _listVariable.size() );
        unordered_map<string, size_t> mapPreviousIndex; // 이름마다 찾기를 선형으로 하면 변수 수의 제곱이다
        mapPreviousIndex.reserve( _listVariableName.size() );
        for ( size_t index = 0; index < _listVariableName.size(); ++index )
        {
            mapPreviousIndex.emplace( _listVariableName[index], index );
        }
        for ( const GlobalVariableInfo* pInfo : _listVariable )
        {
            listName.push_back( pInfo->_name );
            const auto previous = mapPreviousIndex.find( pInfo->_name );
            listText.push_back( previous != mapPreviousIndex.end() ? _listVariableText[previous->second] : pInfo->getValueAsString() );
        }
        _listVariableName = std::move( listName );
        _listVariableText = std::move( listText );
    }

    void TestCaseStateSnapshot::collectNewStates( vector<string>& outListState )
    {
        _listSubsystemScratch.clear();
        engine::EngineScopeUtil::collectInitializedSubsystems( _listSubsystemScratch );
        for ( const Subsystem* const pSubsystem : _listSubsystemScratch )
        {
            const utf8* const pState = pSubsystem->findGameInstanceStateName();
            if ( pState == nullptr )
                continue;
            StringBuilder<constant::buffer::kMax256> line;
            line.appendFormat( "%#: %#", pSubsystem->getSubsystemName(), pState );
            const string text = line.toString();
            if ( VectorUtil::addUnique( _listKnownState, text ) == false )
                continue;
            outListState.push_back( text );
        }
    }

    TestCaseStateSnapshot::Snapshot TestCaseStateSnapshot::capture()
    {
        using Internal               = TestCaseStateSnapshotInternal;
        const SceneSubsystem& scenes = engine::EngineScopeUtil::getSubsystem<SceneSubsystem>();
        Snapshot              snapshot;
        snapshot._subscriberCount   = EngineStateCounts::countSubscribers( engine::EngineScopeUtil::getSubsystem<EventDispatcherSubsystem>() );
        snapshot._commandCount      = engine::EngineScopeUtil::getSubsystem<DevCommandRegistrySubsystem>().getCount();
        snapshot._pauseRequestCount = EngineStateCounts::countPauseRequests( engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>() );
        snapshot._sceneCount        = scenes.getLoadedScenes().size() + scenes.getPreviewScenes().size();
        _listDomainScratch.clear();
        engine::EngineScopeUtil::getSubsystem<AssetPaths>().collectMountedDiskDomains( _listDomainScratch );
        snapshot._domainHash              = Internal::hashTexts( _listDomainScratch );
        snapshot._tagHash                 = Internal::hashTexts( engine::EngineScopeUtil::getSubsystem<AssetTags>().capture().getTags() );
        snapshot._policyHash              = Internal::hashPolicy( engine::EngineScopeUtil::getSubsystem<DeterministicRunSubsystem>().getPolicy() );
        snapshot._variableHash            = hashVariables();
        snapshot._scratchCompositionCount = engine::EngineScopeUtil::getSubsystem<AssetComposition>().countUnderDomain( test::kScratchDomain );
        snapshot._taskCount               = engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().getActiveTaskCount();
        return snapshot;
    }

    void TestCaseStateSnapshot::beginCase()
    {
        _before = capture();
        if ( _bStarted == SW_TRUE )
            return;
        _bStarted = SW_TRUE;
        vector<string> listState; // 첫 케이스 앞에 이미 있는 것은 엔진의 것이다
        collectNewStates( listState );
    }

    void TestCaseStateSnapshot::endCase( vector<string>& outListLeak )
    {
        using Internal       = TestCaseStateSnapshotInternal;
        TaskSubsystem& tasks = engine::EngineScopeUtil::getSubsystem<TaskSubsystem>();
        // 결과를 돌려준 태스크도 잠깐은 남은 수에 있다 — 빠지기를 기다린다. 케이스가 흘린 비동기 일도 여기서 끝나 그 로그가 이 케이스의 것이 된다.
        const bool bTasksDone = tasks.getActiveTaskCount() <= _before._taskCount || test::TestRunner::waitUntil( [&tasks, this]
        { return tasks.getActiveTaskCount() <= _before._taskCount; } );
        if ( bTasksDone == false )
            StringBuilder<constant::buffer::kMax256>::emplaceFormatTo( outListLeak, "tasks still running: %# -> %# (%#)", _before._taskCount, tasks.getActiveTaskCount(), tasks.describeUnfinishedTask() );
        const Snapshot after = capture();
        Internal::addGrowth( outListLeak, "event subscribers", _before._subscriberCount, after._subscriberCount );
        Internal::addGrowth( outListLeak, "dev commands", _before._commandCount, after._commandCount );
        Internal::addGrowth( outListLeak, "pause requests", _before._pauseRequestCount, after._pauseRequestCount );
        Internal::addGrowth( outListLeak, "scenes of the engine scene manager", _before._sceneCount, after._sceneCount );
        Internal::addGrowth( outListLeak, "asset composition records under the test domain", _before._scratchCompositionCount, after._scratchCompositionCount );
        Internal::addChange( outListLeak, "mounted disk domains changed", _before._domainHash, after._domainHash );
        Internal::addChange( outListLeak, "asset tags changed", _before._tagHash, after._tagHash );
        Internal::addChange( outListLeak, "deterministic run policy changed", _before._policyHash, after._policyHash );
        if ( after._variableHash != _before._variableHash )
            refreshVariableTexts( &outListLeak );
        collectNewStates( outListLeak );
    }
} // namespace sw
