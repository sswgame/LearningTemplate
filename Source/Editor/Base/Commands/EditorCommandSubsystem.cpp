/**
 * @file EditorCommandSubsystem.cpp
 * @brief 에디터 커맨드 등록 · 조회 · 메뉴 · 검사입니다(ImGui 를 쓰지 않아 단위 테스트를 붙일 수 있습니다).
 */
#include "pch.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Editor/Base/Commands/EditorCommandInfo.h"
#include "Editor/Base/Commands/EditorCommandTarget.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/ScopedEditorProfile.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Selection/EditorDragPayload.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"
#include "Editor/Base/Workspace/View/EditorFrameStepRegistration.h"

#include "Engine/Data/Content/AssetPaths.h"

namespace sw::editor
{
    // `-gv_editorCommandTimes=N` — 켜짐 조건 함수마다 N 번의 판정 시간을 모아 한 번 찍는다. 조건마다 프로파일러 칸을 쓰지 않는다(패널의 `gv_editorPanelTimes` 와 같다).
    SW_TEST_GLOBAL_VARIABLE( int32, gv_editorCommandTimes, 0, "N 번 동안 명령 켜짐 조건마다 판정 시간을 모아 한 번 로그로 찍는다 (0=끄기)" );

    namespace
    {
        struct EditorCommandSubsystemInternal
        {
            /** @brief 코드가 경로로 그리는 메뉴(`commandmenu::kArrHostedMenuPath`)면 true 입니다. */
            static bool isHostedMenuPath( const string& menuPath )
            {
                for ( const utf8* pHostedPath : commandmenu::kArrHostedMenuPath )
                {
                    if ( menuPath == pHostedPath )
                        return true;
                }
                return false;
            }

            /** @brief 메뉴에 놓인 커맨드의 정렬 기준 — (메뉴 순서, 등록 순서). */
            struct MenuOrderLess
            {
                const vector<EditorCommandDesc>* _pListCommand;

                bool operator()( uint32 lhsIndex, uint32 rhsIndex ) const
                {
                    const int32 lhsOrder = ( *_pListCommand )[lhsIndex]._menuOrder;
                    const int32 rhsOrder = ( *_pListCommand )[rhsIndex]._menuOrder;
                    if ( lhsOrder != rhsOrder )
                        return lhsOrder < rhsOrder;
                    return lhsIndex < rhsIndex;
                }
            };

            /** @brief 같은 메뉴에서 이웃한 두 순서가 다른 그룹이면 true 입니다(사이에 구분선). */
            static bool isGroupBoundary( int32 previousOrder, int32 order )
            {
                return ( previousOrder / commandmenu::kGroupSpan ) != ( order / commandmenu::kGroupSpan );
            }

            static DevCommandResult runEditorCommand( const vector<string>& listArgument )
            {
                EditorCommandSubsystem* const pCommands = editor::EditorSubsystem::findSubsystem<EditorCommandSubsystem>();
                if ( pCommands == nullptr )
                    return DevCommandFailure::invalidArguments();
                EditorCommandTarget target = EditorCommandTarget::none();
                if ( listArgument.size() > 1 )
                {
                    const expected<string, DevCommandFailure> assetID = DevCommandRegistrySubsystem::readAssetArgument( listArgument[1] );
                    if ( assetID.has_value() == false )
                        return DevCommandFailure::make( assetID.error() );
                    target = EditorCommandSubsystem::makeAssetTarget( *assetID );
                }
                if ( pCommands->execute( listArgument[0], target ) == false )
                    return DevCommandFailure::makeFormat( "no enabled editor command '%#'", listArgument[0] );
                return DevCommandReply::okFormat( "ran %#", listArgument[0] );
            }

            /** @brief 게임 단계 — UI 가 넘긴 씬 편집 명령을 실행합니다(거래 · 되돌리기 기록은 게임 스레드가 연다). */
            static void run( const EditorPlaySessionWriteKey& /*key*/ ) { editor::EditorSubsystem::getSubsystem<EditorCommandSubsystem>().runRequestedSceneCommands(); }

