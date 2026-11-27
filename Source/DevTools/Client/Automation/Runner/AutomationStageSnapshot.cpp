#include "pch.h"

#include "DevTools/Client/Automation/Runner/AutomationStageSnapshot.h"

#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Config/GameTimeScaleSubsystem.h"
#include "Engine/Console/DebugHUDRegistrySubsystem.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Graphics/Debug/GPUPixelInspectorSubsystem.h"
#include "Engine/Input/InputSubsystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"

namespace sw
{
    namespace
    {
        struct AutomationStageSnapshotInternal
        {
            static void addState( AutomationStageSnapshot& snapshot, string_view name, string_view state )
            {
                snapshot._listEntry.push_back( AutomationStageSnapshotEntry{ string( name ), string( state ), nullopt } );
            }

            static void addCount( AutomationStageSnapshot& snapshot, string_view name, uint64 count )
            {
                snapshot._listEntry.push_back( AutomationStageSnapshotEntry{ string( name ), string{}, count } );
            }
        };
    } // namespace

    AutomationStageSnapshot AutomationStageSnapshot::capture( bool bCountOwned )
    {
        using Internal = AutomationStageSnapshotInternal;
        AutomationStageSnapshot snapshot;

        // 게임 인스턴스 수명 서비스 — 경계가 비운 뒤다. 남은 이름이 있으면 그 서비스의 비우기가 빠뜨린 것이다.
        vector<Subsystem*> listSubsystem;
        engine::collectInitializedSubsystems( listSubsystem );
        for ( const Subsystem* const pSubsystem : listSubsystem )
        {
            const utf8* const pState = pSubsystem->findGameInstanceState();
            if ( pState != nullptr )
                Internal::addState( snapshot, pSubsystem->getSubsystemName(), pState );
        }

        // 프로세스 수명이지만 건 쪽이 게임과 함께 풀어야 하는 것.
        Internal::addCount( snapshot, "GameTimeScaleSubsystem pause requests", engine::getSubsystem<GameTimeScaleSubsystem>().getPauseRequestCount() );
        Internal::addCount( snapshot, "SceneSubsystem loaded scenes", engine::getSubsystem<SceneSubsystem>().getLoadedScenes().size() );
        if ( engine::getSubsystem<DebugHUDRegistrySubsystem>().getTarget().isValid() )
            Internal::addState( snapshot, "DebugHUDRegistrySubsystem", "a target object" );
        if ( engine::getSubsystem<InputSubsystem>().isVirtualInputAttached() )
            Internal::addState( snapshot, "InputSubsystem", "an attached virtual input" );
        string                                  attachment;
        const GPUPixelInspectorSubsystem* const pInspector = engine::findSubsystem<GPUPixelInspectorSubsystem>();
        if ( pInspector != nullptr && pInspector->findVisualizedAttachment( attachment ) )
            Internal::addState( snapshot, "GPUPixelInspectorSubsystem", "a visualized attachment" );
        if ( bCountOwned )
        {
            Internal::addCount( snapshot, "EventDispatcherSubsystem subscribers", engine::getSubsystem<EventDispatcherSubsystem>().getSubscriberCount() );
            // 플레이 오브젝트의 주인은 씬이다 — 연 씬은 위에서 세었고, 씬 밖의 씬은 미리보기뿐이며 만든 컴포넌트가 내린다. 트랜스폼 칸 수는 세지 않는다(리플렉션 기본 개체 같은
            // 프로세스 수명 캐시가 주인인 칸이 섞인다).
            Internal::addCount( snapshot, "SceneSubsystem preview scenes", engine::getSubsystem<SceneSubsystem>().getPreviewScenes().size() );
        }
        return snapshot;
    }

    const AutomationStageSnapshotEntry* AutomationStageSnapshot::findEntry( string_view name ) const
    {
        for ( const AutomationStageSnapshotEntry& entry : _listEntry )
        {
            if ( entry._name == name )
                return &entry;
        }
        return nullptr;
    }

    vector<string> AutomationStageSnapshot::describeLeaks( const AutomationStageSnapshot& baseline, const AutomationStageSnapshot& current )
    {
        vector<string> listLeak;
        for ( const AutomationStageSnapshotEntry& entry : current._listEntry )
        {
            const AutomationStageSnapshotEntry* const pBefore = baseline.findEntry( entry._name );
            StringBuilder<constant::buffer::kMax256>  line;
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
