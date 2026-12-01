#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Panels/Catalog/CatalogPanelBase.h"

#include "Engine/Localization/LocalizationSubsystem.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"
#include "Engine/Serialization/Inherit/DataInheritance.h"

#include "GameFramework/Plugin/Editor/GameplayTools/Ability/Model/AbilityCatalogEditModel.h"

#include "EngineDev/Automation/AutomationWatchRegistration.h"

#include <imgui.h>

namespace sw
{
    // 에디터 확장 GameplayTools 의 글(엔진 현지화 폴더의 `editorplugins/gameplaytools/`) — 이 모듈이 올라온 동안만 조회 사슬에 든다. 배포 팩에 담지 않는다.
    SW_LOCALIZATION_PROJECT( EditorPluginGameplayToolsText, "engine/localization/editorplugins/gameplaytools/gameplaytools.locproject.xml" );
} // namespace sw

namespace sw::editor
{
    /**
     * @class AbilityCatalogPanel
     * @brief 파일 머리말 참고.
     */
    class AbilityCatalogPanel final : public CatalogPanelBase
    {
    public:
        /** @brief 패널 id 입니다. */
        static constexpr const utf8* kPanelID = "ability_catalog";

        AbilityCatalogPanel();

        const utf8* getPanelTitle() const override { return "Ability Catalog"; }

        const AbilityCatalogEditModel& getModel() const { return _model; }
        CatalogValidationState         getValidationState() const override { return _validation; }

    protected:
        /** @brief 이름이 `abilities.xml` 인 파일만 받습니다(런타임 카탈로그의 파일 이름 — 게임 폴더 밖의 사본도 받는다). */
        bool canAcceptDocumentPath( string_view assetPath ) const override;
        /** @brief 받아들인 문서 경로의 글을 읽어 모델을 엽니다. 읽지 못하면 `Malformed` 라 저장이 막힌다(앞 파일의 글을 이 파일에 쓰지 않는다). */
        ToolAssetLoadResult loadDocument( string_view path ) override;

        const CatalogDocument& getCatalogDocument() const override { return _model.getDocument(); }
        CatalogDocument&       editCatalogDocument() override { return _model.editDocument(); }
        const string&          getCatalogStatus() const override { return _status; }
        void                   setCatalogStatus( string_view status ) override { _status = string( status ); }
        const vector<string>&  getValidationWarnings() const override { return _listWarning; }
        /** @brief 런타임 로더 그대로 읽어 본다. 클래스 이름 · 참조 · 칸의 판정은 로더의 것이고 이 창이 따로 적지 않는다(이유는 로그에 남는다). */
        void validateSavedFile() override;
        /** @brief 이전 파일 되쓰기가 없어 덮기 전 글은 버린다. */
        void onCatalogSaved( string /*replacedText*/ ) override { _model.editDocument().markSaved(); }
        void onCatalogTextReplaced() override { _model.rebuild(); }
        /** @brief 경로 칸입니다. 확정하면 문서 열기(포커스)로 넘긴다. */
        void drawToolbarLead() override;
        /** @brief 종류별 항목 목록(거르개 · 문제가 있는 항목은 빨간 표시 하나)과 더하기 단추입니다. */
        void drawCatalogList() override;
        /** @brief 고른 항목의 상세입니다. 읽지 못한 파일 · 깨진 원문이면 까닭만 보인다. */
        void        drawCatalogEditor() override;
        const utf8* getNoFileHint() const override { return SW_LOCKEY( "EdAbilityCatalog", "NoFileHint" ); }

    private:
        /** @brief 고른 항목의 쓰는 것 · 쓰이는 곳 · 문제 · 복제 · 지우기입니다. */
        void drawEntryDetail( int32 entry );
        /** @brief 참조 하나의 줄입니다 — 이름, 대상 고르기(그 종류의 id 목록), 대상으로 가기. */
        void drawReferenceRow( int32 reference );
        /** @brief 어빌리티의 빈 비용 · 쿨다운 칸과 세트의 구성 더하기입니다. */
        void drawAddReferenceRows( int32 entry );
        /** @brief id 목록 콤보입니다. 골랐으면 true 이고 @p outID 에 고른 id 입니다. */
        bool drawIDCombo( const utf8* pID, AbilityEntryKind kind, string_view current, string& outID );
        /** @brief 편집 결과를 반영합니다. 성공이면 검증 결과를 지우고, 실패면 상태 줄에 이유를 적는다(미저장은 문서 스택의 판 번호다). */
        void reportEdit( bool bEdited );

