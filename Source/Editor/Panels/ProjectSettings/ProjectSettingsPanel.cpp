#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/Color.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"
#include "Dev/Tools/AssetReload/ConfigHotReloadSubsystem.h"

#include "Editor/Common/Commands/EditorCommandSubsystem.h"
#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/Config/EditorPaths.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Panel/EditorStateDocumentPanel.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/Model/EditorDisplayNameUtil.h"
#include "Editor/Common/Widgets/PropertyGrid/EditorPropertyGrid.h"
#include "Editor/Panels/ProjectSettings/Model/ProjectSettingsEntry.h"
#include "Editor/Panels/ProjectSettings/Model/ProjectSettingsPage.h"
#include "Editor/Panels/ProjectSettings/ProjectSettingsTableView.h"

#include "Engine/Config/PackEngineSettings.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Localization/LocalizedText.h"

#include "Foundation/Reflection/TypeInfo.h"

#include <imgui.h>

namespace sw
{
    struct PropertyInfo;
} // namespace sw

namespace sw::editor
{
    /**
     * @class ProjectSettingsPanel
     * @brief 언리얼 Project Settings · 유니티 Project Settings 에 해당합니다. 왼쪽은 설정 파일 목록, 오른쪽은 고른 파일의 그리드입니다.
     * @details 목록은 활성 팩의 `<Engine>` 요소(맨 앞)와 설정 테이블이 파일에서 읽은 설정에서 만든다(`ProjectSettingsEntry`). 저장은 Save(또는 Ctrl+S)로 하고, 기본값과 같은 값은 파일에서 지운다.
     *          저장하면 엔진의 `ConfigHotReloadSubsystem::reloadChangedFile` 이 호스트 설정을 제자리에서 다시 읽는다(`ConfigSubsystem::reloadConfigFile`).
     *          창 시작 값만 쓰는 필드(창 크기 · 백엔드)는 다음 실행부터 반영된다.
     */
    class ProjectSettingsPanel final : public EditorStateDocumentPanel
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelRegistrySubsystem::findPanel<…>` · `setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "projectsettings";

        ProjectSettingsPanel();
        ~ProjectSettingsPanel() override;

        const utf8* getPanelTitle() const override { return "Project Settings"; }
        void        drawContent() override;

        /** @brief 지난 프레임 목록에 오른 설정 파일 수입니다(감시 값 `Editor.ProjectSettingsPageCount`). */
        static uint32 getPageCount();
        /** @brief 고른 파일의 현재 값에서 기본값과 다른 키 수입니다(감시 값 `Editor.ProjectSettingsKeyCount`). 고른 파일이 없으면 0 입니다. */
        static uint32 getSelectedKeyCount();
        /** @brief 저장하지 않은 편집이 있는 파일 수입니다(감시 값 `Editor.ProjectSettingsDirtyPageCount`). */
        static uint32 getDirtyPageCount();

    protected:
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;
        /** @brief 고친 설정 파일들(`ProjectSettingsPage::_absolutePath`)입니다 — `saveDocument` 가 고친 페이지만 쓴다. */
        void collectFilesToSave( vector<DiskPath>& outListPath ) const override;
        void revertDocument() override;
        /** @brief 고친 설정 파일 하나의 저장 글입니다(`ProjectSettingsPage::tryMakeText`). */
        [[nodiscard]] expected<string> tryMakeFileText( const DiskPath& absolutePath ) const override;
        [[nodiscard]] bool             isEditingFile( const DiskPath& absolutePath ) override;
        /** @brief 설정 파일 하나의 사본 글을 그 페이지에 입히고 고릅니다. 되돌리기 단계는 버립니다. */
        [[nodiscard]] bool applyFileText( const DiskPath& absolutePath, const string& text ) override;

    private:
        using Page = ProjectSettingsPage;

    private:
        void reloadCatalog();
        /** @brief 그리드의 쓰기 @p apply 를 고른 페이지 문서의 편집 한 번으로 감쌉니다(`ProjectSettingsDocument::applyEdit`). */
        [[nodiscard]] bool applyPropertyEdit( const PropertyInfo& prop, const Delegate<bool()>& apply );
        void               refreshDirtyState();
        /** @brief 파일 @p absolutePath 의 페이지입니다. 목록에 없으면 nullptr 입니다. */
        Page* findPage( const DiskPath& absolutePath ) const;
        void  drawPageList();
        void  drawPageDetail( Page& page );
        void  drawPageActions( Page& page );
        void  selectPage( Page& page );
        /** @brief 되돌리기 단계가 페이지 문서를 움직인 뒤 초안 · 미저장 표시를 맞춥니다. */
        void onUndoMoved();

