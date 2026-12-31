#include "pch.h"

#include "Editor/Viewport/Model/EditorDebugHUDViewModel.h"

#include "Dev/Tools/Client/DebugHUD/DebugHUDSubsystem.h"
#include "Dev/Tools/Console/DebugHUDSectionLines.h"
#include "Dev/Tools/Console/Interface/DebugHUDRegistrySubsystem.h"
#include "Dev/Tools/World/Interface/DevSceneIterationAccess.h"

#include "Editor/Base/ScopedEditorProfile.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 섹션 본문을 다시 부르는 간격입니다(게임 HUD 와 같은 4 Hz). */
        constexpr Duration kEditorDebugHUDViewModelRefreshInterval = Duration::fromMilliseconds( 250 );
    } // namespace

    EditorDebugHUDViewModel::EditorDebugHUDViewModel()
        : _listSlot{}
        , _registryRevision{ UINT64_MAX }
        , _refreshTimer{}
        , _refreshIndex{ 0 }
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
        const bool bRoundDone = _refreshIndex >= _listSlot.size();
        if ( bRoundDone && _refreshTimer <= Duration::zero() )
        {
            beginRefresh();
            _refreshTimer = kEditorDebugHUDViewModelRefreshInterval;
        }
        refreshNextSection();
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
        _refreshIndex     = _listSlot.size(); // 돌던 바퀴는 버린다 — 새 목록의 바퀴를 처음부터 연다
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

    void EditorDebugHUDViewModel::beginRefresh()
    {
        followSelection();
        _refreshIndex                = 0;
        _skippedProfilerSectionCount = 0;
        for ( SectionSlot& slot : _listSlot )
        {
            const bool bShown = DebugHUDSubsystem::isSectionShown( *slot._pRegistration );
            if ( bShown && canWrite( *slot._pRegistration ) )
                continue; // 새 줄을 쓸 때까지 앞 줄을 보인다
            slot._pWriter->reset();
            _skippedProfilerSectionCount += bShown ? 1u : 0u;
        }
    }

    void EditorDebugHUDViewModel::refreshNextSection()
    {
        while ( _refreshIndex < _listSlot.size() )
        {
            SectionSlot& slot = _listSlot[_refreshIndex++];
            if ( DebugHUDSubsystem::isSectionShown( *slot._pRegistration ) == false || canWrite( *slot._pRegistration ) == false )
                continue;
            SW_EDITOR_PROFILE_SCOPE( "GT.Editor.sceneView.hudSection" ); // 프레임에 섹션 하나라 최댓값이 가장 비싼 섹션이다
            slot._pWriter->reset();
            DebugHUDSectionLines::write( *slot._pRegistration, *slot._pWriter );
            return;
        }
    }

    bool EditorDebugHUDViewModel::canWrite( const DebugHUDSectionRegistration& registration )
    {
        return registration.hasFlag( DebugHUDSectionFlag::UsesFrameProfiler ) == false || editor::EditorSubsystem::getSubsystem<FrameProfilerSubsystem>().isEnabled();
    }
} // namespace sw::editor
