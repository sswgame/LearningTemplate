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

#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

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
        struct TestCaseStateSnapshotInternal
        {
            static void addGrowth( vector<string>& outLeaks, string_view name, uint64 before, uint64 after )
            {
                if ( after <= before )
                    return;
                StringBuilder<constant::buffer::kMax256>::emplaceFormatTo( outLeaks, "%#: %# -> %#", name, before, after );
            }

            static void addChange( vector<string>& outLeaks, string_view name, uint64 before, uint64 after )
            {
                if ( after != before )
                    outLeaks.emplace_back( name );
            }

            static uint64 hashTexts( const vector<string>& texts )
            {
                uint64 hash = 0;
                for ( const string& text : texts )
                {
                    hash = Hash::compute<HashAlgorithm::Local>( hash, Hash::compute<HashAlgorithm::Local>( text ) );
                }
                return hash;
            }
        };
    } // namespace

    TestCaseStateSnapshot::TestCaseStateSnapshot()
        : _before{}
        , _variables{}
        , _variableNames{}
        , _variableTexts{}
        , _subsystemScratchList{}
        , _domainScratchList{}
        , _knownStates{}
        , _variableGeneration{ 0 }
        , _bStarted{ SW_FALSE }
    {
    }

    uint64 TestCaseStateSnapshot::hashVariables()
    {
        const uint64 generation = engine::getSubsystem<GlobalVariableManager>().getRegistrationGeneration();
        if ( generation != _variableGeneration || _variables.empty() )
        {
            _variableGeneration = generation;
            collectVariableList();
        }
        uint64 hash = 0;
        for ( const GlobalVariableInfo* pInfo : _variables )
        {
            uint64 value = 0;
            switch ( pInfo->_type )
            {
                case GlobalVariableType::Boolean:
                {
                    value = pInfo->getValue<bool>() ? 1u : 0u;
                    break;
                }
                case GlobalVariableType::Int32:
                case GlobalVariableType::Enum:
                {
                    value = static_cast<uint64>( static_cast<int64>( pInfo->getValue<int32>() ) );
                    break;
                }
                case GlobalVariableType::Float:
                {
                    value = Hash::compute<HashAlgorithm::Local>( pInfo->getValue<float32>() );
                    break;
                }
                case GlobalVariableType::String:
                case GlobalVariableType::DiskPath:
                case GlobalVariableType::Secret:
                case GlobalVariableType::Count:
                {
                    value = Hash::compute<HashAlgorithm::Local>( pInfo->getValueAsString() ); // 비밀 값은 가린 글이라 바뀜을 보지 않는다
                    break;
                }
            }
            hash = Hash::compute<HashAlgorithm::Local>( hash, value );
        }
        return hash;
    }

    void TestCaseStateSnapshot::refreshVariableTexts( vector<string>* pOutLeaks )
    {
        vector<string> texts;
        texts.reserve( _variables.size() );
        for ( size_t index = 0; index < _variables.size(); ++index )
        {
            texts.push_back( _variables[index]->getValueAsString() );
            if ( pOutLeaks == nullptr || texts.back() == _variableTexts[index] )
                continue;
            StringBuilder<constant::buffer::kMax256>::emplaceFormatTo( *pOutLeaks, "global variable %#: '%#' -> '%#'", _variables[index]->_name, _variableTexts[index], texts.back() );
        }
        _variableTexts = std::move( texts );
    }

    void TestCaseStateSnapshot::collectVariableList()
    {
        // 케이스 도중 등록이 바뀌어도(모듈 올림 · 내림) 그 케이스가 바꾼 값을 지금 값으로 덮으면 흘림을 놓친다 — 남은 이름은 앞 기준 글을 잇는다.
        engine::getSubsystem<GlobalVariableManager>().collectVariables( _variables );
        vector<string> names;
        vector<string> texts;
        names.reserve( _variables.size() );
        texts.reserve( _variables.size() );
        unordered_map<string, size_t> previousIndexMap; // 이름마다 찾기를 선형으로 하면 변수 수의 제곱이다
        previousIndexMap.reserve( _variableNames.size() );
        for ( size_t index = 0; index < _variableNames.size(); ++index )
        {
            previousIndexMap.emplace( _variableNames[index], index );
        }
        for ( const GlobalVariableInfo* pInfo : _variables )
        {
            names.push_back( pInfo->_name );
            const auto previous = previousIndexMap.find( pInfo->_name );
            texts.push_back( previous != previousIndexMap.end() ? _variableTexts[previous->second] : pInfo->getValueAsString() );
        }
        _variableNames = std::move( names );
        _variableTexts = std::move( texts );
    }

    void TestCaseStateSnapshot::collectNewStates( vector<string>& outStates )
    {
        _subsystemScratchList.clear();
        engine::EngineScopeUtil::collectInitializedSubsystems( _subsystemScratchList );
        for ( const Subsystem* const pSubsystem : _subsystemScratchList )
        {
            const utf8* const pState = pSubsystem->findGameInstanceStateName();
            if ( pState == nullptr )
                continue;
            StringBuilder<constant::buffer::kMax256> line;
            line.appendFormat( "%#: %#", pSubsystem->getSubsystemName(), pState );
            const string text = line.toString();
            if ( VectorUtil::addUnique( _knownStates, text ) == false )
                continue;
            outStates.push_back( text );
        }
    }

    TestCaseStateSnapshot::Snapshot TestCaseStateSnapshot::capture()
    {
        using Internal               = TestCaseStateSnapshotInternal;
        const SceneSubsystem& scenes = engine::getSubsystem<SceneSubsystem>();
        Snapshot              snapshot;
        snapshot._subscriberCount   = engine::getSubsystem<EventDispatcherSubsystem>().getSubscriberCount();
        snapshot._commandCount      = engine::getSubsystem<DevCommandRegistrySubsystem>().getCount();
        snapshot._pauseRequestCount = engine::getSubsystem<GameTimeScaleSubsystem>().getPauseRequestCount();
        snapshot._sceneCount        = scenes.getLoadedScenes().size() + scenes.getPreviewScenes().size();
        _domainScratchList.clear();
        engine::getSubsystem<AssetPaths>().collectMountedDiskDomains( _domainScratchList );
        snapshot._domainHash              = Internal::hashTexts( _domainScratchList );
        snapshot._tagHash                 = Internal::hashTexts( engine::getSubsystem<AssetTags>().capture().getTags() );
        snapshot._policyHash              = engine::getSubsystem<DeterministicRunSubsystem>().getPolicy().makeHash();
        snapshot._variableHash            = hashVariables();
        snapshot._scratchCompositionCount = engine::getSubsystem<AssetComposition>().countUnderDomain( test::kScratchDomain );
        snapshot._taskCount               = engine::getSubsystem<TaskSubsystem>().getActiveTaskCount();
        return snapshot;
    }

    void TestCaseStateSnapshot::beginCase()
    {
        _before = capture();
        if ( _bStarted == SW_TRUE )
            return;
        _bStarted = SW_TRUE;
        vector<string> states; // 첫 케이스 앞에 이미 있는 것은 엔진의 것이다
        collectNewStates( states );
    }

    void TestCaseStateSnapshot::endCase( vector<string>& outLeaks )
    {
        using Internal       = TestCaseStateSnapshotInternal;
        TaskSubsystem& tasks = engine::getSubsystem<TaskSubsystem>();
        // 결과를 돌려준 태스크도 잠깐은 남은 수에 있다 — 빠지기를 기다린다. 케이스가 흘린 비동기 일도 여기서 끝나 그 로그가 이 케이스의 것이 된다.
        const bool bTasksDone = tasks.getActiveTaskCount() <= _before._taskCount || test::waitUntil( [&tasks, this]
        { return tasks.getActiveTaskCount() <= _before._taskCount; } );
        if ( bTasksDone == false )
            StringBuilder<constant::buffer::kMax256>::emplaceFormatTo( outLeaks, "tasks still running: %# -> %# (%#)", _before._taskCount, tasks.getActiveTaskCount(), tasks.describeUnfinishedTask() );
        const Snapshot after = capture();
        Internal::addGrowth( outLeaks, "event subscribers", _before._subscriberCount, after._subscriberCount );
        Internal::addGrowth( outLeaks, "dev commands", _before._commandCount, after._commandCount );
        Internal::addGrowth( outLeaks, "pause requests", _before._pauseRequestCount, after._pauseRequestCount );
        Internal::addGrowth( outLeaks, "scenes of the engine scene manager", _before._sceneCount, after._sceneCount );
        Internal::addGrowth( outLeaks, "asset composition records under the test domain", _before._scratchCompositionCount, after._scratchCompositionCount );
        Internal::addChange( outLeaks, "mounted disk domains changed", _before._domainHash, after._domainHash );
        Internal::addChange( outLeaks, "asset tags changed", _before._tagHash, after._tagHash );
        Internal::addChange( outLeaks, "deterministic run policy changed", _before._policyHash, after._policyHash );
        if ( after._variableHash != _before._variableHash )
            refreshVariableTexts( &outLeaks );
        collectNewStates( outLeaks );
    }
} // namespace sw