    private:
        AbilityCatalogEditModel                 _model;
        fixed_string<constant::buffer::kMax256> _pathInput; ///< 경로 칸의 글이다. 확정하면 문서 열기(포커스)로 넘긴다 — 연 문서 경로는 문서 기반이 든다
        fixed_string<constant::buffer::kMax64>  _filter;
        string                                  _status;
        vector<string>                          _listWarning; ///< 검증 실패의 까닭 줄(로더는 까닭을 로그에만 남겨 안내 한 줄이다)
        vector<int32>                           _listScratchReference;
        vector<string>                          _listScratchID;
        int32                                   _selectedEntry;
        CatalogValidationState                  _validation;
    };

    namespace
    {
        struct AbilityCatalogPanelInternal
        {
            static constexpr EditorPanelSize kInitialSize = EditorPanelSize::ofText( 110.0f, 36.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
            static constexpr float32         kListLines   = 18.0f;                                    ///< 항목 목록이 보이는 줄 수
            static constexpr string_view     kFileName    = "abilities.xml";                          ///< 런타임 카탈로그의 파일 이름(`AbilityCatalog` 의 경로 규칙 `game/<게임>/data/abilities.xml` 끝)

            [[nodiscard]] static const AbilityCatalogPanel* findPanel()
            {
                const EditorPanelRegistrySubsystem* pManager = EditorPanelRegistrySubsystem::findInEditorScope();
                return pManager != nullptr ? pManager->findPanel<AbilityCatalogPanel>() : nullptr;
            }

            [[nodiscard]] static bool readEntryCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const AbilityCatalogPanel* pPanel = findPanel();
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getModel().getEntries().size() );
                return true;
            }