            /** @brief @p edit 명령이 편집 허용 답(플레이 중 · 베이크 중이면 꺼짐)을 물으면 true 입니다. */
            static bool isBlockedByEditLock( EditorCommandEdit edit )
            {
                return edit == EditorCommandEdit::Scene || edit == EditorCommandEdit::SceneUnrecorded || edit == EditorCommandEdit::History;
            }

            /** @brief @p edit 명령을 UI 입구(`EditorCommandSubsystem::request`)가 게임 단계로 넘기면 true 입니다 — 씬을 바꾸는 거래 명령과 되돌리기 스택 움직임. */
            static bool isDeferredToGameStep( EditorCommandEdit edit ) { return EditorCommandSubsystem::isTransacted( edit ) || edit == EditorCommandEdit::History; }
        };
    } // namespace

    void EditorCommandSubsystem::clear()
    {
        _listCommand.clear();
        _mapCommandIndex.clear();
        _listMenu.clear();
        _mapMenuIndex.clear();
        ++_commandRevision;
    }

    void EditorCommandSubsystem::registerCommands( vector<EditorCommandDesc> listDesc )
    {
        for ( EditorCommandDesc& desc : listDesc )
        {
            if ( desc._id.empty() )
            {
                SW_LOG_WARNING_ID( "Editor.EditorCommandRegistryNotRegisteringCommand", "EditorCommandSubsystem: not registering a command with an empty id (label=%#)", desc._label.c_str() );
                continue;
            }
            _mapCommandIndex.emplace( desc._id, static_cast<uint32>( _listCommand.size() ) ); // 같은 id 가 또 오면 앞 것이 남는다(`validate` 가 겹침을 알린다)
            _listCommand.push_back( std::move( desc ) );
        }
        ++_commandRevision;
        rebuildMenus();
    }

    const EditorCommandSubsystem::Menu* EditorCommandSubsystem::findMenu( string_view menuPath ) const
    {
        const auto itMenu = ContainerUtil::find( _mapMenuIndex, menuPath );
        return itMenu != _mapMenuIndex.end() ? &_listMenu[itMenu->second] : nullptr;
    }

    void EditorCommandSubsystem::rebuildMenus()
    {
        _listMenu.clear();
        _mapMenuIndex.clear();

        vector<uint32> listPlacedIndex;
        for ( uint32 index = 0; index < static_cast<uint32>( _listCommand.size() ); ++index )
        {
            if ( _listCommand[index]._menuPath.empty() == false )
                listPlacedIndex.push_back( index );
        }
        VectorUtil::sort<SortStability::Stable>( listPlacedIndex, EditorCommandSubsystemInternal::MenuOrderLess{ &_listCommand } );

        // 순서대로 훑으므로 메뉴는 자기 가장 작은 순서의 항목을 만날 때 생긴다 — 메뉴끼리의 순서가 저절로 맞는다.
        for ( const uint32 commandIndex : listPlacedIndex )
        {
            const EditorCommandDesc& desc   = _listCommand[commandIndex];
            const auto               itMenu = _mapMenuIndex.find( desc._menuPath ); // 명령마다 메뉴 목록을 훑으면 명령 수 × 메뉴 수다
            Menu*                    pMenu  = itMenu != _mapMenuIndex.end() ? &_listMenu[itMenu->second] : nullptr;
            if ( pMenu == nullptr )
            {
                _mapMenuIndex.emplace( desc._menuPath, static_cast<uint32>( _listMenu.size() ) );
                Menu& menu              = _listMenu.emplace_back();
                menu._path              = desc._menuPath;
                const size_t slashIndex = desc._menuPath.rfind( '/' );
                if ( slashIndex == string::npos )
                {
                    menu._name = desc._menuPath;
                }
                else
                {
                    menu._parentPath = desc._menuPath.substr( 0, slashIndex );
                    menu._name       = desc._menuPath.substr( slashIndex + 1 );
                }
                pMenu = &menu;
            }

            const bool bSeparatorBefore =
                pMenu->_listItem.empty() == false &&
                EditorCommandSubsystemInternal::isGroupBoundary( _listCommand[pMenu->_listItem.back()._commandIndex]._menuOrder, desc._menuOrder );
            pMenu->_listItem.push_back( EditorMenuItem{ commandIndex, bSeparatorBefore } );
        }
    }

