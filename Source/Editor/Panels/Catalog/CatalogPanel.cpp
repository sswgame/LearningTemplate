#include "pch.h"

#include "Editor/Panels/Catalog/CatalogPanel.h"

#include "Core/File/PathText.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Panels/Catalog/Model/CatalogValidation.h"

#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct CatalogPanelInternal
        {
            static constexpr EditorPanelSize kInitialSize = EditorPanelSize::ofText( 133.0f, 36.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
            /** @brief 열린 카탈로그 편집기입니다. 닫혔으면 nullptr 입니다(감시 값이 읽는다). */
            [[nodiscard]] static const CatalogPanel* findOpenPanel()
            {
                return EditorPanelRegistrySubsystem::findOpenPanelInEditorScope<CatalogPanel>();
            }

            [[nodiscard]] static bool readFileCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const CatalogPanel* pPanel = findOpenPanel();
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getFileCount() );
                return true;
            }

            [[nodiscard]] static bool readRowCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const CatalogPanel* pPanel = findOpenPanel();
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->countRows() );
                return true;
            }

            /** @brief 감시 값 `Editor.CatalogTextBytes` - 고치는 원문의 크기입니다. 부모와 같은 값을 적으면 원문이 처음과 같아지는지 시나리오가 봅니다. */
            [[nodiscard]] static bool readTextBytes( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const CatalogPanel* pPanel = findOpenPanel();
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getTextByteCount() );
                return true;
            }

            [[nodiscard]] static bool readValidation( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
            {
                const CatalogPanel* pPanel = findOpenPanel();
                if ( pPanel == nullptr )
                    return false;
                outValue.setEnum( pPanel->getValidationState() );
                return true;
            }

            static constexpr float32 kFileListColumns = 43.0f; ///< 파일 목록 폭(글자 칸 수)
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    CatalogPanel::CatalogPanel()
        : CatalogPanelBase( CatalogPanelDesc{ CatalogPanelInternal::kInitialSize, "catalog", EditorWidth::columns( CatalogPanelInternal::kFileListColumns ) } )
        , _filter{}
        , _fileList{}
        , _listFileGroup{}
        , _indexJob{}
        , _session{ getDocumentCommandStack(), &getInheritanceSource(), SW_DELEGATE_LAMBDA( CatalogDocument::InteractionDelegate, []()
    { return EditorWidgets::getEditInteraction(); } ) } // 기반이 먼저 섰다. 문서의 편집이 이 패널의 문서 스택에 올라 Ctrl+Z · History 창이 닿는다
        , _tableEditor{}
        , _bIndexLoaded{ SW_FALSE }
        , _bRawMode{ false }
    {
        _session.editDocument().registerUndoApplied( SW_DELEGATE_LAMBDA( Delegate<void()>, [this]()
        { _tableEditor.reset(); } ) ); // 되돌린 원문에서 표 편집기의 열린 칸 · 고른 곡선이 낡는다. Ctrl+Z · History 창 · 단추 어느 입구든 돈다
    }

    void CatalogPanel::updateCatalog()
    {
        vector<EditorAssetIndexEntry> listEntry;
        const EditorJobPoll           poll = _indexJob.take( listEntry );
        if ( poll == EditorJobPoll::Ready )
        {
            rebuildFileList( listEntry );
            _bIndexLoaded = SW_TRUE;
        }
    }

    void CatalogPanel::onPanelOpened()
    {
        // 색인은 열 때 한 번 낸다 — 결과가 오기 전 목록은 "찾는 중" 뼈대다(`drawCatalogList`). 다시 연 패널은 앞 색인을 그대로 쓴다(새로 고침은 툴바).
        if ( _bIndexLoaded == SW_FALSE )
            _indexJob.request();
    }

    void CatalogPanel::rebuildFileList( const vector<EditorAssetIndexEntry>& listEntry )
    {
        vector<CatalogFileRow>      listRow;
        vector<const AssetTypeDef*> listKind;
        for ( const EditorAssetIndexEntry& entry : listEntry )
        {
            AssetTypeRegistry::collectPathMatches( entry._path, listKind );
            if ( listKind.size() != 1 )
                continue; // 카탈로그가 아니거나(0) 종류가 겹치는(스키마 테스트가 잡는다) 파일은 이 창이 다루지 않는다
            listRow.push_back( CatalogFileRow{ entry._path, string{ listKind[0]->_name } } );
        }
        _fileList.setRows( std::move( listRow ) );
    }

    void CatalogPanel::drawToolbarLead()
    {
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "RefreshFiles" ) } ) )
        {
            _bIndexLoaded = SW_FALSE;
            _indexJob.request();
        }
        EditorAutomationMarks::record( "catalog.refresh" );
    }

    void CatalogPanel::drawToolbarTail()
    {
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "Validate" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "Validate" ) } ) )
            validateSavedFile();
        EditorAutomationMarks::record( "catalog.validate" );
        EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "RawText" ) ) );
        EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdLabel", "RawText" ), &_bRawMode } );
    }

    void CatalogPanel::drawCatalogList()
    {
        EditorWidgets::drawSearchField( "##catalogFilter", _filter, SW_LOCKEY( "EditorCatalog", "FilterHint" ), EditorWidth::fill(), false );
        EditorAutomationMarks::record( "catalog.filter" );
        if ( _bIndexLoaded == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorCatalog", "Scanning" ) );
            return;
        }
        if ( _fileList.getRows().empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorCatalog", "NoKinds" ) );
            return;
        }

        if ( _fileList.collectGroups( _filter.c_str(), _listFileGroup ) == 0 )
        {
            EditorWidgets::drawNoSearchResultHint( _filter.c_str() ); // 머리만 남으면 왜 비었는지 알 수 없다
            return;
        }
        bool bFirstFile = true;
        for ( const CatalogFileGroup& group : _listFileGroup )
        {
            StringBuilder<constant::buffer::kMax128> header;
            header.appendFormat( "%# (%#)###kind_%#", group._kindLabel, group._listRow.size(), group._kindLabel );
            // 종류는 트리 노드(띠 없는 머리)로, 줄은 파일 이름 + 회색 폴더 — 좁은 왼쪽 칸에서 전체 경로가 잘려 같은 종류의 파일이 구분되지 않았다(uiaudit 24).
            const EditorTreeNodeScope kindNode = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Node, header.c_str(), EditorTreeNodeFlags::DefaultOpen | EditorTreeNodeFlags::SpanAvailWidth | EditorTreeNodeFlags::NoPushOnOpen } );
            if ( kindNode.isOpen() == false )
                continue;
            for ( const uint32 rowIndex : group._listRow )
            {
                const CatalogFileRow&                   file      = _fileList.getRows()[rowIndex];
                const bool                              bSelected = file._assetID == getLoadedAssetPath();
                const string                            fileName{ PathText::getFileNamePart( file._assetID ) };
                fixed_string<constant::buffer::kMax512> label;
                formatstring( label.data(), label.capacity(), "%###%#", fileName, file._assetID );
                if ( EditorWidgets::drawSelectable( { label.c_str(), bSelected } ) && bSelected == false )
                {
                    if ( _session.getDocument().isUnsaved() )
                        _session.setStatus( SW_LOCKEY( "EditorCatalog", "SaveOrRevertFirst" ) );
                    else
                        requestOpenDocument( file._assetID ); // 콘텐츠 브라우저와 같은 길 — 다음 그리기의 `updateFocusedDocument` 가 연다
                }
                if ( bFirstFile )
                {
                    EditorAutomationMarks::record( "catalog.file.first" ); // 표식은 마지막 항목을 가리킨다 — 회색 폴더 글보다 먼저
                    bFirstFile = false;
                }
                EditorWidgets::drawTooltip( file._assetID.c_str() );
                const string_view folder = string_view( file._assetID ).substr( 0, file._assetID.size() - fileName.size() );
                if ( folder.empty() == false )
                {
                    // 선택 줄은 폭 전체를 쓰므로 같은 줄에 잇지 않고 그 줄 위, 파일 이름 뒤에 회색으로 얹는다(배치는 바꾸지 않는다).
                    const ImVec2  itemMin = ImGui::GetItemRectMin();
                    const float32 textY   = itemMin.y + ( ImGui::GetItemRectSize().y - ImGui::GetFontSize() ) * 0.5f; // 선택 줄이 이름을 세로 가운데에 그리는 자리
                    const ImVec2  at{ itemMin.x + ImGui::CalcTextSize( fileName.c_str() ).x + ImGui::GetStyle().ItemSpacing.x, textY };
                    ImGui::GetWindowDrawList()->AddText( at, ImGui::GetColorU32( ImGuiCol_TextDisabled ), folder.data(), folder.data() + folder.size() );
                }
            }
        }
    }

    const utf8* CatalogPanel::getNoFileHint() const
    {
        return SW_LOCKEY( "EdLabel", "PickACatalogFileOnTheLeft" );
    }

    void CatalogPanel::drawCatalogEditor()
    {
        CatalogDocument& document = _session.editDocument();
        document.flushEdit(); // 지난 프레임에 칸 · 글 상자를 떠났으면 친 편집이 되돌리기 한 단계로 오른다
        ImGui::Text( "%s", getLoadedAssetPath().c_str() );
        ImGui::SameLine();
        ImGui::TextDisabled( "[%s]%s", _session.getKindLabel().c_str(), document.isUnsaved() ? " *" : "" );
        ImGui::Separator();

        if ( _bRawMode || document.isParsed() == false )
        {
            if ( document.isParsed() == false )
                ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", SW_LOCKEYFORMAT( "EdFormat", "TheFileIsNot", TextArgumentList().addText( "error", document.getError().c_str() ) ).c_str() );
            string raw = document.getText();
            // 줄 수를 부호 있게 센다 — 남은 높이가 한 줄도 안 되면 부호 없는 뺄셈이 넘쳐 글 상자가 터무니없는 높이가 되었다.
            const int32 lineCount = MathUtil::max( static_cast<int32>( ImGui::GetContentRegionAvail().y / ImGui::GetTextLineHeightWithSpacing() ) - 1, 4 );
            if ( EditorWidgets::drawTextFieldMultiline( "##catalogRaw", raw, static_cast<uint32>( lineCount ) ) )
                document.replaceText( raw );
            return;
        }

        const bool bChanged = _tableEditor.draw( document );
        if ( bChanged || _tableEditor.takeEditFailed() )
            _session.setStatus( _tableEditor.getLastActionText() );
    }

    void CatalogPanel::drawValidationDetail()
    {
        // 이번 저장 전 글이 없으면(방금 연 파일) 되쓸 것이 없다 — 같은 글을 되쓰는 단추를 보이지 않는다.
        if ( _session.canRestorePrevious() == false )
            return;
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "RestorePreviousFile" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdText", "RestorePreviousFile" ) } ) )
            restorePreviousFile();
        EditorAutomationMarks::record( "catalog.restore" );
    }

    bool CatalogPanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        vector<const AssetTypeDef*> listKind;
        AssetTypeRegistry::collectPathMatches( assetPath, listKind );
        return listKind.size() == 1;
    }

    ToolAssetLoadResult CatalogPanel::loadDocument( string_view path )
    {
        const ToolAssetLoadResult result = _session.loadDocument( path ); // 읽지 못하면 앞 파일이 그대로다 — 앞 글을 이 파일에 저장하지 않는다
        if ( result != ToolAssetLoadResult::Malformed )
            _tableEditor.reset();
        return result;
    }

    void CatalogPanel::validateSavedFile()
    {
        _session.clearValidation();
        const string&       kindLabel = _session.getKindLabel();
        const AssetTypeDef* pKind     = kindLabel.empty() ? nullptr : AssetTypeRegistry::findType( kindLabel );
        if ( pKind == nullptr )
        {
            _session.setStatus( "No registered kind - nothing to validate with" );
            return;
        }
        vector<string> listWarning;
        const bool     bLoaded = CatalogValidation::validate( *pKind, getLoadedAssetPath(), listWarning );
        _session.onValidated( bLoaded, std::move( listWarning ) );
        if ( _session.getValidationState() == CatalogFileSession::ValidationState::Passed )
            SW_LOG_INFO_ID( "Catalog.ValidationPassed", "Catalog validation passed (%#)", kindLabel.c_str() );
        else
            SW_LOG_INFO_ID( "CatalogPanel.CatalogValidationFailedWarnings", "Catalog validation failed (%#): %# warnings", kindLabel.c_str(), _session.getWarnings().size() );
    }

    void CatalogPanel::restorePreviousFile()
    {
        if ( hasFile() == false )
            return;
        const optional<DiskPath> absolutePath = getDocumentDiskPath();
        const AssetWriteResult   written      = absolutePath.has_value() ? getAssetWriter().writeText( *absolutePath, _session.getPreviousText() ) : AssetWriteResult::Failed;
        if ( written == AssetWriteResult::Refused )
            return; // 문이 이미 알렸다
        if ( written == AssetWriteResult::Failed )
        {
            SW_LOG_ERROR_ID( "CatalogPanel.CouldNotRestoreCatalog", "Could not restore catalog file '%#'", getLoadedAssetPath().c_str() );
            _session.setStatus( "Could not restore the file" );
            return;
        }
        _session.onRestored();
        _tableEditor.reset();
        validateSavedFile();
        _session.setStatus( "Restored the file as it was before saving" ); // 검증이 상태 줄을 비우므로 그 뒤에 적는다
        SW_LOG_INFO_ID( "CatalogPanel.CatalogRestored", "Catalog restored %#", getLoadedAssetPath().c_str() );
    }

    SW_EDITOR_PANEL( CatalogPanel, CatalogPanel::kPanelID, EditorPanelCategory::Tool, 1710 );
} // namespace sw::editor

namespace sw
{
    SW_AUTOMATION_WATCH( catalogFileCount, "Editor.CatalogFileCount", "Catalog files the Catalog Editor lists (0 until its scan finishes)",
                         &editor::CatalogPanelInternal::readFileCount, Simulation );
    SW_AUTOMATION_WATCH( catalogRowCount, "Editor.CatalogRowCount", "Rows (elements under the root) of the catalog file open in the Catalog Editor",
                         &editor::CatalogPanelInternal::readRowCount, Simulation );
    SW_AUTOMATION_WATCH( catalogTextBytes, "Editor.CatalogTextBytes", "Size in bytes of the text of the catalog file open in the Catalog Editor", &editor::CatalogPanelInternal::readTextBytes, Simulation );
    SW_AUTOMATION_WATCH( catalogValidation, "Editor.CatalogValidation", "CatalogValidationState name of the last validation of the open catalog file",
                         &editor::CatalogPanelInternal::readValidation, Simulation );
} // namespace sw
