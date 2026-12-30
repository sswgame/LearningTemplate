#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationScenarioSnapshot.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/Subsystem.h"

#include "Dev/Engine/Diagnostics/EngineStateCounts.h"
#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Rendering/Graphics/Diagnostics/GPUPixelInspectorSubsystem.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    namespace
    {
        struct AutomationScenarioSnapshotInternal
        {
            static void addState( AutomationScenarioSnapshot& snapshot, string_view name, string_view state )
            {
                snapshot._listEntry.push_back( AutomationScenarioSnapshot::Entry{ string( name ), string( state ), nullopt } );
            }

            static void addCount( AutomationScenarioSnapshot& snapshot, string_view name, uint64 count )
            {
                snapshot._listEntry.push_back( AutomationScenarioSnapshot::Entry{ string( name ), string{}, count } );
            }
        };
    } // namespace

    AutomationScenarioSnapshot AutomationScenarioSnapshot::capture( bool bCountOwned )
    {
        using Internal = AutomationScenarioSnapshotInternal;
        AutomationScenarioSnapshot snapshot;

        // 게임 인스턴스 수명 서비스 — 경계가 비운 뒤다. 남은 이름이 있으면 그 서비스의 비우기가 빠뜨린 것이다.
        vector<Subsystem*> listSubsystem;
        engine::EngineScopeUtil::collectInitializedSubsystems( listSubsystem );
        for ( const Subsystem* const pSubsystem : listSubsystem )
        {
            const utf8* const pState = pSubsystem->findGameInstanceStateName();
            if ( pState != nullptr )
                Internal::addState( snapshot, pSubsystem->getSubsystemName(), pState );
        }

        // 프로세스 수명이지만 건 쪽이 게임과 함께 풀어야 하는 것.
        Internal::addCount( snapshot, "GameTimeScaleSubsystem pause requests", EngineStateCounts::countPauseRequests( engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>() ) );
        Internal::addCount( snapshot, "SceneSubsystem loaded scenes", engine::EngineScopeUtil::getSubsystem<SceneSubsystem>().getLoadedScenes().size() );
        if ( engine::EngineScopeUtil::getSubsystem<DebugHUDRegistrySubsystem>().getTarget().isValid() )
            Internal::addState( snapshot, "DebugHUDRegistrySubsystem", "a target object" );
        if ( engine::EngineScopeUtil::getSubsystem<InputSubsystem>().isVirtualInputAttached() )
            Internal::addState( snapshot, "InputSubsystem", "an attached virtual input" );
        string                                  attachment;
        const GPUPixelInspectorSubsystem* const pInspector = engine::EngineScopeUtil::findSubsystem<GPUPixelInspectorSubsystem>();
        if ( pInspector != nullptr && pInspector->tryGetVisualizedAttachment( attachment ) )
            Internal::addState( snapshot, "GPUPixelInspectorSubsystem", "a visualized attachment" );
        if ( bCountOwned )
        {
            Internal::addCount( snapshot, "EventDispatcherSubsystem subscribers", EngineStateCounts::countSubscribers( engine::EngineScopeUtil::getSubsystem<EventDispatcherSubsystem>() ) );
            // 플레이 오브젝트의 주인은 씬이다 — 연 씬은 위에서 세었고, 씬 밖의 씬은 미리보기뿐이며 만든 컴포넌트가 내린다. 트랜스폼 칸 수는 세지 않는다(리플렉션 기본 개체 같은
            // 프로세스 수명 캐시가 주인인 칸이 섞인다).
            Internal::addCount( snapshot, "SceneSubsystem preview scenes", engine::EngineScopeUtil::getSubsystem<SceneSubsystem>().getPreviewScenes().size() );
        }
        return snapshot;
    }

    const AutomationScenarioSnapshot::Entry* AutomationScenarioSnapshot::findEntry( string_view name ) const
    {
        return VectorUtil::findBy<&Entry::_name>( _listEntry, name );
    }

    vector<string> AutomationScenarioSnapshot::describeLeaks( const AutomationScenarioSnapshot& baseline, const AutomationScenarioSnapshot& current )
    {
        vector<string> listLeak;
        for ( const Entry& entry : current._listEntry )
        {
            const Entry* const                       pBefore = baseline.findEntry( entry._name );
            StringBuilder<constant::buffer::kMax256> line;
            if ( entry._count.has_value() )
            {
                const bool bGrew = pBefore != nullptr && pBefore->_count.has_value() && *entry._count > *pBefore->_count;
                if ( bGrew == false )
                    continue;
                line.appendFormat( "%#: %# -> %#", entry._name, *pBefore->_count, *entry._count );
            }
            else
            {
                if ( pBefore != nullptr && pBefore->_state == entry._state )
                    continue;
                line.appendFormat( "%#: %#", entry._name, entry._state );
            }
            listLeak.emplace_back( line.view() );
        }
        return listLeak;
    }
} // namespace sw
