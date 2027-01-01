/**
 * @file EditorShortcutMap.cpp
 * @brief 에디터 입력 맵의 소유 · 다시 만들기 · 포커스 레이어 · 발화 판정 · 사용자 재배치입니다(ImGui 없음).
 */
#include "pch.h"

#include "Editor/Shell/Input/Model/EditorShortcutMap.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Commands/EditorKeyBinding.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Shell/Input/Model/EditorInputAction.h"

#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMapDef.h"
#include "Engine/Platform/Input/Map/InputRemapSerializer.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    namespace
    {
        struct EditorShortcutMapInternal
        {
            /** @brief 사용자 재배치 파일 경로입니다(`State/Editor/editorbindings.xml`). */
            static AbsolutePath getUserBindingsPath()
            {
                return EditorPaths::resolveEditorStateFile( EditorShortcutMap::kUserBindingsFileName );
            }

            /** @brief 액션 @p action 을 범위 @p scope 의 레이어에 기본 키 @p arrKey 로 더합니다. 키가 없으면 빈 키 자리 하나를 둡니다. */
            static void addAction( InputMapDef& def, const hashed_string& action, const EditorKeyScope& scope, ActionTrigger trigger, const EditorKeyBinding ( &arrKey )[kEditorKeyBindingCount] )
            {
                const EditorKeyScopeLayerInfo& layerInfo = scope.getLayerInfo();
                const hashed_string            layer{ scope.getLayerName().c_str() };
                def.registerLayer( layer, layerInfo._priority, layerInfo._bAlwaysOn, layerInfo._bBlockLower, layerInfo._bAlwaysOn );
                def.createAction( action );
                if ( arrKey[0].isBound() == false )
                    def.bind( action, InputKey::fromKey( Key::Unknown ), trigger, layer );
                for ( const EditorKeyBinding& key : arrKey )
                {
                    if ( key._modifierMask == ModifierKey::None )
                        def.bind( action, key._key, trigger, layer ); // 빈 칸(`Key::Unknown`)은 더하지 않는다
                    else
                        def.bindShortcut( action, key._key, key._modifierMask, trigger, layer );
                }
            }

            /** @brief 키보드 단일 키 · 단축키 바인딩이고 키가 들어 있으면 true 입니다(빈 키 자리는 false). */
            static bool hasKey( const ActionBinding& binding )
            {
                const bool bKeyOrShortcut = binding._type == BindingType::SingleSlot || binding._type == BindingType::Shortcut;
                return bKeyOrShortcut && binding._arrSlot[0]._deviceType == InputDeviceType::Keyboard && binding._arrSlot[0] != InputKey::fromKey( Key::Unknown );
            }
        };
    } // namespace

    EditorShortcutMap::EditorShortcutMap()
        : _map{}
        , _focusedPanelLayer{}
        , _recentPanelLayer{}
        , _toolModeLayer{}
        , _focusedPanelID{}
        , _toolModeID{}
        , _arrActionName{}
    {
        for ( uint32 index = 0; index < editorinput::kActionCount; ++index )
        {
            _arrActionName[index] = hashed_string( getActionName( static_cast<EditorInputAction>( index ) ) );
        }
    }

    const utf8* EditorShortcutMap::getActionName( EditorInputAction action )
    {
        return EnumNameCache::getEnumData<EditorInputActionInfo>( action )._pName;
    }

    void EditorShortcutMap::connect( InputSubsystem& input )
    {
        _map.setInputSubsystem( &input );
        // 게임 뷰가 포커스여도(F8 플레이 빠져나오기 · F9 스크린샷) 에디터 도구 창이 포커스여도 키를 본다. 셸 · UI 맵은 도구 포커스 동안 키를 보지 않는다.
        _map.setKeyboardFocusIgnored( true );
        _map.setToolKeyboardReader( true );
    }

    void EditorShortcutMap::disconnect()
    {
        _map.setInputSubsystem( nullptr );
    }

    InputMapDef EditorShortcutMap::makeDefaultMapDef( const vector<EditorCommandDesc>& listCommand )
    {
        InputMapDef def;
        for ( uint32 index = 0; index < editorinput::kActionCount; ++index )
        {
            const EditorInputActionInfo& info = EnumNameCache::getEnumData<EditorInputActionInfo>( static_cast<EditorInputAction>( index ) );
            EditorShortcutMapInternal::addAction( def, hashed_string( info._pName ), info._keyScope, info._trigger, info._arrKey );
        }
        for ( const EditorCommandDesc& desc : listCommand )
        {
            if ( desc.canHaveShortcut() )
                EditorShortcutMapInternal::addAction( def, hashed_string( desc._id.c_str() ), desc._keyScope, ActionTrigger::Pressed, desc._arrKey );
        }
        return def;
    }

    void EditorShortcutMap::rebuild( const vector<EditorCommandDesc>& listCommand )
    {
        // 새 레이어 표에서 다음 `setFocusedPanel` 이 패널 · 모드 레이어를 다시 찾는다. 활성 모드는 표와 상관없어 둔다.
        _focusedPanelLayer = {};
        _toolModeLayer     = {};
        _focusedPanelID.clear();

        InputMapDef  def           = makeDefaultMapDef( listCommand );
        const uint32 conflictCount = def.countAllSameLayerInputConflicts( "editor key bindings" ); // 겹친 짝은 이 함수가 적는다
        if ( conflictCount > 0 )
            SW_LOG_ERROR_ID( "Editor.EditorInputActionsShareInputLayer", "같은 범위에서 기본 키가 겹친 짝이 %# 개다 - 명령 등록 줄이나 EditorInputAction 의 키를 바꾼다", conflictCount );
        _map.setDef( std::move( def ) );
        // 사용자 재배치. 낡은 줄은 경고하고 건너뛴다.
        if ( InputRemapSerializer::load( _map, EditorShortcutMapInternal::getUserBindingsPath() ) == false )
        {
            SW_LOG_WARNING_ID( "Editor.EditorInputActionsUserBindingsCould", "EditorInputActionSubsystem: the user bindings '%#' could not be read - the default shortcuts are used",
                               EditorShortcutMapInternal::getUserBindingsPath().c_str() );
        }
    }

    void EditorShortcutMap::setFocusedPanel( string_view panelID )
    {
        // 프레임마다 불린다 — 같은 패널이면 레이어 이름을 짓고 intern 하지 않는다.
        if ( panelID == string_view{ _focusedPanelID } )
            return;
        _focusedPanelID = string{ panelID };
        switchLayer( EditorKeyScopeType::Panel, panelID, _focusedPanelLayer );
        if ( _focusedPanelLayer.empty() == false )
            _recentPanelLayer = _focusedPanelLayer;
        syncToolModeLayer();
    }

    void EditorShortcutMap::recordRecentScope( const EditorKeyScope& scope )
    {
        const string layerName = scope.getLayerName();
        if ( hashed_string::isSameNameText( _recentPanelLayer.view(), string_view{ layerName } ) == false ) // 프레임마다 불린다 — 바뀔 때만 intern 한다
            _recentPanelLayer = hashed_string( layerName.c_str() );
    }

    void EditorShortcutMap::setToolMode( string_view modeID )
    {
        // 프레임마다 불린다 — 같은 모드면 레이어 이름을 짓고 intern 하지 않는다.
        if ( modeID == string_view{ _toolModeID } )
            return;
        _toolModeID = string{ modeID };
        syncToolModeLayer();
    }

    void EditorShortcutMap::syncToolModeLayer()
    {
        // 모드의 키는 씬 뷰의 것이다 — 다른 창을 쓰는 동안 붓 도구가 바뀌지 않는다(유니티 ShortcutContext, 언리얼 모드 툴킷의 명령 목록).
        const bool bSceneViewFocused = string_view{ _focusedPanelID } == string_view{ editorpanel::kSceneView.c_str() };
        switchLayer( EditorKeyScopeType::Mode, bSceneViewFocused ? string_view{ _toolModeID } : string_view{}, _toolModeLayer );
    }

    void EditorShortcutMap::switchLayer( EditorKeyScopeType type, string_view name, hashed_string& inoutLayer )
    {
        hashed_string nextLayer{};
        if ( name.empty() == false )
        {
            const hashed_string layer( EditorKeyScope::makeLayerName( type, name ).c_str() );
            if ( _map.getDef().hasLayer( layer ) )
                nextLayer = layer;
        }
        if ( nextLayer == inoutLayer )
            return;
        if ( inoutLayer.empty() == false && _map.getDef().hasLayer( inoutLayer ) )
            _map.editDef()->setLayerEnabled( inoutLayer, false );
        if ( nextLayer.empty() == false )
            _map.editDef()->setLayerEnabled( nextLayer, true );
        inoutLayer = nextLayer;
    }

    uint32 EditorShortcutMap::findScopeRank( const hashed_string& action ) const
    {
        constexpr uint32 kModeRank  = 2;
        constexpr uint32 kPanelRank = 1;
        uint32           rank       = 0;
        for ( uint32 bindIndex = 0; bindIndex < _map.getDef().getBindingCount( action ); ++bindIndex )
        {
            const hashed_string layer = _map.getDef().findBindingLayer( action, bindIndex );
            if ( _toolModeLayer.empty() == false && layer == _toolModeLayer )
                return kModeRank;
            if ( _focusedPanelLayer.empty() == false && layer == _focusedPanelLayer )
                rank = kPanelRank;
        }
        return rank;
    }

    void EditorShortcutMap::update( float32 deltaSeconds )
    {
        _map.update( deltaSeconds );
    }

    void EditorShortcutMap::collectTriggeredCommands( const vector<EditorCommandDesc>& listCommand, vector<string>& outListCommandID ) const
    {
        outListCommandID.clear();
        // 발화한 액션은 한 프레임에 거의 없다. 맵이 가진 이름(이미 intern 됨)으로 먼저 거르고 명령 글은 발화한 액션과만 견준다 — 명령마다 프레임마다 intern 하지 않는다.
        vector<hashed_string> listTriggered;
        for ( const hashed_string& action : _map.getDef().getActionNames() )
        {
            if ( _map.wasActionTriggered( action ) )
                listTriggered.push_back( action );
        }
        if ( listTriggered.empty() )
            return;
        uint32 highestRank = 0;
        for ( const EditorCommandDesc& desc : listCommand )
        {
            const hashed_string* pAction = VectorUtil::findIf( listTriggered, [&desc]( const hashed_string& action )
            { return hashed_string::isSameNameText( action.view(), string_view{ desc._id } ); } );
            if ( pAction == nullptr )
                continue;
            const uint32 rank = findScopeRank( *pAction );
            if ( rank < highestRank )
                continue;
            if ( rank > highestRank )
                outListCommandID.clear(); // 더 좁은 범위의 명령이 있으면 앞에 담은 것은 실행하지 않는다
            highestRank = rank;
            outListCommandID.push_back( desc._id );
        }
    }

    bool EditorShortcutMap::wasActionTriggered( EditorInputAction action ) const
    {
        return _map.wasActionTriggered( _arrActionName[static_cast<uint32>( action )] );
    }

    bool EditorShortcutMap::isActionDown( EditorInputAction action ) const
    {
        return _map.isActionDown( _arrActionName[static_cast<uint32>( action )] );
    }

    void EditorShortcutMap::setScopeEnabled( const EditorKeyScope& scope, bool bEnabled )
    {
        const hashed_string layerName( scope.getLayerName().c_str() );
        SW_ASSERT( _map.getDef().hasLayer( layerName ) ); // 그 범위를 쓰는 명령 · 액션이 없으면 켤 것도 없다
        if ( _map.isLayerEnabled( layerName ) != bEnabled )
            _map.editDef()->setLayerEnabled( layerName, bEnabled );
    }

    void EditorShortcutMap::formatShortcutLabel( string_view action, string& outLabel ) const
    {
        outLabel.clear();
        if ( action.empty() )
            return;
        const hashed_string actionName( string( action ).c_str() );
        for ( uint32 bindIndex = 0; bindIndex < _map.getDef().getBindingCount( actionName ); ++bindIndex )
        {
            const ActionBinding* pBinding = _map.getDef().getBinding( actionName, bindIndex );
            if ( pBinding == nullptr || EditorShortcutMapInternal::hasKey( *pBinding ) == false )
                continue;
            if ( outLabel.empty() == false )
                outLabel += " / ";
            const string modifierText = InputRemapSerializer::formatModifierNames( pBinding->_modifierMask );
            if ( modifierText.empty() == false )
            {
                outLabel += modifierText;
                outLabel += "+";
            }
            outLabel += EnumNameCache::getEnumName( static_cast<Key>( pBinding->_arrSlot[0]._controlIndex ) );
        }
    }

    bool EditorShortcutMap::tryGetKeyboardBinding( const hashed_string& action, uint32& outBindIndex ) const
    {
        for ( uint32 bindIndex = 0; bindIndex < _map.getDef().getBindingCount( action ); ++bindIndex )
        {
            const ActionBinding* pBinding = _map.getDef().getBinding( action, bindIndex );
            if ( pBinding != nullptr && pBinding->_arrSlot[0]._deviceType == InputDeviceType::Keyboard )
            {
                outBindIndex = bindIndex;
                return true;
            }
        }
        return false;
    }

    bool EditorShortcutMap::rebindShortcut( string_view action, Key key, ModifierKey modifierMask, hashed_string& outConflictAction )
    {
        const hashed_string actionName( string( action ).c_str() );
        uint32              bindIndex = 0;
        if ( tryGetKeyboardBinding( actionName, bindIndex ) == false )
            return false;
        const ActionBinding before = *_map.getDef().getBinding( actionName, bindIndex );
        if ( _map.editDef()->rebindKeyShortcut( actionName, bindIndex, key, modifierMask ) == false )
            return false;
        if ( _map.getDef().tryGetSameLayerInputConflict( actionName, bindIndex, outConflictAction ) )
        {
            // 겹치면 바꾸지 않는다 — 창이 바꾸기 · 취소를 묻는다.
            (void)_map.editDef()->setCurrentBinding( actionName, bindIndex, before ); // 방금 있던 바인딩이라 늘 된다(빈 키 자리였어도)
            return false;
        }
        saveUserBindings();
        return true;
    }

    bool EditorShortcutMap::hasShortcut( string_view action ) const
    {
        const hashed_string actionName( string( action ).c_str() );
        uint32              bindIndex = 0;
        return tryGetKeyboardBinding( actionName, bindIndex ) && EditorShortcutMapInternal::hasKey( *_map.getDef().getBinding( actionName, bindIndex ) );
    }

    bool EditorShortcutMap::swapShortcut( string_view action, string_view otherAction, Key key, ModifierKey modifierMask )
    {
        if ( hasShortcut( action ) == false )
            return false; // 겹친 상대에게 줄 조합이 없다
        const hashed_string actionName( string( action ).c_str() );
        const hashed_string otherName( string( otherAction ).c_str() );
        uint32              bindIndex = 0;
        if ( tryGetKeyboardBinding( actionName, bindIndex ) == false || _map.editDef()->swapKeyShortcut( actionName, bindIndex, otherName, key, modifierMask ) == false )
            return false;
        saveUserBindings();
        return true;
    }

    void EditorShortcutMap::resetShortcut( string_view action )
    {
        const hashed_string actionName( string( action ).c_str() );
        (void)_map.editDef()->resetActionToDefault( actionName ); // 없는 액션이면 되돌릴 것도 없다
        saveUserBindings();
        // 되돌린 기본 조합을 사용자가 다른 액션에 줬을 수 있다 - 한 번 눌러 둘 다 발화하므로 알린다(어느 쪽을 바꿀지는 사용자 몫이라 저절로 고치지 않는다).
        for ( uint32 bindIndex = 0; bindIndex < _map.getDef().getBindingCount( actionName ); ++bindIndex )
        {
            hashed_string conflictAction;
            if ( _map.getDef().tryGetSameLayerInputConflict( actionName, bindIndex, conflictAction ) )
                SW_LOG_WARNING_ID( "EditorInputActionSubsystem.ResetShortcutConflict", "The default shortcut of '%#' is also bound to '%#' - both fire on one press", actionName.c_str(), conflictAction.c_str() );
        }
    }

    void EditorShortcutMap::resetAllShortcuts()
    {
        _map.editDef()->resetAllBindingsToDefault();
        saveUserBindings();
    }

    bool EditorShortcutMap::isShortcutModified( string_view action ) const
    {
        return _map.getDef().isActionRemapped( hashed_string( action ) );
    }

    uint32 EditorShortcutMap::countModifiedShortcuts() const
    {
        uint32 count = 0;
        for ( const hashed_string& action : _map.getDef().getActionNames() )
        {
            if ( isShortcutModified( action.view() ) )
                ++count;
        }
        return count;
    }

    void EditorShortcutMap::saveUserBindings() const
    {
        if ( InputRemapSerializer::save( _map.getDef(), EditorShortcutMapInternal::getUserBindingsPath() ) == false )
            SW_LOG_WARNING_ID( "Editor.EditorInputActionsUserBindingsCould2", "EditorInputActionSubsystem: the user bindings '%#' could not be written", EditorShortcutMapInternal::getUserBindingsPath().c_str() );
    }
} // namespace sw::editor