    private:
        vector<unique_ptr<Page>> _listPage;
        EditorPropertyGrid       _grid;
        ProjectSettingsTableView _tableView;
        Page*                    _pSelected;
        string                   _statusText;
        uint8                    _bCatalogLoaded : 1;
    };

    namespace
    {
        struct ProjectSettingsPanelInternal
        {
            static constexpr EditorPanelSize kInitialSize = EditorPanelSize::ofText( 109.0f, 27.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
            [[nodiscard]] static bool        readPageCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = static_cast<float64>( ProjectSettingsPanel::getPageCount() );
                return true;
            }

            [[nodiscard]] static bool readSelectedKeyCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = static_cast<float64>( ProjectSettingsPanel::getSelectedKeyCount() );
                return true;
            }

            [[nodiscard]] static bool readDirtyPageCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = static_cast<float64>( ProjectSettingsPanel::getDirtyPageCount() );
                return true;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    ProjectSettingsPanel::ProjectSettingsPanel()
        : EditorStateDocumentPanel( ProjectSettingsPanelInternal::kInitialSize )
        , _listPage{}
        , _grid{}
        , _tableView{}
        , _pSelected{ nullptr }
        , _statusText{}
        , _bCatalogLoaded{ SW_FALSE }
    {
    }

    ProjectSettingsPanel::~ProjectSettingsPanel() = default;

    uint32 ProjectSettingsPanel::getPageCount()
    {
        return ProjectSettingsPage::getWatchValues()._pageCount;
    }

    uint32 ProjectSettingsPanel::getSelectedKeyCount()
    {
        return ProjectSettingsPage::getWatchValues()._selectedKeyCount;
    }

    uint32 ProjectSettingsPanel::getDirtyPageCount()
    {
        return ProjectSettingsPage::getWatchValues()._dirtyPageCount;
    }

    void ProjectSettingsPanel::reloadCatalog()
    {
        _bCatalogLoaded                                                    = SW_TRUE;
        _pSelected                                                         = nullptr;
        const ProjectSettingsDocument::InteractionDelegate readInteraction = SW_DELEGATE_LAMBDA( ProjectSettingsDocument::InteractionDelegate, []()
        { return EditorWidgets::getEditInteraction(); } );
        ProjectSettingsPage::collectPages( getDocumentCommandStack(), readInteraction, _listPage ); // 사라진 페이지의 단계는 그 문서와 함께 스택에서 빠진다
        for ( const unique_ptr<Page>& pPage : _listPage )
        {
            pPage->_tableDocument.registerUndoApplied( SW_DELEGATE_METHOD( Delegate<void()>, &ProjectSettingsPanel::onUndoMoved, this ) );
            pPage->_document.registerUndoApplied( SW_DELEGATE_METHOD( Delegate<void()>, &ProjectSettingsPanel::onUndoMoved, this ) );
        }
    }

    void ProjectSettingsPanel::onUndoMoved()
    {
        _tableView.resetDraft();
        refreshDirtyState();
    }

    bool ProjectSettingsPanel::applyPropertyEdit( const PropertyInfo& prop, const Delegate<bool()>& apply )
    {
        if ( _pSelected == nullptr )
            return false;
        StringBuilder<constant::buffer::kMax256> label;
        label.appendFormat( "Edit %#", prop._name.c_str() );
        const bool bApplied = _pSelected->_document.applyEdit( label.view(), apply );
        refreshDirtyState();
        return bApplied;
    }

    void ProjectSettingsPanel::refreshDirtyState()
    {
        if ( ProjectSettingsPage::hasUnsaved( _listPage ) )
            markDocumentDirty();
        else
            clearDocumentDirty();
    }

    bool ProjectSettingsPanel::saveDocument( AssetWriter& writer )
    {
        bool bAllSaved = true;
        for ( const unique_ptr<Page>& pPage : _listPage )
        {
            if ( pPage->isUnsaved() == false )
                continue;
            bool bApplied = false;
            bAllSaved     = pPage->saveDocument( writer, bApplied ) && bAllSaved;
        }
        return bAllSaved;
    }

    void ProjectSettingsPanel::collectFilesToSave( vector<DiskPath>& outListPath ) const
    {
        for ( const unique_ptr<Page>& pPage : _listPage )
        {
            if ( pPage->isUnsaved() )
                outListPath.push_back( pPage->_absolutePath );
        }
    }

    ProjectSettingsPage* ProjectSettingsPanel::findPage( const DiskPath& absolutePath ) const
    {
        for ( const unique_ptr<Page>& pPage : _listPage )
        {
            if ( PathText::isSameDiskPath( pPage->_absolutePath.str(), absolutePath.str() ) )
                return pPage.get();
        }
        return nullptr;
    }

    expected<string> ProjectSettingsPanel::tryMakeFileText( const DiskPath& absolutePath ) const
    {
        const Page* pPage = findPage( absolutePath );
        if ( pPage == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "no settings page saves this file", absolutePath.str() } );
        return pPage->tryMakeText();
    }

    bool ProjectSettingsPanel::isEditingFile( const DiskPath& absolutePath )
    {
        if ( _bCatalogLoaded == false )
            reloadCatalog(); // 복원이 이 창을 막 열었다 — 목록은 그리기가 처음 만든다
        return findPage( absolutePath ) != nullptr;
    }

    bool ProjectSettingsPanel::applyFileText( const DiskPath& absolutePath, const string& text )
    {
        Page* pPage = findPage( absolutePath );
        if ( pPage == nullptr || pPage->restoreText( getAssetWriter(), text ) == false )
            return false;
        selectPage( *pPage );
        refreshDirtyState();
        return true;
    }

    void ProjectSettingsPanel::revertDocument()
    {
        for ( const unique_ptr<Page>& pPage : _listPage )
        {
            if ( pPage->isUnsaved() == false )
                continue;
            pPage->revert( getAssetWriter() ); // 그 문서의 되돌리기 단계만 스택에서 빠진다
        }
    }

    void ProjectSettingsPanel::drawPageList()
    {
        bool bTableHeaderDrawn = false;
        for ( size_t index = 0; index < _listPage.size(); ++index )
        {
            Page& page = *_listPage[index];
            // 표 페이지는 형식 페이지 뒤에 모인다(`collectPages`) — 경계에 구획 이름을 한 번 둔다.
            if ( page._entry.isTable() && bTableHeaderDrawn == false )
            {
                bTableHeaderDrawn = true;
                ImGui::Spacing();
                EditorThemeUtil::textMuted( "Tables" );
                EditorWidgets::drawTooltip( "Config files without a settings type: lint, test, environment and tool tables. Edited as plain JSON values" );
            }
            // 목록에는 형식 이름(`PackEngineSettings`)이 아닌 읽는 이름("Pack Engine Settings")을 보인다. 형식 이름은 표식 · 툴팁에 남는다. 표는 `Config/` 아래 경로다.
            string label = page._entry.isTable() ? page._entry._page : EditorDisplayNameUtil::makeDisplayName( page._entry._typeName );
            if ( page._entry._gameName.empty() == false ) // 게임마다 프리셋이 하나다(`Config/Game/<게임>.json`)
            {
                label += " - ";
                label += page._entry._gameName;
            }
            if ( page.isUnsaved() )
                label += " *";
            const EditorIDScope idScope( static_cast<int32>( index ) );
            {
                const EditorChromeScope disabledScope = EditorChrome::beginDisabled( page._bTypeFound == false );
                if ( EditorWidgets::drawSelectable( { label.c_str(), _pSelected == &page } ) )
                    selectPage( page );
            }
            EditorAutomationMarks::recordFormat( "projectsettings.page.%#", page._entry._page );
            EditorWidgets::drawTooltip( page._entry._relativePath.c_str() );
        }
    }

    void ProjectSettingsPanel::selectPage( Page& page )
    {
        _pSelected = &page;
        _tableView.resetDraft();
        if ( page._bOpened == false )
            page.open( getAssetWriter() );
    }

    void ProjectSettingsPanel::drawPageDetail( Page& page )
    {
        if ( page._entry.isTable() )
        {
            ProjectSettingsJSONDocument& table = page._tableDocument;
            if ( page._bOpened == false || table.isOpen() == false )
            {
                EditorThemeUtil::textError( "This table cannot be opened - see the log" );
                return;
            }
            ImGui::TextUnformatted( page._entry._relativePath.c_str() );
            ImGui::SameLine();
            if ( table.getReadOnlyReason() == ProjectSettingsReadOnlyReason::Generated )
                EditorWidgets::drawChip( "Generated - read only", SW_THEME_COLOR( "Signal", "Warning" ) );
            else if ( table.getReadOnlyReason() == ProjectSettingsReadOnlyReason::LayoutNotPreserved )
                EditorWidgets::drawChip( "Layout not kept - read only", SW_THEME_COLOR( "Signal", "Warning" ) );
            else
                EditorWidgets::drawChip( "Table", SW_THEME_COLOR( "Base", "Accent" ) );
            drawPageActions( page );
            {
                const EditorChildScope childScope = EditorWidgets::beginChild( "##ProjectSettingsTable", EditorSize::inherit() );
                if ( _tableView.draw( table, _statusText ) ) // 표 편집은 문서가 창 스택에 바로 올린다
                    refreshDirtyState();
            }
            return;
        }

        ProjectSettingsDocument& document = page._document;
        if ( page._bOpened == false || document.isOpen() == false )
        {
            EditorThemeUtil::textError( "This settings type cannot be opened - see the log" );
            return;
        }

        ImGui::TextUnformatted( page._entry._relativePath.c_str() );
        ImGui::SameLine();
        if ( document.hasFile() )
            EditorWidgets::drawChip( SW_LOCKEY( "EdWidget", "File" ), SW_THEME_COLOR( "Signal", "Success" ) );
        else
            EditorWidgets::drawChip( SW_LOCKEY( "EdWidget", "NoFileDefaults" ), SW_THEME_COLOR( "Signal", "Warning" ) );
        const uint32 keyCount = document.countNonDefaultKeys();
        ImGui::SameLine();
        fixed_string<constant::buffer::kMax64> text;
        formatstring( text.data(), text.capacity(), "%# non-default", keyCount );
        EditorWidgets::drawChip( text.c_str(), SW_THEME_COLOR( "Base", "Accent" ) );
        if ( document.isLoadFailed() )
            EditorThemeUtil::textError( "The file could not be read (see the log). Reset to Default replaces it when saved" );
        drawPageActions( page );

        _grid.drawSearchBar( "projectsettings.search" );
        const EditorChildScope   childScope = EditorWidgets::beginChild( "##ProjectSettingsProperties", EditorSize::inherit() );
        EditorPropertyGridTarget target{};
        target._pInstance = document.getInstance();
        target._pType     = document.getType();
        target._applyEdit = SW_DELEGATE_METHOD( EditorPropertyGridTarget::ApplyEditDelegate, &ProjectSettingsPanel::applyPropertyEdit, this );
        _grid.drawProperties( target, nullptr, {} );
    }

    void ProjectSettingsPanel::drawPageActions( Page& page )
    {
        const bool bTable      = page._entry.isTable();
        const bool bLoadFailed = bTable == false && page._document.isLoadFailed();
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( page.isUnsaved() == false || bLoadFailed );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Save" ), SW_LOCKEY( "EdVerb", "Save" ), "Save" ) } ) )
            {
                bool bApplied = false;
                if ( page.saveDocument( getAssetWriter(), bApplied ) )
                {
                    _statusText = bApplied ? "Saved - the running host reloaded the file" : ( bTable ? "Saved - read again by its tool or on the next start" : "Saved - applies on the next start" );
                    refreshDirtyState();
                }
                else
                {
                    _statusText = "Save failed - see the log";
                }
            }
            EditorAutomationMarks::record( "projectsettings.save" );
        }
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Undo" ), SW_LOCKEY( "EdVerb", "Revert" ), "Revert" ) ) );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( page.isUnsaved() == false && bLoadFailed == false );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Undo" ), SW_LOCKEY( "EdVerb", "Revert" ), "Revert" ) } ) )
            {
                _tableView.resetDraft();
                page.revert( getAssetWriter() ); // 이 페이지 문서의 단계만 스택에서 빠진다
                refreshDirtyState();
                _statusText = "Reverted to the file";
            }
            EditorAutomationMarks::record( "projectsettings.revert" );
        }
        // 표는 형식이 없어 기본값을 모른다 — 단추를 두지 않는다(누를 수 없는 단추가 이유 없이 흐리게 남지 않게).
        if ( bTable == false )
        {
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Refresh" ), SW_LOCKEY( "EdButton", "ResetToDefault" ), "Reset to Default" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Refresh" ), SW_LOCKEY( "EdButton", "ResetToDefault" ), "Reset to Default" ) } ) )
            {
                page.resetToDefault(); // 문서가 되돌리기 한 단계로 올린다
                refreshDirtyState();
                _statusText = "Reset to the default values - Save writes the file";
            }
            EditorAutomationMarks::record( "projectsettings.reset" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "SetsEveryValueToItsDefaultThe" ) );
        }
        if ( _statusText.empty() == false )
        {
            ImGui::SameLine();
            EditorThemeUtil::textMuted( _statusText.c_str() );
        }
    }

    void ProjectSettingsPanel::drawContent()
    {
        if ( _bCatalogLoaded == false )
            reloadCatalog();
        ProjectSettingsWatchValues& probe = ProjectSettingsPage::getWatchValues();
        probe._pageCount                  = static_cast<uint32>( _listPage.size() );
        uint32 dirtyCount{ 0 };
        for ( const unique_ptr<Page>& pPage : _listPage )
        {
            pPage->_document.flushEdit();      // 지난 프레임에 놓은 그리드 편집 구간을 닫는다
            pPage->_tableDocument.flushEdit(); // 표 글 칸도 같다 — 칸을 떠난 페이지가 그려지지 않아도 닫힌다
            dirtyCount += pPage->isUnsaved() ? 1u : 0u;
        }
        probe._dirtyPageCount   = dirtyCount;
        probe._selectedKeyCount = _pSelected != nullptr ? _pSelected->countKeys() : 0u;

        if ( _listPage.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdLabel", "NoSettingsFileWasLoadedFromConfigOr" ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "ReloadList" ) } ) )
                _bCatalogLoaded = SW_FALSE;
            return;
        }

        const float32 listWidth = EditorChrome::measureTextExtent( EditorTextExtent::ofText( 29.0f, 0.0f ) ).x;
        // 처음 열면 쓸 수 있는 첫 페이지를 연다 — 빈 오른쪽 칸에 "왼쪽에서 고르라" 는 글만 있던 첫 화면을 없앤다(언리얼 Project Settings 도 첫 항목을 연다).
        for ( const unique_ptr<Page>& pPage : _listPage )
        {
            if ( _pSelected != nullptr || pPage->_bTypeFound == false )
                continue;
            selectPage( *pPage );
        }
        {
            const EditorChildScope childScope = EditorWidgets::beginChild( "##ProjectSettingsPages", EditorSize{ EditorWidth::measured( listWidth ), EditorHeight::inherit() }, ImGuiChildFlags_Borders );
            drawPageList();
        }
        ImGui::SameLine();
        {
            const EditorChildScope childScope = EditorWidgets::beginChild( "##ProjectSettingsDetail", EditorSize::inherit() );
            if ( _pSelected != nullptr )
                drawPageDetail( *_pSelected );
            else
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdLabel", "PickASettingsFileOnTheLeft" ) );
        }
    }

    SW_EDITOR_PANEL( ProjectSettingsPanel, ProjectSettingsPanel::kPanelID, EditorPanelCategory::Tool, 2010 );
    SW_EDITOR_PANEL_OPEN_COMMAND( ProjectSettingsOpen, "editor.projectSettings", ProjectSettingsPanel );

    SW_AUTOMATION_WATCH( editorProjectSettingsPageCount, "Editor.ProjectSettingsPageCount", "Settings files the Project Settings window lists",
                         &ProjectSettingsPanelInternal::readPageCount, Simulation );
    SW_AUTOMATION_WATCH( editorProjectSettingsKeyCount, "Editor.ProjectSettingsKeyCount", "Keys of the picked settings file that differ from the defaults (in memory)",
                         &ProjectSettingsPanelInternal::readSelectedKeyCount, Simulation );
    SW_AUTOMATION_WATCH( editorProjectSettingsDirtyPageCount, "Editor.ProjectSettingsDirtyPageCount", "Settings files with edits that are not saved yet",
                         &ProjectSettingsPanelInternal::readDirtyPageCount, Simulation );
} // namespace sw::editor
