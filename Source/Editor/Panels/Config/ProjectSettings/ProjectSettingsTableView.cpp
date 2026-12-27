#include "pch.h"

#include "Editor/Panels/Config/ProjectSettings/ProjectSettingsTableView.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Panels/Config/ProjectSettings/Model/ProjectSettingsJSONDocument.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widgets/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct ProjectSettingsTableViewInternal
        {
            /** @brief 이 글자 수를 넘거나 줄바꿈이 든 글은 여러 줄 칸으로 보인다(표의 `_comment` · 사유 글). */
            static constexpr size_t kSingleLineLimit = 80;
            /** @brief 여러 줄 칸의 한 줄 글자 수 어림과 줄 수 범위입니다. */
            static constexpr size_t kCharactersPerLine = 70;
            static constexpr uint32 kMinLines          = 2;
            static constexpr uint32 kMaxLines          = 6;

            static bool isMultiline( const string& text ) { return text.size() > kSingleLineLimit || StringUtil::contains( text, "\n" ); }

            /**
             * @brief 화면 밖의 한 줄 말단 행이면 높이만 두고 true 입니다. 린트 표는 키가 9000 개라 다 그리면 프레임마다 수십 ms 다.
             * @details 화면 위아래 두 줄은 그려 키보드 이동이 이어지게 한다. 여러 줄 칸 · 컨테이너는 높이가 달라 늘 그린다.
             */
            static bool skipOffscreenRow( const ProjectSettingsJSONNode& value )
            {
                const bool bContainer = value._type == JSONType::Array || value._type == JSONType::Object;
                const bool bMultiline = value._type == JSONType::String && isMultiline( value._text );
                if ( bContainer || bMultiline )
                    return false;
                const float32 height = ImGui::GetFrameHeight();
                const float32 margin = height * 2.0f;
                const ImVec2  cursor = ImGui::GetCursorScreenPos();
                if ( ImGui::IsRectVisible( ImVec2{ cursor.x, cursor.y - margin }, ImVec2{ cursor.x + 1.0f, cursor.y + height + margin } ) )
                    return false;
                EditorWidgets::dummy( EditorSize::measured( 0.0f, height ) );
                return true;
            }
        };
    } // namespace

    ProjectSettingsTableView::ProjectSettingsTableView()
        : _numberDraft{}
        , _newKeyDraft{}
        , _pendingKey{}
        , _status{}
        , _path{}
        , _leafText{}
        , _pendingNode{ kNoNode }
        , _pendingIndex{ 0 }
        , _activeNode{ kNoNode }
        , _pendingEdit{ PendingEdit::None }
        , _bEdited{ 0 }
    {
    }

    void ProjectSettingsTableView::resetDraft()
    {
        _numberDraft.reset();
        _newKeyDraft.reset();
        _activeNode  = kNoNode;
        _pendingEdit = PendingEdit::None;
    }

    bool ProjectSettingsTableView::draw( ProjectSettingsJSONDocument& document, string& outStatus )
    {
        _bEdited = 0;
        _status  = {};
        if ( document.isOpen() == false )
            return false;
        {
            const ScopedEditorChrome       disabledScope = EditorChrome::beginDisabled( document.isReadOnly() );
            const ProjectSettingsJSONNode& root          = document.getNode( ProjectSettingsJSONDocument::kRootNode );
            // 루트 객체는 머리 행 없이 멤버를 바로 보인다(파일 하나가 곧 페이지다). 루트가 배열 · 말단이면 한 행으로 그린다.
            if ( root._type == JSONType::Object )
            {
                for ( size_t index = 0; index < root._listChild.size(); ++index )
                {
                    const uint32                   child      = root._listChild[index];
                    const ProjectSettingsJSONNode& childValue = document.getNode( child );
                    if ( child != _activeNode && ProjectSettingsTableViewInternal::skipOffscreenRow( childValue ) )
                        continue;
                    // 나무를 내려가는 호출이다 — 자식을 `node` 로, 그 부모를 `parentNode` 로 넘기는 차례가 맞다. 검사기는 인자 이름이 다른 인자 이름과 닮았다고 짚는다(아래 세 곳도 같다).
                    // NOLINTNEXTLINE(readability-suspicious-call-argument)
                    drawNode( document, child, childValue._key.c_str(), childValue._key, ProjectSettingsJSONDocument::kRootNode, index );
                }
            }
            else
            {
                // NOLINTNEXTLINE(readability-suspicious-call-argument)
                drawNode( document, ProjectSettingsJSONDocument::kRootNode, "(root)", {}, kNoNode, 0 );
            }
        }
        const bool bApplied = applyPendingEdit( document );
        if ( _status.empty() == false )
            outStatus = _status;
        return bApplied || _bEdited != 0;
    }

    void ProjectSettingsTableView::drawNode( ProjectSettingsJSONDocument& document, uint32 node, const utf8* pLabel, string_view pathPart, uint32 parentNode, size_t childIndex )
    {
        const ProjectSettingsJSONNode& value = document.getNode( node );
        const ScopedEditorID           idScope( static_cast<int32>( node ) );
        const size_t                   outerPathLength = _path.size();
        if ( outerPathLength != 0 )
            _path.push_back( '.' );
        _path.append( pathPart );
        if ( value._type != JSONType::Array && value._type != JSONType::Object )
        {
            EditorWidgets::drawPropertyRowLabel( pLabel, _path.c_str() );
            drawRemoveButton( document, parentNode, childIndex );
            drawLeaf( document, node );
        }
        else
        {
            drawBranch( document, node, pLabel, parentNode, childIndex );
        }
        _path.resize( outerPathLength );
    }

    void ProjectSettingsTableView::drawBranch( ProjectSettingsJSONDocument& document, uint32 node, const utf8* pLabel, uint32 parentNode, size_t childIndex )
    {
        const ProjectSettingsJSONNode& value = document.getNode( node );
        const ScopedEditorTreeNode     tree  = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Node, pLabel, EditorTreeNodeFlags::SpanAvailWidth, "##node" } );
        EditorAutomationTags::recordFormat( "projectsettings.table.%#", _path );
        ImGui::SameLine();
        fixed_string<constant::buffer::kMax32> countText;
        formatstring( countText, value._type == JSONType::Array ? "%# items" : "%# keys", value._listChild.size() );
        EditorThemeUtil::textMuted( countText.c_str() );
        ImGui::SameLine();
        drawRemoveButton( document, parentNode, childIndex );
        ImGui::NewLine();
        if ( tree.isOpen() == false )
            return;
        if ( value._type == JSONType::Array )
        {
            if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, "+ Add" } ) )
            {
                _pendingEdit = PendingEdit::AddItem;
                _pendingNode = node;
            }
            EditorAutomationTags::recordFormat( "projectsettings.table.%#.add", _path );
        }
        else
        {
            // 맵 키는 칸에 치고 Enter 로 더한다(프로퍼티 그리드의 맵 더하기 행과 같다). 값은 빈 글이다 — 형식이 다르면 파일을 고친 뒤 되돌리기로 다시 읽는다.
            EditorWidth::fill().applyToNextItem();
            if ( EditorWidgets::drawCommittedHintText( SW_WIDGET_ID( "##addkey" ), "New key, then Enter", _newKeyDraft, _pendingKey ) )
            {
                _pendingEdit = PendingEdit::AddMember;
                _pendingNode = node;
            }
            EditorAutomationTags::recordFormat( "projectsettings.table.%#.add", _path );
        }
        for ( size_t index = 0; index < value._listChild.size(); ++index )
        {
            const uint32                   child      = value._listChild[index];
            const ProjectSettingsJSONNode& childValue = document.getNode( child );
            if ( child != _activeNode && ProjectSettingsTableViewInternal::skipOffscreenRow( childValue ) )
                continue;
            if ( value._type == JSONType::Array )
            {
                fixed_string<constant::buffer::kMax32> indexText;
                fixed_string<constant::buffer::kMax32> label;
                formatstring( indexText, "%#", index );
                formatstring( label, "[%#]", index );
                // NOLINTNEXTLINE(readability-suspicious-call-argument)
                drawNode( document, child, label.c_str(), indexText.c_str(), node, index );
            }
            else
            {
                // NOLINTNEXTLINE(readability-suspicious-call-argument)
                drawNode( document, child, childValue._key.c_str(), childValue._key, node, index );
            }
        }
    }

    void ProjectSettingsTableView::drawLeaf( ProjectSettingsJSONDocument& document, uint32 node )
    {
        using Internal                       = ProjectSettingsTableViewInternal;
        const ProjectSettingsJSONNode& value = document.getNode( node );
        switch ( value._type )
        {
            case JSONType::String:
            {
                string& text           = _leafText;
                text                   = value._text;
                const bool   bLong     = Internal::isMultiline( text );
                const uint32 lineCount = MathUtil::clamp( static_cast<uint32>( text.size() / Internal::kCharactersPerLine ) + 1u, Internal::kMinLines, Internal::kMaxLines );
                const bool   bChanged  = bLong ? EditorWidgets::drawTextFieldMultiline( "##value", text, lineCount ) : EditorWidgets::drawTextField( "##value", text, EditorWidth::fill() );
                if ( bChanged && document.setLeafText( node, text ) )
                    _bEdited = 1;
                break;
            }
            case JSONType::Number:
            {
                // 고치는 동안은 초안에 둔다. 칸을 떠날 때 JSON 수인지 보고 넣는다(위 칸을 눌러 떠나도 떠나는 칸의 글이 남는다).
                string text;
                if ( EditorWidgets::drawCommittedText( "##value", _numberDraft, value._text, text ) )
                    applyDraftResult( document.commitNumberText( node, text, _path ) );
                break;
            }
            case JSONType::Bool:
            {
                bool bValue = value._text == "true";
                if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, "##value", &bValue } ) && document.setLeafText( node, bValue ? "true" : "false" ) )
                    _bEdited = 1;
                break;
            }
            case JSONType::Null:
            case JSONType::Array:
            case JSONType::Object:
            {
                EditorThemeUtil::textMuted( "null" );
                break;
            }
        }
        // 끌거나 치는 칸은 화면 밖으로 밀려도 계속 그린다 — 안 그리면 ImGui 가 활성을 풀어 칸을 떠난 글이 들어가지 않는다
        if ( ImGui::IsItemActive() )
            _activeNode = node;
        else if ( _activeNode == node )
            _activeNode = kNoNode;
        EditorAutomationTags::recordFormat( "projectsettings.table.%#", _path );
    }

    void ProjectSettingsTableView::drawRemoveButton( const ProjectSettingsJSONDocument& document, uint32 parentNode, size_t childIndex )
    {
        if ( parentNode == kNoNode || document.isReadOnly() )
            return;
        if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, "x" } ) )
        {
            _pendingEdit  = PendingEdit::Remove;
            _pendingNode  = parentNode;
            _pendingIndex = childIndex;
        }
        EditorAutomationTags::recordFormat( "projectsettings.table.%#.remove", _path );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdVerb", "Remove" ) );
        ImGui::SameLine();
    }

    bool ProjectSettingsTableView::applyPendingEdit( ProjectSettingsJSONDocument& document )
    {
        const PendingEdit edit = _pendingEdit;
        _pendingEdit           = PendingEdit::None;
        switch ( edit )
        {
            case PendingEdit::None:
            {
                return false;
            }
            case PendingEdit::AddItem:
            {
                return document.addArrayItem( _pendingNode ).has_value();
            }
            case PendingEdit::AddMember:
            {
                if ( document.addObjectMember( _pendingNode, _pendingKey ) )
                    return true;
                StringBuilder<constant::buffer::kMax512> statusBuilder;
                statusBuilder.appendFormat( "'%#' is already a key here", _pendingKey );
                _status = statusBuilder.toString();
                return false;
            }
            case PendingEdit::Remove:
            {
                _numberDraft.reset(); // 뺀 칸의 초안을 남기지 않는다
                return document.removeChild( _pendingNode, _pendingIndex );
            }
        }
        return false;
    }

    void ProjectSettingsTableView::applyDraftResult( const expected<bool>& result )
    {
        if ( result.has_value() == false )
            _status = toString( result.error() );
        else if ( *result )
            _bEdited = 1;
    }
} // namespace sw::editor
