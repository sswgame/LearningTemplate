/**
 * @file EditorInputGUI.cpp
 * @brief 맥락 메뉴(R1 · R2 · R3 · R6), 끌어 놓기(`{종류, id}` 한 형식), 항목 클릭 · 포인터 상태, 비맥락 팝업의 ImGui 어댑터입니다.
 */
// 금지 헤더(EditorImGuiInputGuard.h)를 받지 않는 두 파일 중 하나다 — ImGui 입력을 직접 읽는 유일한 자리(표시 SW_EDITOR_INPUT_ADAPTER=1 은 CMake `sw_apply_editor_input_guard` 만 준다).
#include "pch.h"

#include "Editor/Common/Input/EditorInputGUI.h"

#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/PathText.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Commands/EditorCommandSubsystem.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorCommandGUI.h"
#include "Editor/Common/Input/EditorInputActionSubsystem.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Layout/EditorStateSubsystem.h"

#include "Engine/Platform/Input/RawInputEvent.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    namespace
    {
        struct EditorInputGUIInternal
        {
            /** @brief 열린 맥락 메뉴 하나의 상태입니다. 팝업은 여러 프레임 열려 있으므로 연 순간의 대상을 들고 있는다(에디터 범위 상태 저장소가 소유). */
            struct ContextMenuState
            {
                uint32              _popupKey{ 0 }; ///< 연 팝업의 ImGui id(0 = 없음)
                EditorCommandTarget _target{};      ///< 연 순간의 대상(선택 스냅숏)
            };

            /** @brief @p button 을 끌기 문턱 안에서 이번 프레임에 뗐으면 true 입니다(R1 — 끌었으면 비행 · 화면 이동이지 메뉴가 아니다). */
            static bool wasClickedWithoutDrag( ImGuiMouseButton button )
            {
                // 이번 누름 동안 가장 멀리 간 거리(ImGui 가 누를 때마다 새로 잰다)로 본다 — 뗀 자리만 보면 끌었다 되돌아온 누름이 클릭이 된다.
                // 문턱은 입력 맵의 값이다(`EditorInputActionSubsystem::processFrame` 이 `MouseDragThreshold` 에 넣는다).
                const ImGuiIO& io = ImGui::GetIO();
                return ImGui::IsMouseReleased( button ) && io.MouseDragMaxDistanceSqr[button] <= io.MouseDragThreshold * io.MouseDragThreshold;
            }

            /** @brief @p subject 의 자리 위에 마우스가 있으면 true 입니다. 항목이면 직전 항목, 빈 곳이면 창 위 · 어느 항목 밖입니다. */
            static bool isOverSubject( const EditorContextMenuSubject& subject )
            {
                if ( subject._hoveredID != 0 )
                    return ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenBlockedByPopup );
                return ImGui::IsWindowHovered( ImGuiHoveredFlags_AllowWhenBlockedByPopup ) && ImGui::IsAnyItemHovered() == false;
            }

            /** @brief 끌려 오는 페이로드가 우리 형식이고 받을 종류면 @p outPayload 에 담고 true 입니다(놓기 전에 보는 것 — 집합 밖이면 강조하지 않는다). */
            static bool peekAcceptedPayload( EditorPayloadKindSet acceptedKinds, EditorDragPayload& outPayload )
            {
                const ImGuiPayload* pPeek       = ImGui::GetDragDropPayload();
                const bool          bOurPayload = pPeek != nullptr && pPeek->IsDataType( EditorInputGUI::kPayloadTypeName ) &&
                                         pPeek->DataSize == static_cast<int32>( sizeof( EditorDragPayload ) );
                if ( bOurPayload == false )
                    return false;
                std::memcpy( &outPayload, pPeek->Data, sizeof( outPayload ) );
                return acceptedKinds.contains( outPayload._kind );
            }

            /** @brief `BeginDragDropTarget` 이 열린 뒤 우리 형식을 받습니다. 받았으면 @p outPayload 에 담고 true 이며, 놓인 것이면 @p outbDelivered 가 true 입니다. */
            static bool acceptOpenTarget( ImGuiDragDropFlags flags, EditorDragPayload& outPayload, bool& outbDelivered )
            {
                const ImGuiPayload* pPayload = ImGui::AcceptDragDropPayload( EditorInputGUI::kPayloadTypeName, flags );
                if ( pPayload == nullptr )
                    return false;
                std::memcpy( &outPayload, pPayload->Data, sizeof( outPayload ) );
                outbDelivered = pPayload->IsDelivery();
                return true;
            }

            /** @brief @p filter(쉼표 · 공백 · 탭 · 세미콜론으로 나눈 확장자 목록)가 비었거나 @p path 가 그중 하나와 맞으면(대소문자 무시) true 입니다. 한 개짜리(`".hlsl"`)도 같은 규칙이다. */
            static bool matchesExtensions( string_view path, string_view filter )
            {
                bool bAnyExtension = false;
                bool bMatched      = false;
                StringUtil::forEachToken( filter, ", \t;", [&]( string_view extension ) // 끌기 중 놓을 자리마다 프레임마다 돈다 — 목록을 만들지 않는다
                {
                    bAnyExtension = true;
                    bMatched      = PathText::hasExtension( path, extension );
                    return bMatched == false;
                } );
                return bMatched || bAnyExtension == false;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    bool EditorInputGUI::drawContextMenu( const EditorContextMenuSubject& subject )
    {
        EditorCommandSubsystem&                   registry = editor::getSubsystem<EditorCommandSubsystem>();
        EditorInputGUIInternal::ContextMenuState& state    = getEditorState<EditorInputGUIInternal::ContextMenuState>();
        const ImGuiID                             popupKey = ImGui::GetID( subject._pPopupID );
        EditorContextMenuState                    menuState; // 항목과 켜짐 — Model 이 모은 값만 읽는다(판정을 부르지 않는다)

        const bool bOpenRequested = subject._bCallerDecidesOpen
                                      ? subject._bOpenRequested
                                      : EditorInputGUIInternal::isOverSubject( subject ) && EditorInputGUIInternal::wasClickedWithoutDrag( ImGuiMouseButton_Right );
        if ( bOpenRequested )
        {
            bool                        bSelectOnlyHovered = false;
            static const vector<uint64> s_listNone{};
            const vector<uint64>&       listSelectedID = subject._pListSelectedID != nullptr ? *subject._pListSelectedID : s_listNone;
            EditorCommandTarget         target         = EditorCommandTarget::makeMenuTarget( subject._kind, subject._hoveredID, listSelectedID, bSelectOnlyHovered );
            target._worldPosition                      = subject._worldPosition;
            target._bHasWorldPosition                  = subject._bHasWorldPosition;
            registry.gatherContextMenu( target, menuState );
            if ( menuState.hasEnabledItem() )
            {
                if ( bSelectOnlyHovered && subject._selectOnly.isBound() )
                    subject._selectOnly( subject._hoveredID );
                state._popupKey = popupKey;
                state._target   = std::move( target );
                ImGui::OpenPopup( subject._pPopupID );
            }
        }

        if ( state._popupKey != popupKey )
            return false;
        string chosenCommandID;
        {
            const EditorPopupScope popup = beginPopup( subject._pPopupID );
            if ( popup.isOpen() == false )
                return false;
            // 팝업이 열려 있는 동안 항목은 연 순간의 대상 종류로 다시 모은다 — 모듈 리로드로 등록부가 바뀌어도 낡은 인덱스를 읽지 않는다.
            registry.gatherContextMenu( state._target, menuState );
            for ( size_t itemIndex = 0; itemIndex < menuState._listItem.size(); ++itemIndex )
            {
                const EditorMenuItem&    item = menuState._listItem[itemIndex];
                const EditorCommandDesc& desc = registry.getCommands()[item._commandIndex];
                if ( item._bSeparatorBefore )
                    ImGui::Separator();
                const bool bEnabled = menuState._listEnabled[itemIndex] != 0;
                // 시나리오가 누를 표식은 `menu.<명령 id>` 다 — 어느 창의 메뉴든 같은 명령은 같은 표식이다.
                if ( desc._submenu.isBound() )
                {
                    StringBuilder<constant::buffer::kMax128> menuLabel;
                    EditorCommandSubsystem::formatMenuLabel( desc, menuLabel );
                    // 하위 메뉴는 열린 동안 그 명령의 함수가 안을 그린다(대상에 따라 항목이 바뀌는 메뉴 — Add Component · Select All With).
                    const EditorMenuScope subMenu = EditorWidgets::beginMenu( menuLabel.c_str(), bEnabled ? nullptr : "" );
                    EditorAutomationMarks::recordFormat( "menu.%#", desc._id.c_str() );
                    if ( subMenu.isOpen() )
                        desc._submenu( state._target );
                    continue;
                }
                if ( EditorCommandGUI::drawCommandMenuItem( desc, bEnabled ) )
                    chosenCommandID = desc._id;
                EditorAutomationMarks::recordFormat( "menu.%#", desc._id.c_str() );
            }
        }
        // 고른 명령은 다음 프레임 첫머리에 실행한다 — 패널이 그리는 중인 목록(컴포넌트 카드 · 행)이 명령 뒤에 남지 않는다.
        if ( chosenCommandID.empty() == false )
        {
            editor::getSubsystem<EditorInputActionSubsystem>().queueCommand( chosenCommandID, state._target );
            state._popupKey = 0;
        }
        return true;
    }

    EditorDragSourceDesc EditorDragSourceDesc::ofAsset( const utf8* pAssetPath, EditorDragItemID itemID )
    {
        EditorDragSourceDesc desc{};
        desc._bEnabled = StringUtil::isNullOrEmpty( pAssetPath ) == false;
        if ( desc._bEnabled == false )
            return desc;
        // 경로 문자열을 싣지 않는다 — 끌기는 `{Asset, id}` 한 형식이고 경로는 id 표가 든다(받는 쪽이 이름을 비교하지 않는다).
        desc._payload       = EditorDragPayload{ EditorPayloadKind::Asset, EditorDragPayload::registerAssetID( pAssetPath ) };
        desc._pPreviewLabel = pAssetPath;
        desc._itemID        = itemID;
        return desc;
    }

    void EditorInputGUI::beginDragSource( const EditorDragSourceDesc& desc )
    {
        if ( desc._bEnabled == false )
            return;
        const ImGuiDragDropFlags flags = desc._itemID == EditorDragItemID::AllowNull ? ImGuiDragDropFlags_SourceAllowNullID : ImGuiDragDropFlags_None;
        const EditorPopupScope   source( ImGui::BeginDragDropSource( flags ), EditorPopupScope::Kind::DragSource );
        if ( source.isOpen() == false )
            return;
        (void)ImGui::SetDragDropPayload( kPayloadTypeName, &desc._payload, sizeof( desc._payload ) ); // 처음 실은 프레임인지는 쓰지 않는다
        // 받은 자리는 지난 프레임 값이다 — 원본은 놓을 자리보다 먼저 그려져 이번 프레임의 받음을 아직 모른다.
        const bool bAcceptedLastFrame = ImGui::GetCurrentContext()->DragDropAcceptIdPrev != 0;
        if ( bAcceptedLastFrame == false )
            ImGui::SetMouseCursor( ImGuiMouseCursor_NotAllowed );
        if ( desc._pPreviewLabel != nullptr )
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bAcceptedLastFrame == false );
            ImGui::TextUnformatted( desc._pPreviewLabel );
        }
    }

    bool EditorInputGUI::acceptDrop( const EditorDropTargetDesc& desc, EditorDropResult& outResult )
    {
        outResult._bDelivered = false;
        EditorDragPayload peeked{};
        if ( EditorInputGUIInternal::peekAcceptedPayload( desc._acceptedKinds, peeked ) == false )
            return false;
        // 놓을 자리를 열기 전에 거른다. 맞지 않는 에셋을 강조했다가 놓을 때 버리면 놓은 사람은 왜 안 됐는지 모른다(R11).
        const bool bFilterAsset = StringUtil::isNullOrEmpty( desc._pAssetExtensions ) == false && peeked._kind == EditorPayloadKind::Asset;
        if ( bFilterAsset )
        {
            const optional<string_view> draggedAssetID = EditorDragPayload::findAssetIDView( peeked._id );
            if ( draggedAssetID.has_value() && EditorInputGUIInternal::matchesExtensions( *draggedAssetID, desc._pAssetExtensions ) == false )
                return false;
        }

        const bool             bRect = desc._pRectID != nullptr;
        const ImRect           rect( ImVec2( desc._rectMin._x, desc._rectMin._y ), ImVec2( desc._rectMax._x, desc._rectMax._y ) );
        const EditorPopupScope target( bRect ? ImGui::BeginDragDropTargetCustom( rect, ImGui::GetID( desc._pRectID ) ) : ImGui::BeginDragDropTarget(),
                                       EditorPopupScope::Kind::DragTarget );
        if ( target.isOpen() == false )
            return false;
        const bool               bHover     = desc._phase == EditorDropPhase::Hover;
        const ImGuiDragDropFlags flags      = bHover ? ( ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect ) : ImGuiDragDropFlags_None;
        bool                     bDelivered = false;
        if ( EditorInputGUIInternal::acceptOpenTarget( flags, outResult._payload, bDelivered ) == false )
            return false;
        if ( bHover == false && bDelivered == false )
            return false;
        outResult._bDelivered = bDelivered;
        // 오브젝트 id 는 그 자체가 대상이다. 다른 종류는 이름 표로 이름을 되찾는다.
        const bool bNamed = outResult._payload._kind != EditorPayloadKind::GameObject;
        return bNamed == false || EditorDragPayload::findName( outResult._payload._kind, outResult._payload._id, outResult._name );
    }

    bool EditorInputGUI::peekPayload( EditorPayloadKindSet acceptedKinds, EditorDragPayload& outPayload )
    {
        return EditorInputGUIInternal::peekAcceptedPayload( acceptedKinds, outPayload );
    }

    EditorPopupScope::~EditorPopupScope()
    {
        if ( _bOpen == 0 )
            return;
        switch ( _kind )
        {
            case Kind::Popup:
                ImGui::EndPopup();
                break;
            case Kind::Tooltip:
                ImGui::EndTooltip();
                break;
            case Kind::DragSource:
                ImGui::EndDragDropSource();
                break;
            case Kind::DragTarget:
                ImGui::EndDragDropTarget();
                break;
        }
    }

    EditorPopupScope EditorInputGUI::beginItemTooltip()
    {
        // 막힌 항목에도 띄운다 — 막혔을 때 까닭이 가장 필요한 글이다(`EditorWidgets::drawTooltip` 과 같은 판정).
        const bool bHovered = ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort );
        return EditorPopupScope( bHovered && ImGui::BeginTooltip(), EditorPopupScope::Kind::Tooltip );
    }

    EditorPopupScope EditorInputGUI::beginTooltip()
    {
        return EditorPopupScope( ImGui::BeginTooltip(), EditorPopupScope::Kind::Tooltip );
    }

    EditorPopupScope EditorInputGUI::beginItemContextMenu( const utf8* pPopupID )
    {
        if ( ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenBlockedByPopup ) && EditorInputGUIInternal::wasClickedWithoutDrag( ImGuiMouseButton_Right ) )
            ImGui::OpenPopup( pPopupID );
        return EditorPopupScope( ImGui::BeginPopup( pPopupID ), EditorPopupScope::Kind::Popup );
    }

    EditorPopupScope EditorInputGUI::beginWindowContextMenu( const utf8* pPopupID )
    {
        const bool bOverEmpty = ImGui::IsWindowHovered( ImGuiHoveredFlags_AllowWhenBlockedByPopup ) && ImGui::IsAnyItemHovered() == false;
        if ( bOverEmpty && EditorInputGUIInternal::wasClickedWithoutDrag( ImGuiMouseButton_Right ) )
            ImGui::OpenPopup( pPopupID );
        return EditorPopupScope( ImGui::BeginPopup( pPopupID ), EditorPopupScope::Kind::Popup );
    }

    EditorPopupScope EditorInputGUI::beginPopup( const utf8* pPopupID, int32 windowFlags )
    {
        return EditorPopupScope( ImGui::BeginPopup( pPopupID, windowFlags ), EditorPopupScope::Kind::Popup );
    }

    EditorPopupScope EditorInputGUI::beginSizedPopup( const utf8* pPopupID, int32 windowFlags )
    {
        return EditorPopupScope( ImGui::BeginPopupEx( ImGui::GetID( pPopupID ), windowFlags ), EditorPopupScope::Kind::Popup );
    }

    EditorPopupScope EditorInputGUI::beginModal( const utf8* pPopupID, bool* pOpen, int32 windowFlags )
    {
        return EditorPopupScope( ImGui::BeginPopupModal( pPopupID, pOpen, windowFlags ), EditorPopupScope::Kind::Popup );
    }

    bool EditorInputGUI::wasItemClicked( EditorMouseButton button )
    {
        return ImGui::IsItemClicked( static_cast<ImGuiMouseButton>( button ) );
    }

    bool EditorInputGUI::wasItemDoubleClicked( EditorMouseButton button )
    {
        return ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked( static_cast<ImGuiMouseButton>( button ) );
    }

    bool EditorInputGUI::wasItemClickedWithoutDrag( EditorMouseButton button )
    {
        // 누른 항목은 뗀 프레임까지 활성일 수 있다 — 활성 항목에 막힌 호버도 센다.
        return ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenBlockedByActiveItem ) && EditorInputGUIInternal::wasClickedWithoutDrag( static_cast<ImGuiMouseButton>( button ) );
    }

    bool EditorInputGUI::wasItemResetRequested()
    {
        return wasItemClickedWithoutDrag( kResetToDefaultButton );
    }

    EditorPointerState EditorInputGUI::getPointerState()
    {
        const ImGuiIO&     io = ImGui::GetIO();
        EditorPointerState state{};
        state._position        = float2{ io.MousePos.x, io.MousePos.y };
        state._delta           = float2{ io.MouseDelta.x, io.MouseDelta.y };
        state._wheel           = io.MouseWheel;
        state._wheelHorizontal = io.MouseWheelH;
        state._modifierMask    = getModifierMask();
        for ( size_t index = 0; index < EditorPointerState::kButtonCount; ++index )
        {
            const ImGuiMouseButton button       = static_cast<ImGuiMouseButton>( index );
            state._arrDown[index]               = ImGui::IsMouseDown( button );
            state._arrPressed[index]            = ImGui::IsMouseClicked( button );
            state._arrReleased[index]           = ImGui::IsMouseReleased( button );
            state._arrDoubleClicked[index]      = ImGui::IsMouseDoubleClicked( button );
            state._arrDragging[index]           = ImGui::IsMouseDragging( button );
            state._arrClickedWithoutDrag[index] = EditorInputGUIInternal::wasClickedWithoutDrag( button );
            const ImVec2 dragDelta              = ImGui::GetMouseDragDelta( button, 0.0f );
            state._arrDragDelta[index]          = float2{ dragDelta.x, dragDelta.y };
        }
        return state;
    }

    uint8 EditorInputGUI::getModifierMask()
    {
        const ImGuiIO& io   = ImGui::GetIO();
        uint8          mask = ModifierKey::None;
        if ( io.KeyCtrl )
            mask = static_cast<uint8>( mask | ModifierKey::Ctrl );
        if ( io.KeyShift )
            mask = static_cast<uint8>( mask | ModifierKey::Shift );
        if ( io.KeyAlt )
            mask = static_cast<uint8>( mask | ModifierKey::Alt );
        if ( io.KeySuper )
            mask = static_cast<uint8>( mask | ModifierKey::Super );
        return mask;
    }

    bool EditorInputGUI::wasCancelPressed()
    {
        return ImGui::IsKeyPressed( ImGuiKey_Escape, false );
    }

    bool EditorInputGUI::wasEditKeyPressed( EditorEditKey key, bool bRepeat )
    {
        switch ( key )
        {
            case EditorEditKey::Up:
                return ImGui::IsKeyPressed( ImGuiKey_UpArrow, bRepeat );
            case EditorEditKey::Down:
                return ImGui::IsKeyPressed( ImGuiKey_DownArrow, bRepeat );
            case EditorEditKey::Enter:
                return ImGui::IsKeyPressed( ImGuiKey_Enter, bRepeat ) || ImGui::IsKeyPressed( ImGuiKey_KeypadEnter, bRepeat );
        }
        return false;
    }

    void EditorInputGUI::openPopup( const utf8* pPopupID )
    {
        (void)ImGui::OpenPopup( pPopupID ); // 이미 열려 있으면 그대로다
    }

    bool EditorDeferredPopup::openIfRequested( const utf8* pPopupID )
    {
        if ( _bRequested == false )
            return false;
        EditorInputGUI::openPopup( pPopupID );
        _bRequested = false;
        return true;
    }

    bool EditorInputGUI::wasActionTriggered( EditorInputAction action )
    {
        return editor::getSubsystem<EditorInputActionSubsystem>().wasActionTriggered( action );
    }

    bool EditorInputGUI::isActionDown( EditorInputAction action )
    {
        return editor::getSubsystem<EditorInputActionSubsystem>().isActionDown( action );
    }

    void EditorInputGUI::setModeLayerEnabled( string_view layer, bool bEnabled )
    {
        editor::getSubsystem<EditorInputActionSubsystem>().getShortcuts().setModeLayerEnabled( layer, bEnabled );
    }
} // namespace sw::editor
