#include "pch.h"

#include "Editor/Viewport/Model/EditorDebugHUDViewModel.h"

#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/World/Scene/DevSceneIterationAccess.h"
#include "Dev/Tools/Client/DebugHUD/DebugHUDSubsystem.h"
#include "Dev/Tools/Console/DebugHUDSectionLines.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw::editor
{
    namespace
    {
        struct EditorDebugHUDViewModelInternal
        {
            /** @brief 섹션 본문을 다시 부르는 간격입니다(게임 HUD 와 같은 4 Hz). */
            static constexpr Duration kRefreshInterval = Duration::fromMilliseconds( 250 );
        };
    } // namespace

    EditorDebugHUDViewModel::EditorDebugHUDViewModel()
        : _listSlot{}
        , _registryRevision{ UINT64_MAX }
        , _refreshTimer{}
        , _skippedProfilerSectionCount{ 0 }
        , _followedSelectionRevision{ UINT64_MAX }
    {
    }

    EditorDebugHUDViewModel::~EditorDebugHUDViewModel() = default;

    void EditorDebugHUDViewModel::update( float32 deltaSeconds )
    {
        if ( _registryRevision != editor::EditorSubsystem::getSubsystem<DebugHUDRegistrySubsystem>().getRevision() )
        {
            rebuildSlots();
            _refreshTimer = Duration::zero();
        }
        _refreshTimer -= Duration::fromSeconds( deltaSeconds );
        if ( _refreshTimer <= Duration::zero() )
        {
            refresh();
            _refreshTimer = EditorDebugHUDViewModelInternal::kRefreshInterval;
        }
    }

    void EditorDebugHUDViewModel::rebuildSlots()
    {
        // 남는 섹션의 쓰개(줄 문자열 용량)는 그대로 옮긴다.
        vector<SectionSlot> listOld;
        listOld.swap( _listSlot );
        for ( const DebugHUDSectionRegistration* pSection : editor::EditorSubsystem::getSubsystem<DebugHUDRegistrySubsystem>().getSections() )
        {
            SectionSlot slot{ pSection, nullptr };
            for ( SectionSlot& old : listOld )
            {
                if ( old._pRegistration == pSection )
                    slot._pWriter = std::move( old._pWriter );
            }
            if ( slot._pWriter == nullptr )
                slot._pWriter = make_unique<DebugHUDSectionWriter>( DevSceneIterationAccess::getKey() );
            _listSlot.push_back( std::move( slot ) );
        }
        _registryRevision = editor::EditorSubsystem::getSubsystem<DebugHUDRegistrySubsystem>().getRevision();
    }

    void EditorDebugHUDViewModel::followSelection()
    {
        const EditorSelectionSubsystem& selection = editor::EditorFocusUtil::getMainSceneSelection();
        if ( selection.getRevision() == _followedSelectionRevision )
            return;
        _followedSelectionRevision        = selection.getRevision();
        const GameObject* const pSelected = selection.getPrimaryObject();
        if ( pSelected != nullptr )
            editor::EditorSubsystem::getSubsystem<DebugHUDRegistrySubsystem>().setTarget( pSelected->getHandle() );
    }

    void EditorDebugHUDViewModel::refresh()
    {
        followSelection();
        const bool bProfilerOn       = editor::EditorSubsystem::getSubsystem<FrameProfilerSubsystem>().isEnabled();
        _skippedProfilerSectionCount = 0;
        for ( SectionSlot& slot : _listSlot )
        {
            slot._pWriter->reset();
            if ( DebugHUDSubsystem::isSectionShown( *slot._pRegistration ) == false )
                continue;
            if ( slot._pRegistration->hasFlag( DebugHUDSectionFlag::UsesFrameProfiler ) && bProfilerOn == false )
            {
                ++_skippedProfilerSectionCount;
                continue;
            }
            DebugHUDSectionLines::write( *slot._pRegistration, *slot._pWriter );
        }
    }
} // namespace sw::editor
