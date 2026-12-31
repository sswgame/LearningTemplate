#include "pch.h"

#include "Editor/Panels/Config/Preferences/Model/ShortcutsViewModel.h"

#include "Core/Container/EnumArray.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Localization/EditorDataLocalization.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/Model/EditorPanelTitles.h"
#include "Editor/Shell/Input/EditorInputActionSubsystem.h"
#include "Editor/Shell/Input/Model/EditorInputAction.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    ShortcutsViewModel::ShortcutsViewModel()
        : _listGroup{}
        , _listVisibleRow{}
        , _commandRevision{ constant::InvalidIndex::kUint32 }
    {
    }

    EditorShortcutMap& ShortcutsViewModel::getShortcuts()
    {
        return editor::EditorSubsystem::getSubsystem<EditorInputActionSubsystem>().getShortcuts();
    }

    uint32 ShortcutsViewModel::countModifiedShortcuts()
    {
        return getShortcuts().countModifiedShortcuts();
    }

    const vector<ShortcutVisibleRow>& ShortcutsViewModel::gatherVisibleRows( string_view filter )
    {
        const EditorCommandSubsystem& registry = editor::EditorSubsystem::getSubsystem<EditorCommandSubsystem>();
        if ( _commandRevision != registry.getCommandRevision() )
            rebuildGroups( registry );

        _listVisibleRow.clear();
        const hashed_string&      recentLayer  = getShortcuts().getRecentPanelLayer();
        const ShortcutScopeGroup* pRecentGroup = nullptr;
        for ( const ShortcutScopeGroup& group : _listGroup )
        {
            if ( recentLayer.empty() == false && group._scope.getLayerName() == recentLayer.c_str() )
                pRecentGroup = &group;
        }
        if ( pRecentGroup != nullptr )
            appendVisibleRows( *pRecentGroup, filter );
        for ( const ShortcutScopeGroup& group : _listGroup )
        {
            if ( &group != pRecentGroup )
                appendVisibleRows( group, filter );
        }
        return _listVisibleRow;
    }

    string ShortcutsViewModel::makeScopeLabel( const EditorKeyScope& scope )
    {
        if ( scope._type != EditorKeyScopeType::Panel )
            return LocalizedText::findEnum( scope._type );
        EditorPanelCollectionSubsystem& panels = editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>();
        const EditorPanel* const        pPanel = panels.findPanelByID( scope._pName );
        if ( pPanel == nullptr )
            return scope._pName; // 그 패널의 모듈이 내려갔다 — 명령도 곧 빠진다
        const EditorPanelTitleCache::ShownTitle* const pTitle = panels.getTitleCache().loadRow( pPanel->getPanelTitle() );
        return pTitle != nullptr ? pTitle->_shownLabel : string{ pPanel->getPanelTitle() };
    }

    void ShortcutsViewModel::rebuildGroups( const EditorCommandSubsystem& registry )
    {
        _commandRevision = registry.getCommandRevision();
        _listGroup.clear();
        _listGroup.push_back( ShortcutScopeGroup{ EditorKeyScope::global(), {} } );
        for ( const EditorCommandDesc& desc : registry.getCommands() )
        {
            if ( desc.canHaveShortcut() )
                addRow( desc._keyScope, ShortcutRow{ desc._id, desc._label, desc._tooltip, desc._pCategory } );
        }
        const EnumInfo* const pActionInfo = EnumNameCache::findEnumInfo<EditorInputAction>();
        for ( const EditorInputAction action : EnumRange<EditorInputAction>{} )
        {
            const EditorInputActionInfo& info = EnumNameCache::getEnumData<EditorInputActionInfo>( action );
            addRow( info._keyScope, ShortcutRow{ info._pName, LocalizedText::findEnum( action ), EditorDataLocalization::findEnumTooltip( pActionInfo, static_cast<int64>( action ) ), "" } );
        }
    }

    void ShortcutsViewModel::addRow( const EditorKeyScope& scope, ShortcutRow row )
    {
        const string layerName = scope.getLayerName();
        for ( ShortcutScopeGroup& group : _listGroup )
        {
            if ( group._scope.getLayerName() != layerName )
                continue;
            group._listRow.push_back( std::move( row ) );
            return;
        }
        ShortcutScopeGroup& group = _listGroup.emplace_back();
        group._scope              = scope;
        group._listRow.push_back( std::move( row ) );
    }

    void ShortcutsViewModel::appendVisibleRows( const ShortcutScopeGroup& group, string_view filter )
    {
        const EditorListFilter listFilter{ filter };
        const size_t           headerIndex = _listVisibleRow.size();
        string                 shortcutLabel;
        for ( const ShortcutRow& row : group._listRow )
        {
            if ( listFilter.isActive() )
            {
                getShortcuts().formatShortcutLabel( row._action, shortcutLabel );
                if ( listFilter.matchesAny( { row._label, row._tooltip, row._action, row._pCategory, shortcutLabel } ) == false )
                    continue;
            }
            if ( _listVisibleRow.size() == headerIndex )
                _listVisibleRow.push_back( ShortcutVisibleRow{ &group, nullptr } );
            _listVisibleRow.push_back( ShortcutVisibleRow{ &group, &row } );
        }
    }

    bool ShortcutsViewModel::rebindShortcut( string_view action, Key key, ModifierKey modifierMask, hashed_string& outConflictAction )
    {
        return getShortcuts().rebindShortcut( action, key, modifierMask, outConflictAction );
    }

    bool ShortcutsViewModel::swapShortcut( string_view action, string_view otherAction, Key key, ModifierKey modifierMask )
    {
        return getShortcuts().swapShortcut( action, otherAction, key, modifierMask );
    }

    void ShortcutsViewModel::resetShortcut( string_view action )
    {
        getShortcuts().resetShortcut( action );
    }

    void ShortcutsViewModel::resetAllShortcuts()
    {
        getShortcuts().resetAllShortcuts();
    }

    void ShortcutsViewModel::setCommandsSuspended( bool bSuspended )
    {
        EditorInputActionSubsystem* const pInput = editor::EditorSubsystem::findSubsystem<EditorInputActionSubsystem>(); // 선택: 종료 경로에서 컨텍스트가 먼저 사라진다
        if ( pInput != nullptr )
            pInput->setCommandsSuspended( bSuspended );
    }
} // namespace sw::editor