    void EditorCommandSubsystem::applyMenuLabels( const EditorCommandInfoSet& texts )
    {
        for ( Menu& menu : _listMenu )
        {
            const bool bOnMenuBar = menu._parentPath == commandmenu::kMainMenuBar;
            if ( texts.tryGetMenuLabel( menu._path, menu._label ) )
                continue;
            menu._label = menu._name;
            if ( bOnMenuBar )
                SW_LOG_ERROR_ID( "EditorCommand.MenuNoName", "Menu '%#' has no name row (_listMenu) in any *.commands.xml - the path segment is shown", menu._path.c_str() );
        }
    }

    const EditorCommandDesc* EditorCommandSubsystem::find( string_view commandID ) const
    {
        const auto itCommand = ContainerUtil::find( _mapCommandIndex, commandID );
        return itCommand != _mapCommandIndex.end() ? &_listCommand[itCommand->second] : nullptr;
    }

    bool EditorCommandSubsystem::isEnabled( const EditorCommandDesc& desc, const EditorCommandTarget& target )
    {
        return isEnabledWithSceneEdits( desc, target, EditorPlaySessionSubsystem::getLiveState().allowsSceneEdits() );
    }

    bool EditorCommandSubsystem::isEnabledWithSceneEdits( const EditorCommandDesc& desc, const EditorCommandTarget& target, bool bSceneEditsAllowed )
    {
        // 씬을 바꾸는 커맨드는 편집 허용 답을 먼저 본다 — 플레이 중 · 편집을 막는 작업(베이크) 중이면 꺼진다.
        if ( EditorCommandSubsystemInternal::isBlockedByEditLock( desc._edit ) && bSceneEditsAllowed == false )
            return false;
        if ( desc._enabledPredicate.isBound() == false )
            return true;
        return desc._enabledPredicate( target );
    }

    void EditorCommandSubsystem::publishEnabledState()
    {
        SW_EDITOR_PROFILE_SCOPE( "GT.Editor.commandEnabledState" );                                    // 확장 모듈의 판정 함수가 무거워도 여기서 보인다
        const bool bSceneEditsAllowed = EditorPlaySessionSubsystem::getLiveState().allowsSceneEdits(); // 판정 함수는 세션을 바꾸지 않는다 — 묶음 안에서 답이 같다
        _listEnabledSnapshot.resize( _listCommand.size() );
        const bool bTimed = gv_editorCommandTimes > 0 && _timedPublishCount < static_cast<uint32>( gv_editorCommandTimes );
        if ( bTimed )
            _listEnabledNanos.resize( _listCommand.size() );
        Stopwatch stopwatch; // 명령마다의 시계 읽기는 `-gv_editorCommandTimes` 를 켠 동안만
        for ( size_t index = 0; index < _listCommand.size(); ++index )
        {
            if ( bTimed )
                stopwatch.restart();
            _listEnabledSnapshot[index] = isEnabledWithSceneEdits( _listCommand[index], EditorCommandTarget::none(), bSceneEditsAllowed ) ? uint8{ 1 } : uint8{ 0 };
            if ( bTimed )
                _listEnabledNanos[index] += static_cast<uint64>( stopwatch.getElapsed().toNanoseconds() );
        }
        _snapshotRevision = _commandRevision;
        if ( bTimed && ++_timedPublishCount == static_cast<uint32>( gv_editorCommandTimes ) )
            reportEnabledTimes();
    }

    void EditorCommandSubsystem::reportEnabledTimes() const
    {
        vector<uint32> listIndex;
        for ( uint32 index = 0; index < static_cast<uint32>( _listEnabledNanos.size() ); ++index )
        {
            if ( _listCommand[index]._enabledPredicate.isBound() )
                listIndex.push_back( index );
        }
        VectorUtil::sort( listIndex, [this]( uint32 lhsIndex, uint32 rhsIndex )
        { return _listEnabledNanos[lhsIndex] > _listEnabledNanos[rhsIndex]; } );
        for ( const uint32 index : listIndex )
        {
            SW_LOG_INFO_ID( "EditorCommandSubsystem.EditorCommandTime", "EditorCommandTime|%#|avg %# ns", _listCommand[index]._id.c_str(), _listEnabledNanos[index] / _timedPublishCount );
        }
    }

