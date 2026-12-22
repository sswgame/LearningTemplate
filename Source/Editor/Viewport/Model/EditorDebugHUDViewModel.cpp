#include "pch.h"

#include "Editor/Viewport/Model/EditorDebugHUDViewModel.h"

#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/World/Scene/DevSceneIterationAccess.h"
#include "Dev/Tools/Client/DebugHUD/DebugHUDSubsystem.h"
#include "Dev/Tools/Console/DebugHUDSectionLines.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"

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
        if ( _registryRevision != editor::getSubsystem<DebugHUDRegistrySubsystem>().getRevision() )
        {
            rebuildSlots();
            _refreshTimer = Duration::zero();
        }
        for ( SectionSlot& slot : _listSlot )
        {
            slot._pWriter->recordFrameSeconds( deltaSeconds );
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
        // 기록(프레임 시간)은 섹션마다 따로 들므로, 남는 섹션의 쓰개는 그대로 옮긴다.
        vector<SectionSlot> listOld;
        listOld.swap( _listSlot );
        for ( const DebugHUDSectionRegistration* pSection : editor::getSubsystem<DebugHUDRegistrySubsystem>().getSections() )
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
        _registryRevision = editor::getSubsystem<DebugHUDRegistrySubsystem>().getRevision();
    }

    void EditorDebugHUDViewModel::followSelection()
    {
        const EditorSelectionSubsystem& selection = editor::getMainSceneSelection();
        if ( selection.getRevision() == _followedSelectionRevision )
            return;
        _followedSelectionRevision        = selection.getRevision();
        const GameObject* const pSelected = selection.getPrimaryObject();
        if ( pSelected != nullptr )
            editor::getSubsystem<DebugHUDRegistrySubsystem>().setTarget( pSelected->getHandle() );
    }

    void EditorDebugHUDViewModel::refresh()
    {
        followSelection();
        const bool bProfilerOn       = editor::getSubsystem<FrameProfilerSubsystem>().isEnabled();
        _skippedProfilerSectionCount = 0;
        for ( SectionSlot& slot : _listSlot )
        {
            slot._pWriter->reset();
            if ( DebugHUDSubsystem::isSectionShown( *slot._pRegistration ) == false )
                continue;
            if ( ( slot._pRegistration->_flags & DebugHUDSectionFlag::kUsesFrameProfiler ) != 0 && bProfilerOn == false )
            {
                ++_skippedProfilerSectionCount;
                continue;
            }
            DebugHUDSectionLines::write( *slot._pRegistration, *slot._pWriter );
        }
    }
} // namespace sw::editor