            [[nodiscard]] static bool readIssueCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const AbilityCatalogPanel* pPanel = findPanel();
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getModel().getIssues().size() );
                return true;
            }

            [[nodiscard]] static bool readValidation( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
            {
                const AbilityCatalogPanel* pPanel = findPanel();
                if ( pPanel == nullptr )
                    return false;
                outValue.setEnum( pPanel->getValidationState() );
                return true;
            }

            static void recordIndexedMark( const utf8* pPrefix, int32 index )
            {
                if ( EditorAutomationMarks::isEnabled() == false )
                    return;
                fixed_string<constant::buffer::kMax64> key;
                formatstring( key.data(), key.capacity(), "%#.%#", pPrefix, index );
                EditorAutomationMarks::record( key.c_str() );
            }

            static void drawErrorText( const string& text )
            {
                const EditorStyleScope textColor{
                    { ImGuiCol_Text, SW_THEME_COLOR( "Signal", "Error" ) }
                };
                ImGui::TextWrapped( "%s", text.c_str() );
            }
        };
    } // namespace

    SW_EDITOR_PANEL( AbilityCatalogPanel, AbilityCatalogPanel::kPanelID, EditorPanelCategory::Custom, 9305 );
    SW_AUTOMATION_WATCH( editorAbilityCatalogEntryCount, "Editor.AbilityCatalogEntryCount", "Entries (effects, abilities, sets, presentations) of the file open in the Ability Catalog window",
                         &AbilityCatalogPanelInternal::readEntryCount, Simulation );
    SW_AUTOMATION_WATCH( editorAbilityCatalogIssueCount, "Editor.AbilityCatalogIssueCount", "Unresolved references and repeated ids the Ability Catalog window shows",
                         &AbilityCatalogPanelInternal::readIssueCount, Simulation );
    SW_AUTOMATION_WATCH( editorAbilityCatalogValidation, "Editor.AbilityCatalogValidation", "CatalogValidationState name of the last runtime-loader check of the Ability Catalog window",
                         &AbilityCatalogPanelInternal::readValidation, Simulation );

    AbilityCatalogPanel::AbilityCatalogPanel()
        : CatalogPanelBase( CatalogPanelDesc{ AbilityCatalogPanelInternal::kInitialSize, "abilityCatalog" } )
        , _model{ getDocumentCommandStack() } // 기반이 먼저 섰다. 카탈로그 편집이 이 창의 문서 스택에 올라 Ctrl+Z · History 창이 닿는다
        , _pathInput{}
        , _filter{}
        , _status{}
        , _listWarning{}
        , _listScratchReference{}
        , _listScratchID{}
        , _selectedEntry{ constant::invalid_index::kInt32 }
        , _validation{ CatalogValidationState::None }
    {
        _model.editDocument().setInheritanceSource( &getInheritanceSource() ); // 항목 `_base` 의 부모를 이 창의 읽기 자리에서 찾는다
    }

    void AbilityCatalogPanel::drawCatalogEditor()
    {
        if ( isDocumentLoadFailed() )
        {
            // 모델은 앞 파일의 것이다 — 이 경로의 항목처럼 보이지 않게 까닭만 보인다(저장도 기반이 막았다).
            AbilityCatalogPanelInternal::drawErrorText( _status );
            return;
        }
        if ( _model.getDocument().isParsed() == false )
        {
            AbilityCatalogPanelInternal::drawErrorText( _model.getDocument().getError() );
            return;
        }
        if ( 0 <= _selectedEntry && _selectedEntry < static_cast<int32>( _model.getEntries().size() ) )
            drawEntryDetail( _selectedEntry );
        else
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdAbilityCatalog", "PickEntryHint" ) );
    }

    void AbilityCatalogPanel::drawToolbarLead()
    {
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdAbilityCatalog", "File" ), SW_LOCKEY( "EdAbilityCatalog", "FileTip" ) );
        if ( EditorWidgets::drawAssetPathField( "##AbilityCatalogPath", _pathInput, "game/<game>/data/abilities.xml", ".xml", "abilityCatalog.path" )._bDeactivatedAfterEdit )
            requestOpenDocument( _pathInput.c_str() ); // 콘텐츠 브라우저와 같은 길 — 다음 그리기의 `updateFocusedDocument` 가 미저장을 묻고 연다
    }

    bool AbilityCatalogPanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        const string_view fileName = PathText::getFileNamePart( assetPath );
        return fileName == AbilityCatalogPanelInternal::kFileName;
    }

    ToolAssetLoadResult AbilityCatalogPanel::loadDocument( string_view path )
    {
        if ( path.empty() )
            return ToolAssetLoadResult::Missing; // 아직 연 파일이 없다 — 모델도 비어 있어 저장할 것이 없다
        // 읽지 못하면 저장을 막는다(`Malformed`). 경로 칸 · 열린 카탈로그 · 고름은 앞 문서 그대로다.
        const ToolAssetLoadResult result = _model.loadDocument( path );
        _status                          = _model.getStatus();
        if ( result == ToolAssetLoadResult::Malformed )
            return result;
        _pathInput     = string{ path }.c_str();
        _selectedEntry = _model.getEntries().empty() ? -1 : 0;
        _validation    = CatalogValidationState::None;
        _listWarning.clear();
        SW_LOG_INFO_ID( "AbilityCatalogPanel.Opened", "Ability catalog opened %#", path );
        // 잘 짜이지 않은 글도 열린 문서다 — 원문 오류를 보이고 저장은 `saveDocument` 가 막는다(미저장 표시는 읽은 뒤 기반이 지운다).
        return ToolAssetLoadResult::Loaded;
    }

    void AbilityCatalogPanel::validateSavedFile()
    {
        _listWarning.clear();
        _validation = _model.validateWithRuntimeLoader( getLoadedAssetPath() ) ? CatalogValidationState::Passed : CatalogValidationState::Failed;
        if ( _validation == CatalogValidationState::Failed )
            _listWarning.push_back( SW_LOCKEY( "EdAbilityCatalog", "ValidationFailed" ) );
    }

    void AbilityCatalogPanel::reportEdit( bool bEdited )
    {
        if ( bEdited )
        {
            _validation = CatalogValidationState::None;
            _listWarning.clear();
            _status.clear();
        }
        else if ( _model.getDocument().getError().empty() == false )
        {
            _status = _model.getDocument().getError();
        }
    }

    void AbilityCatalogPanel::drawCatalogList()
    {
        if ( hasFile() == false || isDocumentLoadFailed() || _model.getDocument().isParsed() == false )
            return; // 항목이 없다 — 까닭은 오른쪽 편집이 보인다
        using Internal                           = AbilityCatalogPanelInternal;
        const vector<AbilityCatalogEntry>& list  = _model.getEntries();
        uint32                             shown = 0;
        for ( const AbilityCatalogEntry& entry : list )
        {
            shown += _filter.empty() || StringUtil::contains( entry._id, _filter.c_str(), TextCase::IgnoreCase ) ? 1u : 0u;
        }
        EditorWidgets::drawFilterBar( "##AbilityCatalogFilter", _filter, SW_LOCKEY( "EdAbilityCatalog", "FilterHint" ), shown, static_cast<uint32>( list.size() ), nullptr, "abilityCatalog.filter" );
        if ( const EditorChildScope childScope = EditorWidgets::beginChild( "##AbilityCatalogEntries", EditorSize{ EditorWidth::inherit(), EditorHeight::lines( Internal::kListLines ) }, ImGuiChildFlags_Borders ) )
        {
            for ( uint32 kindIndex = 0; kindIndex < static_cast<uint32>( AbilityEntryKind::Count ); ++kindIndex )
            {
                const AbilityEntryKind kind = static_cast<AbilityEntryKind>( kindIndex );
                ImGui::SeparatorText( LocalizedText::findEnum( kind ) );
                for ( int32 entryIndex = 0; entryIndex < static_cast<int32>( list.size() ); ++entryIndex )
                {
                    const AbilityCatalogEntry& entry = list[static_cast<size_t>( entryIndex )];
                    if ( entry._kind != kind || ( _filter.empty() == false && StringUtil::contains( entry._id, _filter.c_str(), TextCase::IgnoreCase ) == false ) )
                        continue;
                    bool bIssue = false;
                    for ( const AbilityCatalogIssue& issue : _model.getIssues() )
                    {
                        bIssue = bIssue || issue._entry == entryIndex;
                    }
                    const EditorIDScope idScope( entryIndex );
                    // 문제가 있는 항목은 빨간 글 하나다(까닭은 오른쪽 상세의 문장).
                    {
                        EditorStyleScope textColor;
                        if ( bIssue )
                            textColor.push( EditorStyleColor{ ImGuiCol_Text, SW_THEME_COLOR( "Signal", "Error" ) } );
                        if ( EditorWidgets::drawSelectable( { entry._id.empty() ? "(no id)" : entry._id.c_str(), _selectedEntry == entryIndex } ) )
                            _selectedEntry = entryIndex;
                    }
                    Internal::recordIndexedMark( "abilityCatalog.entry", entryIndex );
                }
            }
        }
        // 더하기는 종류마다 — 새 id 는 겹치지 않는다(`new`, `new_2`).
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdAbilityCatalog", "AddEffect" ) } ) )
        {
            const expected<int32> added = _model.addEntry( AbilityEntryKind::Effect );
            reportEdit( added.has_value() );
            if ( added.has_value() )
                _selectedEntry = *added;
        }
        EditorAutomationMarks::record( "abilityCatalog.addEffect" );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdAbilityCatalog", "AddAbility" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdAbilityCatalog", "AddAbility" ) } ) )
        {
            const expected<int32> added = _model.addEntry( AbilityEntryKind::Ability );
            reportEdit( added.has_value() );
            if ( added.has_value() )
                _selectedEntry = *added;
        }
        EditorAutomationMarks::record( "abilityCatalog.addAbility" );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdAbilityCatalog", "AddAbilitySet" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdAbilityCatalog", "AddAbilitySet" ) } ) )
        {
            const expected<int32> added = _model.addEntry( AbilityEntryKind::AbilitySet );
            reportEdit( added.has_value() );
            if ( added.has_value() )
                _selectedEntry = *added;
        }
    }

    bool AbilityCatalogPanel::drawIDCombo( const utf8* pID, AbilityEntryKind kind, string_view current, string& outID )
    {
        bool bPicked = false;
        _model.collectIDs( kind, _listScratchID );
        const string                            preview( current.empty() ? string_view( SW_LOCKEY( "EdAbilityCatalog", "NoneChoice" ) ) : current );
        fixed_string<constant::buffer::kMax128> comboID;
        formatstring( comboID.data(), comboID.capacity(), "##%#", pID ); // 이름표는 줄 앞(`drawPropertyRowLabel`)이 이미 그렸다
        EditorChrome::setNextItemWidthColumns( 24.0f );
        if ( const EditorMenuScope combo = EditorWidgets::beginCombo( comboID.c_str(), preview.c_str() ) )
        {
            for ( size_t index = 0; index < _listScratchID.size(); ++index )
            {
                const string& id = _listScratchID[index];
                if ( EditorWidgets::drawSelectable( { id.c_str(), string_view( id ) == current } ) )
                {
                    outID   = id;
                    bPicked = true;
                }
                if ( index == 0 )
                    EditorAutomationMarks::recordFormat( "%#.first", pID );
            }
        }
        return bPicked;
    }

    void AbilityCatalogPanel::drawReferenceRow( int32 reference )
    {
        const AbilityCatalogReference& ref = _model.getReferences()[static_cast<size_t>( reference )];
        const EditorIDScope            idScope( reference );
        EditorWidgets::drawPropertyRowLabel( ref._label.c_str(), ref._bInherited == SW_TRUE ? SW_LOCKEY( "EdAbilityCatalog", "InheritedTip" ) : nullptr );
        string                                   picked;
        const bool                               bUnresolved = ref._target.has_value() == false && ref._bRequired == SW_TRUE;
        StringBuilder<constant::buffer::kMax256> comboIDBuilder;
        comboIDBuilder.appendFormat( "abilityCatalog.ref.%#", reference );
        const string comboID{ comboIDBuilder.view() };
        bool         bPicked = false;
        {
            EditorStyleScope textColor;
            if ( bUnresolved )
                textColor.push( EditorStyleColor{ ImGuiCol_Text, SW_THEME_COLOR( "Signal", "Error" ) } );
            bPicked = drawIDCombo( comboID.c_str(), ref._targetKind, ref._targetID, picked );
        }
        EditorAutomationMarks::record( comboID.c_str() );
        if ( bPicked )
            reportEdit( _model.setReference( reference, picked ) );
        // 가리키는 항목으로 간다(Reference Viewer 처럼 따라간다).
        const optional<int32> target = ref._target;
        if ( target.has_value() )
        {
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdAbilityCatalog", "Go" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdAbilityCatalog", "Go" ) } ) )
                _selectedEntry = *target;
        }
    }

    void AbilityCatalogPanel::drawAddReferenceRows( int32 entry )
    {
        const AbilityCatalogEntry& item = _model.getEntries()[static_cast<size_t>( entry )];
        string                     picked;
        if ( item._kind == AbilityEntryKind::Ability )
        {
            // 비용 · 쿨다운이 없으면 고를 칸을 보인다(있으면 위 참조 줄이 고친다).
            _model.collectReferencesFrom( entry, _listScratchReference );
            bool bHasCost     = false;
            bool bHasCooldown = false;
            for ( const int32 reference : _listScratchReference )
            {
                bHasCost     = bHasCost || _model.getReferences()[static_cast<size_t>( reference )]._attribute == "cost";
                bHasCooldown = bHasCooldown || _model.getReferences()[static_cast<size_t>( reference )]._attribute == "cooldown";
            }
            if ( bHasCost == false )
            {
                EditorWidgets::drawPropertyRowLabel( "cost" );
                if ( drawIDCombo( "abilityCatalog.addCost", AbilityEntryKind::Effect, {}, picked ) )
                    reportEdit( _model.setAbilityEffectSlot( entry, "cost", picked ) );
            }
            if ( bHasCooldown == false )
            {
                EditorWidgets::drawPropertyRowLabel( "cooldown" );
                if ( drawIDCombo( "abilityCatalog.addCooldown", AbilityEntryKind::Effect, {}, picked ) )
                    reportEdit( _model.setAbilityEffectSlot( entry, "cooldown", picked ) );
            }
        }
        if ( item._kind == AbilityEntryKind::AbilitySet )
        {
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdAbilityCatalog", "AddAbilityToSet" ) );
            if ( drawIDCombo( "abilityCatalog.addSetAbility", AbilityEntryKind::Ability, {}, picked ) )
                reportEdit( _model.addSetMember( entry, AbilityEntryKind::Ability, picked ) );
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdAbilityCatalog", "AddEffectToSet" ) );
            if ( drawIDCombo( "abilityCatalog.addSetEffect", AbilityEntryKind::Effect, {}, picked ) )
                reportEdit( _model.addSetMember( entry, AbilityEntryKind::Effect, picked ) );
        }
    }

    void AbilityCatalogPanel::drawEntryDetail( int32 entry )
    {
        using Internal                 = AbilityCatalogPanelInternal;
        const AbilityCatalogEntry item = _model.getEntries()[static_cast<size_t>( entry )]; // 편집이 목록을 바꾸므로 사본으로 그린다
        ImGui::TextUnformatted( item._id.c_str() );
        ImGui::SameLine();
        ImGui::TextDisabled( "%s", AbilityCatalogEditModel::getElementName( item._kind ) );
        for ( const AbilityCatalogIssue& issue : _model.getIssues() )
        {
            if ( issue._entry == entry )
                Internal::drawErrorText( issue._message );
        }

        ImGui::SeparatorText( SW_LOCKEY( "EdAbilityCatalog", "Uses" ) );
        _model.collectReferencesFrom( entry, _listScratchReference );
        const vector<int32> listFrom = _listScratchReference;
        if ( listFrom.empty() )
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdAbilityCatalog", "UsesNothing" ) );
        for ( const int32 reference : listFrom )
        {
            if ( reference < static_cast<int32>( _model.getReferences().size() ) )
                drawReferenceRow( reference );
        }
        drawAddReferenceRows( entry );

        ImGui::SeparatorText( SW_LOCKEY( "EdAbilityCatalog", "UsedBy" ) );
        _model.collectReferencesTo( entry, _listScratchReference );
        if ( _listScratchReference.empty() )
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdAbilityCatalog", "UsedByNothing" ) );
        for ( const int32 reference : _listScratchReference )
        {
            const AbilityCatalogReference&           ref  = _model.getReferences()[static_cast<size_t>( reference )];
            const AbilityCatalogEntry&               user = _model.getEntries()[static_cast<size_t>( ref._from )];
            const EditorIDScope                      idScope( 10000 + reference );
            StringBuilder<constant::buffer::kMax256> labelBuilder;
            labelBuilder.appendFormat( "%#  (%#)", user._id, ref._label );
            const string label{ labelBuilder.view() };
            if ( EditorWidgets::drawSelectable( { label.c_str() } ) )
                _selectedEntry = ref._from;
            Internal::recordIndexedMark( "abilityCatalog.usedBy", reference );
        }

        ImGui::Separator();
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdAbilityCatalog", "Duplicate" ) } ) )
        {
            const optional<int32> copy = _model.duplicateEntry( entry );
            reportEdit( copy.has_value() );
            _selectedEntry = copy.value_or( entry );
        }
        EditorAutomationMarks::record( "abilityCatalog.duplicate" );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdAbilityCatalog", "Remove" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdAbilityCatalog", "Remove" ), "Remove##abilityEntry" ) } ) )
        {
            const bool bRemoved = _model.removeEntry( entry );
            reportEdit( bRemoved );
            if ( bRemoved )
                _selectedEntry = constant::invalid_index::kInt32;
        }
        EditorAutomationMarks::record( "abilityCatalog.remove" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdAbilityCatalog", "RemoveTip" ) );
    }
} // namespace sw::editor