    bool EditorCommandSubsystem::isEnabledInSnapshot( uint32 commandIndex ) const
    {
        if ( _snapshotRevision != _commandRevision || commandIndex >= _listEnabledSnapshot.size() )
            return false;
        return _listEnabledSnapshot[commandIndex] != 0;
    }

    bool EditorCommandSubsystem::execute( string_view commandID, const EditorCommandTarget& target ) const
    {
        const EditorCommandDesc* pDesc = find( commandID );
        if ( pDesc == nullptr )
            return false;
        return executeDesc( *pDesc, target );
    }

    EditorCommandTarget EditorCommandSubsystem::makeAssetTarget( string_view assetText )
    {
        EditorCommandTarget target{};
        target._type         = EditorCommandTargetType::Asset;
        const string assetID = AssetPaths::normalizeAssetID( assetText ); // 디스크 경로면 비어 있다 — 페이로드 id 로 올리지 않는다
        if ( assetID.empty() == false )
        {
            target._hoveredID = EditorDragPayload::registerAssetID( assetID );
            target._listSelectedID.push_back( target._hoveredID );
        }
        return target;
    }

    bool EditorCommandSubsystem::executeOnAsset( string_view commandID, string_view assetText )
    {
        const EditorCommandSubsystem* pCommands = EditorSubsystem::findInEditorScope<EditorCommandSubsystem>();
        return pCommands != nullptr && pCommands->execute( commandID, makeAssetTarget( assetText ) );
    }

    bool EditorCommandSubsystem::executeDesc( const EditorCommandDesc& desc, const EditorCommandTarget& target )
    {
        const bool bSceneEdit = EditorCommandSubsystem::isTransacted( desc._edit );
        const bool bBound     = bSceneEdit ? desc._sceneAction.isBound() : desc._action.isBound();
        if ( bBound == false || isEnabled( desc, target ) == false )
            return false;

        if ( bSceneEdit )
        {
            // 한 번 실행이 되돌리기 한 단계다. 이름은 비운다 — 명령이 안에서 연 거래의 이름, 없으면 첫 기록의 이름이 남는다.
            EditorTransaction transaction;
            desc._sceneAction( target, transaction );
            return true;
        }
        desc._action( target );
        return true;
    }

    bool EditorCommandSubsystem::request( string_view commandID, const EditorCommandTarget& target )
    {
        const EditorCommandDesc* pDesc = find( commandID );
        if ( pDesc == nullptr || isEnabled( *pDesc, target ) == false )
            return false;
        if ( EditorCommandSubsystemInternal::isDeferredToGameStep( pDesc->_edit ) == false )
            return executeDesc( *pDesc, target ); // 씬을 바꾸지 않는 명령(창 · 저장 · 플레이 요청)은 UI 쪽에서 바로 — 씬은 명령 안에서 다시 명령으로 넘긴다
        _requestedQueue.push( RequestedCommand{ string( commandID ), target, {}, {} } );
        return true;
    }

    void EditorCommandSubsystem::requestHistoryMove( const Delegate<void()>& move )
    {
        if ( move.isBound() == false )
            return;
        _requestedQueue.push( RequestedCommand{ string{}, EditorCommandTarget{}, {}, move } );
    }

    void EditorCommandSubsystem::resetToFreshEditor()
    {
        _requestedQueue.clear(); // 앞 단계가 넘긴 편집이 다음 단계의 씬에 돌지 않게 한다
        markSynced( constant::InvalidIndex::kUint32, constant::InvalidIndex::kUint32 );
    }

    void EditorCommandSubsystem::markSynced( uint32 generation, uint32 textRevision )
    {
        _syncedGeneration   = generation;
        _syncedTextRevision = textRevision;
    }

    void EditorCommandSubsystem::runRequestedSceneCommands()
    {
        (void)_requestedQueue.takeAll( _listRunning );
        for ( const RequestedCommand& requested : _listRunning )
        {
            if ( requested._moveHistory.isBound() )
            {
                requested._moveHistory(); // 거래 밖 — 스택 움직임은 기록이 아니다
                continue;
            }
            if ( requested._commandID.empty() )
            {
                EditorTransaction transaction; // 한 편집이 되돌리기 한 단계다(명령 실행과 같다)
                requested._edit( transaction );
                continue;
            }
            (void)execute( requested._commandID, requested._target ); // 그 사이 꺼졌으면 아무 일도 없다(메뉴의 회색과 같은 조건)
        }
        _listRunning.clear();
    }

    void EditorCommandSubsystem::collectContextMenuItems( EditorCommandTargetType type, vector<EditorMenuItem>& outListItem ) const
    {
        outListItem.clear();
        if ( type == EditorCommandTargetType::None )
            return;
        vector<uint32> listIndex;
        for ( uint32 index = 0; index < static_cast<uint32>( _listCommand.size() ); ++index )
        {
            if ( _listCommand[index]._contextMenu == type )
                listIndex.push_back( index );
        }
        VectorUtil::sort<SortStability::Stable>( listIndex, [this]( uint32 lhsIndex, uint32 rhsIndex )
        { return _listCommand[lhsIndex]._contextMenuOrder < _listCommand[rhsIndex]._contextMenuOrder; } );
        for ( const uint32 commandIndex : listIndex )
        {
            const bool bSeparatorBefore = outListItem.empty() == false &&
                                          EditorCommandSubsystemInternal::isGroupBoundary( _listCommand[outListItem.back()._commandIndex]._contextMenuOrder,
                                                                                           _listCommand[commandIndex]._contextMenuOrder );
            outListItem.push_back( EditorMenuItem{ commandIndex, bSeparatorBefore } );
        }
    }

    void EditorCommandSubsystem::gatherContextMenu( const EditorCommandTarget& target, ContextMenuState& outState ) const
    {
        collectContextMenuItems( target._type, outState._listItem );
        outState._listEnabled.resize( outState._listItem.size() );
        for ( size_t index = 0; index < outState._listItem.size(); ++index )
        {
            outState._listEnabled[index] = isEnabled( _listCommand[outState._listItem[index]._commandIndex], target ) ? uint8{ 1 } : uint8{ 0 };
        }
    }

    bool EditorCommandSubsystem::validate( string& outReport ) const
    {
        outReport.clear();

        const size_t commandCount = _listCommand.size();
        for ( size_t index = 0; index < commandCount; ++index )
        {
            const EditorCommandDesc& desc = _listCommand[index];

            for ( size_t otherIndex = index + 1; otherIndex < commandCount; ++otherIndex )
            {
                const EditorCommandDesc& other = _listCommand[otherIndex];

                if ( desc._id == other._id )
                {
                    outReport += "중복 id: ";
                    outReport += desc._id;
                    outReport += "\n";
                }

                const bool bSameMenuSlot = desc._menuPath.empty() == false && desc._menuPath == other._menuPath && desc._menuOrder == other._menuOrder;
                if ( bSameMenuSlot )
                {
                    outReport += "같은 메뉴 순서 ";
                    outReport += desc._menuPath;
                    outReport += ": ";
                    outReport += desc._id;
                    outReport += " / ";
                    outReport += other._id;
                    outReport += "\n";
                }

                const bool bSameContextSlot = desc._contextMenu != EditorCommandTargetType::None && desc._contextMenu == other._contextMenu &&
                                              desc._contextMenuOrder == other._contextMenuOrder;
                if ( bSameContextSlot )
                {
                    outReport += "같은 맥락 메뉴 순서: ";
                    outReport += desc._id;
                    outReport += " / ";
                    outReport += other._id;
                    outReport += "\n";
                }

                // 한 액션을 두 명령이 부르면 한 번 눌러 둘이 돈다(예전의 같은 조합 두 처리기와 같은 결함).
                const bool bSharedAction = desc._inputAction.empty() == false && desc._inputAction == other._inputAction;
                if ( bSharedAction )
                {
                    outReport += "같은 입력 액션 ";
                    outReport += desc._inputAction;
                    outReport += ": ";
                    outReport += desc._id;
                    outReport += " / ";
                    outReport += other._id;
                    outReport += "\n";
                }
            }
        }

        // 메인 메뉴바는 한 단계 메뉴만 그리고, 그 밖의 메뉴는 코드가 경로로 부를 때만 그려진다 — 둘 다 아니면 그 항목은 어디에도 나오지 않는다.
        for ( const Menu& menu : _listMenu )
        {
            if ( menu._parentPath == commandmenu::kMainMenuBar || EditorCommandSubsystemInternal::isHostedMenuPath( menu._path ) )
                continue;
            outReport += "그려지지 않는 메뉴 경로 ";
            outReport += menu._path;
            outReport += " (부모가 ";
            outReport += commandmenu::kMainMenuBar;
            outReport += " 도 아니고 commandmenu::kArrHostedMenuPath 에도 없다): ";
            outReport += _listCommand[menu._listItem.front()._commandIndex]._id;
            outReport += "\n";
        }

        return outReport.empty();
    }

    void EditorCommandSubsystem::formatMenuLabel( const EditorCommandDesc& desc, StringBuilder<constant::buffer::kMax128>& outLabel )
    {
        outLabel.clear();
        if ( desc._icon.empty() == false )
        {
            outLabel.append( EditorIconGlyphTable::findGlyphByName( desc._icon.c_str() ) );
            outLabel.append( "  " );
        }
        outLabel.append( desc._label.c_str() );
    }

    void EditorCommandSubsystem::appendRegistrations( EditorCommandSubsystem& registry, EditorCommandInfoSet& texts )
    {
        using CommandRegistry = NamedEntryRegistry<EditorCommandRegistration>;
        vector<EditorCommandDesc> listDesc;
        listDesc.reserve( CommandRegistry::getCount() );
        for ( uint32 index = 0; index < CommandRegistry::getCount(); ++index )
        {
            const EditorCommandRegistration& row = CommandRegistry::getAt( index );
            EditorCommandDesc                desc{};
            desc._id = row._pID;
            if ( texts.apply( desc ) == false )
                continue;
            if ( row._pfnAction != nullptr )
                desc._action = row._pfnAction;
            if ( row._pfnSceneAction != nullptr )
                desc._sceneAction = row._pfnSceneAction;
            if ( row._pfnEnabled != nullptr )
                desc._enabledPredicate = row._pfnEnabled;
            desc._edit = row._edit;
            if ( row._pfnSubmenu != nullptr )
                desc._submenu = row._pfnSubmenu;
            listDesc.push_back( std::move( desc ) );
        }
        registry.registerCommands( std::move( listDesc ) ); // 메뉴는 끝에 한 번 다시 만든다
    }

    // 에디터 코어의 명령 표시 파일. 코어 파일들의 등록 줄이 쓰고, 확장 모듈은 자기 파일을 등록한다.
    SW_EDITOR_REGISTER( EditorCommandInfoRegistration, EditorCore, { "editor.commands", 0 }, "editor/commands/editor.commands.xml" );

    // 콘솔 명령 — 시나리오 · 콘솔 입력 줄이 부른다(`DevCommandRegistrySubsystem`). 그 기능 옆에 둔다(언리얼 Exec 명령이 그 시스템 파일에 있는 것과 같다).

    SW_DEV_COMMAND( EditorCommand, "editor", "editor <commandID> [assetID]", "Run an editor command by id (the command palette ids, e.g. scene.saveScene), on an asset when one is given",
                    &EditorCommandSubsystemInternal::runEditorCommand );

    // 이 종류의 등록 목록 — EditorModule 이미지에 하나(확장 DLL 의 등록자도 내보낸 이 함수로 오른다).
    SW_DEFINE_REGISTRY( EditorCommandRegistration::getEntries, EditorExtensionRegistrationList, RegistrationOrder::ByOrderThenName )

    SW_EDITOR_REGISTER( EditorGameStepRegistration, SceneCommands, { "sceneCommands", EditorGameStepOrder::kSceneCommands }, &EditorCommandSubsystemInternal::run );

    SW_EDITOR_SUBSYSTEM( EditorCommandSubsystem );
} // namespace sw::editor
