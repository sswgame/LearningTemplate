/**
 * @file MeshModifiersPanel.cpp
 * @brief Mesh Modifiers 패널을 구현합니다. 매개변수 입력칸은 선언 종류(Float · Int · Bool · Axis · Vector3 · Curve · Reference · AssetPath · NumberList · CurveList · ReferenceList)로 고릅니다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/MeshModifiersPanel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Viewport/Model/EditorToolModeRegistration.h"
#include "Editor/Viewport/Model/Gizmo/EditorGizmoViewModel.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Data/Curve/FloatCurve.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/MeshModifierEditorSubsystem.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/MeshModifierHandle.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Modifier/GroupModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Modifier/LatticeModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierParamUtil.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include <imgui.h>

namespace sw
{
    // 에디터 확장 MeshModifiers 의 글(에디터 현지화 폴더의 `plugins/mesh_modifiers/`) — 이 모듈이 올라온 동안만 조회 사슬에 든다. 배포 팩에 담지 않는다.
    SW_STATIC_REGISTRATION( LocalizationModuleProject, EditorPluginMeshModifiersText, "editor/localization/plugins/mesh_modifiers/mesh_modifiers.locproject.xml" );
} // namespace sw

namespace sw::editor
{
    namespace
    {
        struct MeshModifiersPanelInternal
        {
            static constexpr float32          kEnterRowButtonWidth = 115.0f; ///< 스택 줄 오른쪽 단추들의 폭(논리 px) — 하위 스택으로 들어가는 단추가 있으면 더 넓다
            static constexpr float32          kRowButtonWidth      = 90.0f;
            static constexpr float32          kRangeDragSpeedRatio = 0.001f;  ///< 끌기 속도는 매개변수 범위의 이 비이고
            static constexpr float32          kMinDragSpeed        = 0.0001f; ///< 이보다 느려지지 않는다
            static constexpr float32          kPointDragSpeed      = 0.005f;
            static constexpr float32          kCurvePopupColumns   = 75.0f; ///< 글자 칸 · 줄 수
            static constexpr float32          kCurvePopupLines     = 17.0f;
            static constexpr float32          kAxisComboColumns    = 8.0f;
            static constexpr float32          kWideColumnWeight    = 3.0f;                                     ///< 벡터 열은 수 열의 세 배 폭
            static constexpr EditorTextExtent kInitialSize         = EditorTextExtent::ofText( 75.0f, 47.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)

            /** @brief 축 번호(0 · 1 · 2, 수정자 칸이 번호로 저장한다)를 `CoordinateAxis` 콤보로 고릅니다. 골랐으면 true 이고 @p inoutAxisIndex 가 바뀝니다. */
            static bool drawAxisCombo( EditorWidgets::WidgetID id, uint32& inoutAxisIndex )
            {
                CoordinateAxis axis = static_cast<CoordinateAxis>( MathUtil::min( inoutAxisIndex, 2u ) );
                if ( EditorWidgets::comboEnum( id, axis ) == false )
                    return false;
                inoutAxisIndex = static_cast<uint32>( axis );
                return true;
            }

            static bool drawTextInput( const utf8* pLabel, string& inoutValue )
            {
                EditorWidgets::drawPropertyRowLabel( pLabel ); // 이름표는 칸 앞에(칸에 주면 오른쪽에 붙는다)
                const ScopedEditorID idScope( pLabel );
                return EditorWidgets::inputText( SW_WIDGET_ID( "##text" ), inoutValue );
            }

            /** @brief 일반 숫자 표의 열 머리(원소 번호)입니다. 넘치는 열은 이름을 비웁니다. */
            static const utf8* getGenericColumnName( uint32 column )
            {
                static constexpr const utf8* kArrName[] = { "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13", "14", "15" };
                return column < static_cast<uint32>( sizeof( kArrName ) / sizeof( kArrName[0] ) ) ? kArrName[column] : "";
            }

            /** @brief 고칠 수 있는 목록을 돌려줍니다. 아직 안 고쳤으면(@p bChanged 가 false) 읽는 목록 @p listShown 을 @p inoutListEdited 에 복사해 두고, 그 뒤로는 그 사본입니다. */
            static vector<float32>& takeEditable( const vector<float32>& listShown, vector<float32>& inoutListEdited, bool bChanged )
            {
                if ( bChanged == false )
                    inoutListEdited = listShown;
                return inoutListEdited;
            }

            /** @brief 단위가 있으면 "%.3f deg" 처럼 값 서식 뒤에 붙입니다. 단위 글의 '%' 는 쓰지 않습니다(영문 단위 이름만). 그리기마다 매개변수마다 부르므로 힙 글을 만들지 않는다. */
            static fixed_string<constant::buffer::kMax64> makeFormat( const utf8* pBaseFormat, const utf8* pUnit )
            {
                fixed_string<constant::buffer::kMax64> format;
                if ( pUnit != nullptr && pUnit[0] != '\0' )
                    formatstring( format, "%# %#", pBaseFormat, pUnit );
                else
                    formatstring( format, "%#", pBaseFormat );
                return format;
            }

            /** @brief 곡선 목록 항목의 이름표(`#<id>`)입니다. 목록과 그것을 고르는 콤보가 같은 이름을 보인다 — 자리 번호가 아니라 항목을 옮겨도 그대로다. */
            static fixed_string<constant::buffer::kMax16> makeCurveItemLabel( uint32 id )
            {
                fixed_string<constant::buffer::kMax16> label;
                formatstring( label, "#%#", id );
                return label;
            }

            /** @brief @p modifier 의 곡선 목록 항목 하나를 id 로 고르는 콤보입니다. 맨 앞은 0(@p pNoneName)입니다. 골랐으면 true 이고 @p inoutValue 가 그 id 입니다. */
            static bool drawCurveIDCombo( const MeshModifier& modifier, const utf8* pNoneName, float32& inoutValue )
            {
                const vector<MeshModifierParamDef>& listDef = modifier.getParamDefs();
                const MeshModifierParamDef*         pDef    = VectorUtil::findIf( listDef, []( const MeshModifierParamDef& def )
                { return def._type == MeshModifierParamType::CurveList; } );
                SW_ASSERT( pDef != nullptr ); // CurveID 열은 곡선 목록이 있는 모디파이어만 둔다
                const vector<MeshModifierCurveItem>&   listItem = modifier.getParamValue( static_cast<uint32>( pDef - listDef.data() ) )._listCurve;
                const uint32                           current  = static_cast<uint32>( MathUtil::roundToInt<int32>( inoutValue ) );
                fixed_string<constant::buffer::kMax16> label;
                const auto                             getName = [&]( uint32 index )
                {
                    if ( index == 0 )
                        return pNoneName;
                    label = makeCurveItemLabel( listItem[index - 1]._id );
                    return label.c_str();
                };
                const MeshModifierCurveItem* pCurrent = VectorUtil::findIf( listItem, [current]( const MeshModifierCurveItem& item )
                { return item._id == current; } );
                uint32                       choice   = pCurrent != nullptr ? static_cast<uint32>( pCurrent - listItem.data() ) + 1 : 0u;
                const bool                   bChanged = EditorWidgets::comboIndex( "##Value", getName( choice ), static_cast<uint32>( listItem.size() ) + 1, getName, choice );
                if ( bChanged )
                    inoutValue = choice != 0 ? static_cast<float32>( listItem[choice - 1]._id ) : 0.0f;
                return bChanged;
            }

            /** @brief 자동화가 켜졌을 때만 `<접두>.<꼬리>` 키를 만들어 직전 위젯을 기록합니다(키 글 만드는 비용을 평소에는 내지 않는다). */
            static void recordMark( const utf8* pPrefix, string_view tail )
            {
                EditorAutomationTags::recordFormat( "%#.%#", pPrefix, tail );
            }

            static void recordMark( const utf8* pPrefix, size_t index )
            {
                EditorAutomationTags::recordFormat( "%#.%#", pPrefix, static_cast<uint32>( index ) );
            }

            /** @brief 목록 항목 한 줄의 위 · 아래 · 복제 · 삭제 단추입니다. 눌린 것은 @p inoutAction 에 담고 목록은 그린 뒤에 고친다(그리는 도중에 바꾸면 항목 번호가 어긋난다). */
            static void drawItemButtons( size_t item, MeshModifierListAction& inoutAction )
            {
                if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, "^" } ) )
                    inoutAction = MeshModifierListAction{ MeshModifierListActionType::MoveUp, item };
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdMeshModifiers", "MoveRowUp" ) );
                if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, "v" } ) )
                    inoutAction = MeshModifierListAction{ MeshModifierListActionType::MoveDown, item };
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdMeshModifiers", "MoveRowDown" ) );
                if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, "+" } ) )
                    inoutAction = MeshModifierListAction{ MeshModifierListActionType::Duplicate, item };
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdMeshModifiers", "DuplicateRow" ) );
                if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, "x" } ) )
                    inoutAction = MeshModifierListAction{ MeshModifierListActionType::Remove, item };
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdMeshModifiers", "RemoveRow" ) );
            }

            /**
             * @brief 씬 오브젝트 고르기 콤보와 "선택 사용" 단추를 그립니다(참조 하나 · 참조 목록 항목이 함께 쓴다).
             * @return 이름을 새로 골랐으면 true 이고 @p outPicked 에 이름이 들어 있다(빈 글 = 비우기). 같은 이름을 다시 골라도 true 일 수 있다.
             */
            static bool drawReferencePicker( const MeshModifierEditorSubsystem& session, const MeshModifierParamDef& def, const utf8* pLabel, const string& current, string& outPicked, const utf8* pMarkKey )
            {
                bool        bPicked  = false;
                const utf8* pPreview = current.empty() ? SW_LOCKEY( "EdMeshModifiers", "ReferenceNone" ) : current.c_str();
                if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( pLabel, pPreview ) )
                {
                    if ( EditorWidgets::drawSelectable( { SW_LOCKEY( "EdMeshModifiers", "ReferenceNone" ), current.empty() } ) )
                    {
                        outPicked = string();
                        bPicked   = true;
                    }
                    vector<string> listName;
                    bool           bAnyMatch = false;
                    session.collectReferenceCandidates( def._pRequiredComponentHint, listName, bAnyMatch ); // 걸러 볼 컴포넌트가 있으면 그것을 가진 오브젝트만, 하나도 없으면 알리고 전체를 보인다
                    if ( bAnyMatch == false && def._pRequiredComponentHint != nullptr )
                        ImGui::TextDisabled( "%s %s", SW_LOCKEY( "EdMeshModifiers", "ReferenceNoMatch" ), def._pRequiredComponentHint );
                    for ( size_t nameIndex = 0; nameIndex < listName.size(); ++nameIndex )
                    {
                        const string&        name = listName[nameIndex];
                        const ScopedEditorID idScope( static_cast<int32>( nameIndex ) );
                        if ( EditorWidgets::drawSelectable( { name.c_str(), string_view( current ) == string_view( name ) } ) )
                        {
                            outPicked = name;
                            bPicked   = true;
                        }
                    }
                }
                EditorWidgets::drawTooltip( def._pTooltip != nullptr ? def._pTooltip : def._pHint );

                const bool bUseSelection = EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdMeshModifiers", "UseSelectionForParam" ) } );
                recordMark( pMarkKey, "useSelection" );
                // 모델링 도구는 레벨의 오브젝트를 고친다(언리얼 Modeling Mode 는 레벨 선택) — 메인 씬의 선택이다.
                if ( bUseSelection && session.tryPickSelectedReference( def._pRequiredComponentHint, outPicked ) )
                    bPicked = true;
                if ( def._pRequiredComponentHint != nullptr )
                {
                    ImGui::SameLine();
                    ImGui::TextDisabled( "(%s)", def._pRequiredComponentHint );
                }
                return bPicked;
            }
        };
    } // namespace

    MeshModifiersPanel::MeshModifiersPanel()
        : EditorStateDocumentPanel( MeshModifiersPanelInternal::kInitialSize )
        , _model{}
        , _curveState{}
    {
    }

    void MeshModifiersPanel::drawContent()
    {
        MeshModifierEditorSubsystem* pSession = EditorSubsystem::findInEditorScope<MeshModifierEditorSubsystem>();
        if ( pSession == nullptr )
            return; // 이 확장의 서브시스템이 아직 걸리지 않았다(프레임 앞 sync 전)
        MeshModifierEditorSubsystem& session = *pSession;
        session.bindWidgetInteraction( SW_DELEGATE_FUNCTION( Delegate<EditInteraction()>, &EditorWidgets::getEditInteraction ) );
        session.flushEdit(); // 지난 프레임에 놓은 입력칸의 끄는 구간을 닫는다
        drawTargetRow( session );
        if ( session.hasTarget() == false )
        {
            drawEmptyState( SW_LOCKEY( "EdMeshModifiers", "HintPickTarget" ) );
            return;
        }
        if ( session.findTarget() == nullptr )
        {
            drawEmptyState( SW_LOCKEY( "EdMeshModifiers", "HintTargetGone" ) );
            return;
        }
        ImGui::Separator();
        drawStackList( session );
        ImGui::Separator();
        drawSelectedModifier( session );
        ImGui::Separator();
        drawFooter( session );
        session.advancePreviewTime( ImGui::GetIO().DeltaTime );
        if ( ImGui::IsWindowAppearing() && session.needsPreviewRefresh() )
            drawPreparingContent(); // 창을 연 프레임에는 목록만 그리고 스택 적용(정점 전부)은 다음 프레임이 한다
        else
            session.refreshPreview();
    }

    bool MeshModifiersPanel::saveDocument( AssetWriter& writer )
    {
        MeshModifierEditorSubsystem* pSession = EditorSubsystem::findInEditorScope<MeshModifierEditorSubsystem>();
        return pSession != nullptr && pSession->saveSidecar( writer ); // 실패는 saveSidecar 가 알린다
    }

    EditorDocument& MeshModifiersPanel::getEditorDocument() const
    {
        MeshModifierEditorSubsystem* pSession = EditorSubsystem::findInEditorScope<MeshModifierEditorSubsystem>();
        return pSession != nullptr ? pSession->getDocument() : EditorStateDocumentPanel::getEditorDocument();
    }

    void MeshModifiersPanel::collectFilesToSave( vector<DiskPath>& outListPath ) const
    {
        const MeshModifierEditorSubsystem* pSession = EditorSubsystem::findInEditorScope<MeshModifierEditorSubsystem>();
        const optional<DiskPath>           sidecar  = pSession != nullptr ? pSession->findSidecarPath() : nullopt;
        if ( sidecar.has_value() )
            outListPath.push_back( *sidecar );
    }

    expected<string> MeshModifiersPanel::makeFileText( const DiskPath& /*absolutePath*/ ) const
    {
        const MeshModifierEditorSubsystem* pSession = EditorSubsystem::findInEditorScope<MeshModifierEditorSubsystem>(); // 저장할 파일은 고른 메시의 사이드카 하나다
        if ( pSession == nullptr )
            return unexpected( Error{ Error::Type::NotFound, "no mesh modifier session" } );
        return pSession->tryMakeSidecarText();
    }

    bool MeshModifiersPanel::prepareFileRestore( const DiskPath& absolutePath )
    {
        const MeshModifierEditorSubsystem* pSession = EditorSubsystem::findInEditorScope<MeshModifierEditorSubsystem>();
        const optional<DiskPath>           sidecar  = pSession != nullptr ? pSession->findSidecarPath() : nullopt;
        return sidecar.has_value() && sidecar->isSamePath( absolutePath );
    }

    bool MeshModifiersPanel::applyFileText( const DiskPath& /*absolutePath*/, const string& text )
    {
        MeshModifierEditorSubsystem* pSession = EditorSubsystem::findInEditorScope<MeshModifierEditorSubsystem>();
        return pSession != nullptr && pSession->restoreSidecarText( text );
    }

    bool MeshModifiersPanel::canSaveDocument() const
    {
        const MeshModifierEditorSubsystem* pSession = EditorSubsystem::findInEditorScope<MeshModifierEditorSubsystem>();
        return pSession != nullptr && pSession->isStackUnsaved();
    }

    void MeshModifiersPanel::revertDocument()
    {
        MeshModifierEditorSubsystem* pSession = EditorSubsystem::findInEditorScope<MeshModifierEditorSubsystem>();
        if ( pSession != nullptr )
            pSession->revertStackToSaved();
    }

    void MeshModifiersPanel::drawTargetRow( MeshModifierEditorSubsystem& session )
    {
        // 저장하지 않은 스택이 있으면 대상을 바꾸지 않는다 — 바꾸면 세션이 스택을 비워 편집이 조용히 사라진다.
        const bool bUnsaved      = session.isStackUnsaved();
        bool       bUseSelection = false;
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bUnsaved );
            bUseSelection                          = EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdMeshModifiers", "UseSelection" ) } );
        }
        if ( bUnsaved )
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdPluginTip", "SaveStackBeforePickingMesh" ) );
        EditorAutomationTags::record( "meshmodifiers.useSelection" );
        if ( bUseSelection )
        {
            const expected<void> picked = session.setTargetFromSelection(); // 메인 씬의 선택(위 `UseSelectionForParam` 과 같다)
            if ( picked.has_value() == false )
                SW_LOG_WARNING_ID( "MeshModifiersPanel.MeshModifiersNeedObject", "Mesh modifiers could not take the selection: %#", picked.error() );
            // 대상을 고르면 그 손잡이를 쓰는 모드로, 고르지 못해 대상이 비면 선택 모드로 간다.
            EditorToolModeRegistration::activate( session.hasTarget() ? MeshModifierHandleCommand::kModeID : EditorGizmoViewModel::kModeID );
        }
        ImGui::SameLine();
        if ( session.hasTarget() )
            ImGui::TextUnformatted( session.getMeshPath().c_str() );
        else
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdMeshModifiers", "NoTarget" ) );
    }

    void MeshModifiersPanel::drawStackList( MeshModifierEditorSubsystem& session )
    {
        MeshModifierStack&    stack = session.getStack();
        const optional<int32> added = drawAddMenu( session, stack, "meshmodifiers" );
        if ( added.has_value() )
            session.setSelectedIndex( *added );
        session.setSelectedIndex( drawStackRows( session, stack, session.getSelectedIndex(), "meshmodifiers.row", nullptr ) );
    }

    int32 MeshModifiersPanel::drawStackRows( MeshModifierEditorSubsystem& session, MeshModifierStack& stack, int32 selectedIndex, const utf8* pMarkPrefix, int32* pOutEnterIndex )
    {
        int32 selected    = selectedIndex;
        int32 removeIndex = constant::InvalidIndex::kInt32;
        int32 upIndex     = constant::InvalidIndex::kInt32;
        int32 downIndex   = constant::InvalidIndex::kInt32;
        // 묶음(Deformable) 줄은 ">" 단추로 그 하위 스택에 들어간다 - 단추 칸만큼 이름 칸을 줄인다
        const float32 buttonWidth = pOutEnterIndex != nullptr ? MeshModifiersPanelInternal::kEnterRowButtonWidth : MeshModifiersPanelInternal::kRowButtonWidth;
        for ( int32 index = 0; index < stack.getModifierCount(); ++index )
        {
            MeshModifier*        pModifier = stack.findModifier( index );
            const ScopedEditorID idScope( index );
            bool                 bEnabled = pModifier->isEnabled();
            if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, "##Enabled", &bEnabled } ) )
            {
                session.applyEdit( [&]
                { pModifier->setEnabled( bEnabled ); } );
            }
            ImGui::SameLine();
            if ( EditorWidgets::drawSelectable( { pModifier->getName().c_str(), selected == index, EditorSelectableFlags::None, EditorWidth::measured( ImGui::GetContentRegionAvail().x - buttonWidth ) } ) )
                selected = index;
            MeshModifiersPanelInternal::recordMark( pMarkPrefix, static_cast<size_t>( index ) );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, "^" } ) )
                upIndex = index;
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, "v" } ) )
                downIndex = index;
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, "x" } ) )
                removeIndex = index;
            if ( pOutEnterIndex != nullptr && pModifier->asGroup() != nullptr )
            {
                if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, ">" } ) )
                    *pOutEnterIndex = index;
                MeshModifiersPanelInternal::recordMark( "meshmodifiers.enter", static_cast<size_t>( index ) );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdMeshModifiers", "EnterNestedStack" ) );
            }
        }

        // 목록을 다 그린 뒤 바꾼다(그리는 도중에 지우면 포인터가 무효가 된다)
        if ( upIndex >= 0 )
        {
            session.applyEdit( [&]
            {
                if ( stack.moveUp( upIndex ) )
                    selected = upIndex - 1;
            } );
        }
        if ( downIndex >= 0 )
        {
            session.applyEdit( [&]
            {
                if ( stack.moveDown( downIndex ) )
                    selected = downIndex + 1;
            } );
        }
        if ( removeIndex >= 0 )
        {
            session.applyEdit( [&]
            {
                (void)stack.removeModifier( removeIndex ); // 방금 그린 번호라 범위 안이다
                if ( removeIndex < selected )
                    --selected; // 위 줄을 지우면 고른 모디파이어가 한 칸 당겨진다. 번호만 두면 그 아래 것을 고른 채가 된다
                selected = MathUtil::min( selected, stack.getModifierCount() - 1 );
            } );
        }
        return selected;
    }

    void MeshModifiersPanel::drawNestedStack( MeshModifierEditorSubsystem& session, GroupModifier& root )
    {
        ImGui::SeparatorText( SW_LOCKEY( "EdMeshModifiers", "NestedStack" ) );
        // 보여 줄 스택은 모델이 정한다(다른 묶음 · 무효 경로면 처음으로). 들어가기 · 나오기는 이 스택을 다 그린 뒤 적용한다.
        MeshModifierStack& shown = _model.resolveNestedStack( root );

        {
            const ScopedEditorID idScope( "##NestedStack" );
            const ScopedEditorID idScope2( static_cast<int32>( _model.getNestedDepth() ) );
            if ( _model.canLeaveNested() )
            {
                const bool bUp = EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdMeshModifiers", "NestedUp" ) } );
                EditorAutomationTags::record( "meshmodifiers.nested.up" );
                if ( bUp )
                    _model.requestLeaveNested();
                ImGui::SameLine();
            }
            ImGui::TextDisabled( "%s %u", SW_LOCKEY( "EdMeshModifiers", "NestedDepth" ), _model.getNestedDepth() );
            const optional<int32> added = drawAddMenu( session, shown, "meshmodifiers.nested" );
            if ( added.has_value() )
                _model.setNestedSelectedIndex( *added );
            int32 enterIndex = constant::InvalidIndex::kInt32;
            _model.setNestedSelectedIndex( drawStackRows( session, shown, _model.getNestedSelectedIndex(), "meshmodifiers.nested.row", &enterIndex ) );
            if ( enterIndex >= 0 )
                _model.requestEnterNested( enterIndex );
            if ( shown.getModifierCount() == 0 )
                ImGui::TextDisabled( "%s", SW_LOCKEY( "EdMeshModifiers", "NestedEmpty" ) );
            drawWarpExport( shown );
            MeshModifier* pSelected = _model.hasNestedRequest() ? nullptr : shown.findModifier( _model.getNestedSelectedIndex() );
            if ( pSelected != nullptr )
            {
                // 하위 모디파이어의 기즈모 · 매개변수 - 묶음의 기즈모 공간 기준이다. 편집은 바깥 스택 문서(extra.stack)째 되돌리기에 들어간다
                ImGui::SeparatorText( pSelected->getName().c_str() );
                const ScopedEditorID idScope3( pSelected );
                drawModifierBody( session, *pSelected );
            }
        }
        _model.applyNestedRequest();
    }

    void MeshModifiersPanel::drawWarpExport( const MeshModifierStack& shown )
    {
        // 보이는 하위 스택을 워프 정의 파일로 쓴다 — World Warp 모디파이어가 그 파일을 가리키면 여러 메시가 한 워프를 함께 받는다.
        string& warpExportPath = _model.getMutableWarpExportPath();
        (void)MeshModifiersPanelInternal::drawTextInput( SW_LOCKEY( "EdMeshModifiers", "WarpExportPath" ), warpExportPath );
        EditorAutomationTags::record( "meshmodifiers.nested.warppath" );
        bool bExport = false;
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _model.canExportWarp( shown ) == false );
            bExport                                = EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdMeshModifiers", "ExportWarp" ) } );
        }
        EditorAutomationTags::record( "meshmodifiers.nested.exportwarp" );
        if ( bExport )
            _model.exportWarp( shown );
    }

    optional<int32> MeshModifiersPanel::drawAddMenu( MeshModifierEditorSubsystem& session, MeshModifierStack& stack, const utf8* pMarkPrefix )
    {
        optional<int32> addedIndex{};
        const bool      bOpenMenu = EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdMeshModifiers", "AddModifier" ) } );
        MeshModifiersPanelInternal::recordMark( pMarkPrefix, "add" );
        if ( bOpenMenu )
            EditorInputGUI::openPopup( "##AddModifier" );
        const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "##AddModifier" );
        if ( popupScope.isOpen() == false )
            return addedIndex;
        vector<const MeshModifierRegistration*> listRegistration;
        MeshModifierRegistry::getRegistrations( listRegistration );
        size_t index = 0;
        while ( index < listRegistration.size() )
        {
            // 레지스트리가 카테고리 순으로 주므로 같은 카테고리를 한 하위 메뉴로 묶는다
            const string_view category = listRegistration[index]->_pCategory;
            size_t            end      = index;
            while ( end < listRegistration.size() && string_view( listRegistration[end]->_pCategory ) == category )
            {
                ++end;
            }
            const EditorWidgets::ScopedMenu categoryMenu = EditorWidgets::beginMenu( listRegistration[index]->_pCategory );
            EditorAutomationTags::recordFormat( "%#.category.%#", pMarkPrefix, category ); // BeginMenu 는 마지막 항목을 메뉴 머리로 되돌려 둔다
            if ( categoryMenu.isOpen() )
            {
                for ( size_t item = index; item < end; ++item )
                {
                    const bool bClicked = EditorWidgets::drawMenuItem( { listRegistration[item]->_pDisplayName } );
                    EditorAutomationTags::recordFormat( "%#.item.%#", pMarkPrefix, listRegistration[item]->_pID );
                    drawRegistrationTooltip( *listRegistration[item] );
                    if ( bClicked == false )
                        continue;
                    session.applyEdit( [&]
                    {
                        const expected<int32> newIndex = stack.addModifier( listRegistration[item]->_pID );
                        if ( newIndex.has_value() == false )
                            return;
                        stack.findModifier( *newIndex )->fitToBounds( session.getSourceBounds() ); // 하위 스택이면 묶음 공간과 다를 수 있다 - 맞추기 단추로 다시 맞춘다
                        addedIndex = *newIndex;
                    } );
                }
            }
            index = end;
        }
        return addedIndex;
    }

    void MeshModifiersPanel::drawSelectedModifier( MeshModifierEditorSubsystem& session )
    {
        MeshModifier* pModifier = session.getStack().findModifier( session.getSelectedIndex() );
        if ( pModifier == nullptr )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdMeshModifiers", "HintSelectModifier" ) );
            return;
        }
        const ScopedEditorID idScope( pModifier );
        string               name = pModifier->getName();
        if ( MeshModifiersPanelInternal::drawTextInput( SW_LOCKEY( "EdMeshModifiers", "Name" ), name ) )
        {
            session.applyEdit( [&]
            { pModifier->setName( name ); } );
        }
        ImGui::TextDisabled( "%s", pModifier->getTypeID().c_str() );
        if ( pModifier->supportsGPU() == false )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdMeshModifiers", "CPUOnly" ) );
        }

        drawModifierBody( session, *pModifier );
        GroupModifier* pDeformable = pModifier->asGroup();
        if ( pDeformable != nullptr )
            drawNestedStack( session, *pDeformable );
    }

    void MeshModifiersPanel::drawModifierBody( MeshModifierEditorSubsystem& session, MeshModifier& modifier )
    {
        drawGizmo( session, modifier );
        drawParams( session, modifier );
        LatticeModifier* pLattice = modifier.asLattice();
        if ( pLattice != nullptr )
            drawLatticePoints( session, *pLattice );
    }

    void MeshModifiersPanel::drawGizmo( MeshModifierEditorSubsystem& session, MeshModifier& modifier )
    {
        MeshModifier::Gizmo& gizmo  = modifier.getGizmo();
        float3               center = gizmo._center;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdMeshModifiers", "Center" ) );
        if ( EditorWidgets::dragFloat3( SW_WIDGET_ID( "##Center" ), center.data(), EditorWidgets::kFineDragSpeed ) )
        {
            session.applyEdit( [&]
            { gizmo._center = center; } );
        }
        float3 rotation = gizmo._rotationDegree;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdMeshModifiers", "Rotation" ) );
        if ( EditorWidgets::dragFloat3( SW_WIDGET_ID( "##Rotation" ), rotation.data(), 0.5f ) )
        {
            session.applyEdit( [&]
            { gizmo._rotationDegree = rotation; } );
        }
        uint32 axis = gizmo._axisIndex;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdMeshModifiers", "Axis" ) );
        if ( MeshModifiersPanelInternal::drawAxisCombo( SW_WIDGET_ID( "##Axis" ), axis ) )
        {
            session.applyEdit( [&]
            { gizmo._axisIndex = axis; } );
        }
        bool bWorldSpace = modifier.isWorldSpace();
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdMeshModifiers", "WorldSpace" ), &bWorldSpace } ) )
        {
            session.applyEdit( [&]
            { modifier.setWorldSpace( bWorldSpace ); } );
        }
        if ( modifier.isWorldSpace() )
        {
            string reference = modifier.getSpaceReference();
            if ( MeshModifiersPanelInternal::drawTextInput( SW_LOCKEY( "EdMeshModifiers", "SpaceReference" ), reference ) )
            {
                session.applyEdit( [&]
                { modifier.setSpaceReference( reference ); } );
            }
        }
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdMeshModifiers", "FitBounds" ) } ) )
        {
            session.applyEdit( [&]
            { modifier.fitToBounds( session.getSourceBounds() ); } );
        }
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdMeshModifiers", "ResetParams" ) } ) )
        {
            session.applyEdit( [&]
            { modifier.resetParams(); } );
        }
    }

    void MeshModifiersPanel::drawParams( MeshModifierEditorSubsystem& session, MeshModifier& modifier )
    {
        const vector<MeshModifierParamDef>& listDef = modifier.getParamDefs();
        MeshModifierParamUtil::makeGroupOrder( listDef, _listParamGroup );
        for ( const utf8* const pGroup : _listParamGroup )
        {
            // 구역 없는 매개변수는 머리 없이 맨 위에 둔다(구역을 하나도 선언하지 않은 모디파이어는 예전 모양 그대로다)
            if ( pGroup[0] != '\0' )
            {
                const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Header, pGroup, EditorTreeNodeFlags::DefaultOpen } );
                if ( section.isOpen() == false )
                    continue;
            }
            for ( uint32 paramIndex = 0; paramIndex < modifier.getParamCount(); ++paramIndex )
            {
                if ( MeshModifierParamUtil::isInGroup( listDef[paramIndex], pGroup ) )
                    drawParam( session, modifier, paramIndex );
            }
        }
    }

    // 길이를 나누지 않는다: 매개변수 종류마다 짧은 경우(입력칸 하나 + 값 쓰기 + 툴팁)를 늘어놓은 switch 디스패처다. 긴 경우(곡선 · 참조 · 숫자 목록)는 이미 따로 뺐고,
    // 남은 경우를 더 가르면 같은 모양의 함수가 종류 수만큼 생겨 새 종류를 더할 때 고칠 곳이 둘이 된다.
    void MeshModifiersPanel::drawParam( MeshModifierEditorSubsystem& session, MeshModifier& modifier, uint32 paramIndex )
    {
        const MeshModifierParamDef& def = modifier.getParamDefs()[paramIndex];
        const ScopedEditorID        idScope( static_cast<int32>( paramIndex ) );
        switch ( def._type )
        {
            case MeshModifierParamType::Float:
            {
                float32                                      value  = modifier.getFloat( paramIndex );
                const fixed_string<constant::buffer::kMax64> format = MeshModifiersPanelInternal::makeFormat( "%.3f", def._pUnit );
                EditorWidgets::drawPropertyRowLabel( def._pName );
                if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##value" ), &value, MathUtil::max( ( def._range._max - def._range._min ) * MeshModifiersPanelInternal::kRangeDragSpeedRatio, MeshModifiersPanelInternal::kMinDragSpeed ), def._range._min, def._range._max,
                                               format.c_str() ) )
                {
                    session.applyEdit( [&]
                    {
                        modifier.setScalar( paramIndex, value );
                        modifier.onParamsChanged();
                    } );
                }
                EditorWidgets::drawTooltip( def._pTooltip );
                break;
            }
            case MeshModifierParamType::Int:
            {
                int32                                        value  = modifier.getInt( paramIndex );
                const fixed_string<constant::buffer::kMax64> format = MeshModifiersPanelInternal::makeFormat( "%d", def._pUnit );
                EditorWidgets::drawPropertyRowLabel( def._pName );
                if ( EditorWidgets::dragInt( SW_WIDGET_ID( "##value" ), &value, EditorWidgets::kDefaultDragSpeed, static_cast<int32>( def._range._min ), static_cast<int32>( def._range._max ), format.c_str() ) )
                {
                    session.applyEdit( [&]
                    {
                        modifier.setScalar( paramIndex, static_cast<float32>( value ) );
                        modifier.onParamsChanged();
                    } );
                }
                EditorWidgets::drawTooltip( def._pTooltip );
                break;
            }
            case MeshModifierParamType::Bool:
            {
                bool bValue = modifier.getBool( paramIndex );
                if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, def._pName, &bValue } ) )
                {
                    session.applyEdit( [&]
                    {
                        modifier.setScalar( paramIndex, bValue ? 1.0f : 0.0f );
                        modifier.onParamsChanged();
                    } );
                }
                EditorWidgets::drawTooltip( def._pTooltip );
                break;
            }
            case MeshModifierParamType::Axis:
            {
                uint32 axis = modifier.getAxisIndex( paramIndex );
                EditorWidgets::drawPropertyRowLabel( def._pName );
                if ( MeshModifiersPanelInternal::drawAxisCombo( SW_WIDGET_ID( "##value" ), axis ) )
                {
                    session.applyEdit( [&]
                    {
                        modifier.setScalar( paramIndex, static_cast<float32>( axis ) );
                        modifier.onParamsChanged();
                    } );
                }
                EditorWidgets::drawTooltip( def._pTooltip );
                break;
            }
            case MeshModifierParamType::Vector3:
            {
                float3                                       value  = modifier.getVector3( paramIndex );
                const fixed_string<constant::buffer::kMax64> format = MeshModifiersPanelInternal::makeFormat( "%.3f", def._pUnit );
                EditorWidgets::drawPropertyRowLabel( def._pName );
                if ( EditorWidgets::dragFloat3( SW_WIDGET_ID( "##value" ), value.data(), EditorWidgets::kFineDragSpeed, def._range._min, def._range._max, format.c_str() ) )
                {
                    session.applyEdit( [&]
                    {
                        modifier.setVector3( paramIndex, value );
                        modifier.onParamsChanged();
                    } );
                }
                EditorWidgets::drawTooltip( def._pTooltip );
                break;
            }
            case MeshModifierParamType::Curve:
            {
                drawCurveParam( session, modifier, paramIndex );
                break;
            }
            case MeshModifierParamType::Reference:
            {
                drawReferenceParam( session, modifier, paramIndex );
                break;
            }
            case MeshModifierParamType::AssetPath:
            {
                // 콘텐츠 브라우저 끌어놓기 · 지우기 · 찾아보기는 에디터 공용 슬롯이 맡는다. 바뀌는 순간이 한 번이라 바로 기록한다
                string text = modifier.getText( paramIndex );
                if ( EditorWidgets::drawAssetSlot( def._pName, text, def._assetFilter.c_str() ) )
                {
                    session.applyEdit( [&]
                    {
                        modifier.setText( paramIndex, text );
                        modifier.onParamsChanged();
                    } );
                }
                EditorWidgets::drawTooltip( def._pTooltip != nullptr ? def._pTooltip : def._pHint );
                break;
            }
            case MeshModifierParamType::NumberList:
            {
                drawNumberListParam( session, modifier, paramIndex );
                break;
            }
            case MeshModifierParamType::CurveList:
            {
                drawCurveListParam( session, modifier, paramIndex );
                break;
            }
            case MeshModifierParamType::ReferenceList:
            {
                drawReferenceListParam( session, modifier, paramIndex );
                break;
            }
            case MeshModifierParamType::Count:
            {
                break;
            }
        }
        MeshModifiersPanelInternal::recordMark( "meshmodifiers.param", string_view( def._pName ) ); // 스칼라 · 벡터 칸은 입력칸 자신이다
    }

    void MeshModifiersPanel::drawCurveParam( MeshModifierEditorSubsystem& session, MeshModifier& modifier, uint32 paramIndex )
    {
        const MeshModifierParamDef& def = modifier.getParamDefs()[paramIndex];
        ImGui::TextUnformatted( def._pName );
        EditorWidgets::drawTooltip( def._pTooltip );
        drawCurveField( session, modifier, paramIndex, constant::InvalidIndex::kInt32, modifier.getParamValue( paramIndex )._curve );
    }

    void MeshModifiersPanel::drawCurveField( MeshModifierEditorSubsystem& session, MeshModifier& modifier, uint32 paramIndex, int32 itemIndex, const FloatCurve& curve )
    {
        const MeshModifierParamDef& def = modifier.getParamDefs()[paramIndex];
        // 매개변수의 곡선은 편집기와 같은 FloatCurve(보간 · 접선 포함)라 그대로 넘기고 그대로 받는다
        const bool bOpen = EditorCurveEditorState::drawPreview( "##CurvePreview", curve, EditorHeight::measured( ImGui::GetFrameHeight() * 2.0f ) );
        if ( itemIndex < 0 )
            EditorAutomationTags::record( "meshmodifiers.curve" );
        else
            MeshModifiersPanelInternal::recordMark( "meshmodifiers.curve", static_cast<size_t>( itemIndex ) );
        if ( bOpen )
        {
            _curveState          = EditorCurveEditorState{};
            _curveState._working = curve;
            _model.openCurvePopup( modifier, paramIndex, itemIndex );
            EditorInputGUI::openPopup( "##CurveEditor" );
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdMeshModifiers", "CurveEditHint" ) );

        EditorChrome::setNextWindowExtent( EditorTextExtent::ofText( MeshModifiersPanelInternal::kCurvePopupColumns, MeshModifiersPanelInternal::kCurvePopupLines ), EditorSizeCond::Appearing );
        const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "##CurveEditor", ImGuiWindowFlags_NoScrollbar );
        if ( popupScope.isOpen() == false )
            return;
        if ( _model.isCurvePopupFor( modifier, paramIndex, itemIndex ) )
        {
            ImGui::TextUnformatted( def._pName );
            // 끄는 중 · 칸 입력 중이 아니면 값에서 다시 뜬다(되돌리기 · 다른 곳의 편집이 편집기에 보인다)
            if ( _curveState._drag == EditorCurveDrag::None && ImGui::IsAnyItemActive() == false )
                _curveState._working = curve;
            if ( EditorCurveEditorState::drawEditor( _curveState, "meshmodifiers.curveEditor" ) )
            {
                // 편집기는 작업 사본만 고친다 - 마칠 때 한 번 기록하고 넣으니 끌기 한 번이 되돌리기 한 줄이다
                MeshModifierParamValue value = modifier.getParamValue( paramIndex );
                if ( itemIndex < 0 )
                    value._curve = _curveState._working;
                else if ( static_cast<size_t>( itemIndex ) < value._listCurve.size() )
                    value._listCurve[static_cast<size_t>( itemIndex )]._curve = _curveState._working;
                session.applyEdit( [&]
                {
                    modifier.setParamValue( paramIndex, value );
                    modifier.onParamsChanged();
                } );
            }
        }
        else
        {
            ImGui::CloseCurrentPopup(); // 다른 모디파이어를 고른 사이 열린 채 남은 팝업
        }
    }

    void MeshModifiersPanel::drawCurveListParam( MeshModifierEditorSubsystem& session, MeshModifier& modifier, uint32 paramIndex )
    {
        const MeshModifierParamDef& def = modifier.getParamDefs()[paramIndex];
        ImGui::TextUnformatted( def._pName );
        EditorWidgets::drawTooltip( def._pTooltip );
        if ( def._pHint != nullptr )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "(%s)", def._pHint );
        }

        // 그리기는 모디파이어의 값을 그대로 읽고, 누른 동작이 있을 때만 사본을 만든다(곡선 목록을 프레임마다 복사하지 않는다).
        const MeshModifierParamValue& shown = modifier.getParamValue( paramIndex );
        const size_t                  limit = def.getListLimit();
        MeshModifierListAction        action{};
        for ( size_t item = 0; item < shown._listCurve.size(); ++item )
        {
            const ScopedEditorID idScope( static_cast<int32>( item ) );
            ImGui::TextUnformatted( MeshModifiersPanelInternal::makeCurveItemLabel( shown._listCurve[item]._id ).c_str() );
            ImGui::SameLine();
            MeshModifiersPanelInternal::drawItemButtons( item, action );
            drawCurveField( session, modifier, paramIndex, static_cast<int32>( item ), shown._listCurve[item]._curve );
        }
        bool bAddItem = false;
        if ( shown._listCurve.size() < limit )
        {
            bAddItem = EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdMeshModifiers", "AddItem" ) } );
            EditorAutomationTags::record( "meshmodifiers.curveList.add" );
        }
        if ( bAddItem == false && action._type == MeshModifierListActionType::None )
            return;
        MeshModifierParamValue value = shown;
        if ( bAddItem )
        {
            // 새 항목은 선형 0 → 1 곡선으로 시작한다(모양 곡선의 기본과 같다)
            MeshModifierCurveItem added{};
            FloatCurve&           curve = added._curve;
            (void)curve.addKey( 0.0f, 0.0f, CurveInterpolation::Linear );
            (void)curve.addKey( 1.0f, 1.0f, CurveInterpolation::Linear );
            for ( FloatCurveKey& key : curve._listKey )
            {
                key._bAutoTangent = false;
            }
            value._listCurve.push_back( added );
            action._type = MeshModifierListActionType::Added;
        }
        if ( MeshModifierParamUtil::applyListAction( action, value._listCurve, limit ) )
        {
            _model.closeCurvePopup(); // 항목 번호가 바뀌었으니 열린 곡선 팝업은 닫는다
            session.applyEdit( [&]
            {
                modifier.setParamValue( paramIndex, value );
                modifier.onParamsChanged();
            } );
        }
    }

    bool MeshModifiersPanel::drawNumberCell( const MeshModifier& modifier, const MeshModifierParamDef& def, bool bHasColumns, uint32 column, float32* pValue )
    {
        bool                             bChanged = false;
        const MeshModifierListColumnType type     = bHasColumns ? def._pColumn[column]._type : MeshModifierListColumnType::Float;
        switch ( type )
        {
            case MeshModifierListColumnType::Float:
            {
                bChanged = EditorWidgets::dragFloat( SW_WIDGET_ID( "##Value" ), pValue, EditorWidgets::kFineDragSpeed, def._range._min, def._range._max, "%.3f" );
                break;
            }
            case MeshModifierListColumnType::Int:
            {
                int32 value = MathUtil::roundToInt<int32>( *pValue );
                if ( EditorWidgets::dragInt( SW_WIDGET_ID( "##Value" ), &value, EditorWidgets::kDefaultDragSpeed, static_cast<int32>( def._range._min ), static_cast<int32>( def._range._max ) ) )
                {
                    *pValue  = static_cast<float32>( value );
                    bChanged = true;
                }
                break;
            }
            case MeshModifierListColumnType::Combo:
            {
                const int32 itemCount = static_cast<int32>( MeshModifierParamUtil::getComboItemCount( def._pColumn[column]._pComboItems ) );
                int32       item      = MathUtil::clamp( MathUtil::roundToInt<int32>( *pValue ), 0, MathUtil::max( itemCount - 1, 0 ) );
                if ( EditorWidgets::combo( SW_WIDGET_ID( "##Value" ), &item, def._pColumn[column]._pComboItems ) )
                {
                    *pValue  = static_cast<float32>( item );
                    bChanged = true;
                }
                break;
            }
            case MeshModifierListColumnType::Vector3:
            {
                bChanged = EditorWidgets::dragFloat3( SW_WIDGET_ID( "##Value" ), pValue, EditorWidgets::kFineDragSpeed, def._range._min, def._range._max, "%.3f" );
                break;
            }
            case MeshModifierListColumnType::CurveID:
            {
                bChanged = MeshModifiersPanelInternal::drawCurveIDCombo( modifier, def._pColumn[column]._pComboItems, *pValue );
                break;
            }
        }
        return bChanged;
    }

    void MeshModifiersPanel::drawNumberListParam( MeshModifierEditorSubsystem& session, MeshModifier& modifier, uint32 paramIndex )
    {
        using Internal                  = MeshModifiersPanelInternal;
        const MeshModifierParamDef& def = modifier.getParamDefs()[paramIndex];
        ImGui::TextUnformatted( def._pName );
        EditorWidgets::drawTooltip( def._pTooltip );
        if ( def._pHint != nullptr )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "(%s)", def._pHint );
        }

        // 그리기는 모디파이어의 값을 그대로 읽고, 고친 프레임에만 사본(`listEdited`)을 만든다(목록을 프레임마다 복사하지 않는다)
        const vector<float32>& listShown = modifier.getNumberList( paramIndex );
        vector<float32>        listEdited;
        const uint32           stride      = def.getSafeStride();
        const bool             bHasColumns = MeshModifierParamUtil::isColumnLayoutValid( def );
        const uint32           columnCount = bHasColumns ? def._columnCount : stride;
        const size_t           rowCount    = MeshModifierParamUtil::getRowCount( listShown, def );
        bool                   bChanged    = false;
        MeshModifierListAction rowAction{};
        const ImGuiTableFlags  tableFlags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp;
        if ( rowCount > 0 )
        {
            vector<EditorWidgets::TableColumn> listTableColumn; // 행이 있을 때만 짓는다(빈 표는 그리기마다 할당하지 않는다)
            listTableColumn.reserve( columnCount + 2 );
            listTableColumn.push_back( EditorWidgets::TableColumn{ "#", ImGuiTableColumnFlags_WidthFixed } );
            for ( uint32 column = 0; column < columnCount; ++column )
            {
                const utf8* pColumnName = bHasColumns ? def._pColumn[column]._pName : Internal::getGenericColumnName( column );
                const bool  bWide       = bHasColumns && def._pColumn[column]._type == MeshModifierListColumnType::Vector3;
                listTableColumn.push_back( EditorWidgets::TableColumn::stretch( pColumnName != nullptr ? pColumnName : "", bWide ? MeshModifiersPanelInternal::kWideColumnWeight : 1.0f ) );
            }
            listTableColumn.push_back( EditorWidgets::TableColumn{ "##Actions", ImGuiTableColumnFlags_WidthFixed } );
            if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##Rows", listTableColumn, tableFlags, EditorSize::inherit() ) )
            {

                for ( size_t row = 0; row < rowCount; ++row )
                {
                    ImGui::TableNextRow();
                    const ScopedEditorID idScope( static_cast<int32>( row ) );
                    ImGui::TableNextColumn();
                    ImGui::Text( "%d", static_cast<int32>( row ) );
                    size_t element = row * stride;
                    for ( uint32 column = 0; column < columnCount; ++column )
                    {
                        ImGui::TableNextColumn();
                        const uint32 width = bHasColumns ? def._pColumn[column].getWidth() : 1;
                        float32      arrCell[MeshModifierListColumn::kMaxWidth]; // 칸 하나의 원소만 복사해 그린다(고쳤을 때만 사본에 쓴다)
                        std::copy_n( &listShown[element], width, arrCell );
                        bool bCellChanged = false;
                        {
                            const ScopedEditorID idScope2( static_cast<int32>( column ) );
                            EditorWidth::fill().applyToNextItem();
                            bCellChanged = drawNumberCell( modifier, def, bHasColumns, column, arrCell );
                        }
                        if ( bCellChanged )
                        {
                            std::copy_n( arrCell, width, &Internal::takeEditable( listShown, listEdited, bChanged )[element] );
                            bChanged = true;
                        }
                        element += width;
                    }

                    ImGui::TableNextColumn();
                    Internal::drawItemButtons( row, rowAction );
                }
            }
        }
        if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdMeshModifiers", "AddItem" ) } ) )
        {
            MeshModifierParamUtil::appendRow( Internal::takeEditable( listShown, listEdited, bChanged ), def );
            bChanged = true;
        }

        // 표를 다 그린 뒤 행을 옮긴다(그리는 도중에 바꾸면 행 번호와 입력칸이 어긋난다). 범위는 방금 그린 행이라 맞다
        if ( rowAction._type != MeshModifierListActionType::None )
            bChanged |= MeshModifierParamUtil::applyListAction( rowAction, Internal::takeEditable( listShown, listEdited, bChanged ), MeshModifierParamUtil::kUnlimitedCount, stride );
        if ( bChanged )
        {
            // 칸은 사본(`listEdited`)을 고쳤다 — 모디파이어에 넣는 이 한 번이 편집이다
            session.applyEdit( [&]
            {
                modifier.setNumberList( paramIndex, listEdited );
                modifier.onParamsChanged();
            } );
        }
    }

    void MeshModifiersPanel::drawReferenceParam( MeshModifierEditorSubsystem& session, MeshModifier& modifier, uint32 paramIndex )
    {
        const MeshModifierParamDef& def     = modifier.getParamDefs()[paramIndex];
        const string&               current = modifier.getText( paramIndex );
        string                      picked; // 골랐을 때만 채워진다(`drawReferencePicker`)
        if ( MeshModifiersPanelInternal::drawReferencePicker( session, def, def._pName, current, picked, "meshmodifiers.reference" ) && string_view( picked ) != string_view( current ) )
        {
            session.applyEdit( [&]
            {
                modifier.setText( paramIndex, picked );
                modifier.onParamsChanged();
            } );
        }
    }

    void MeshModifiersPanel::drawReferenceListParam( MeshModifierEditorSubsystem& session, MeshModifier& modifier, uint32 paramIndex )
    {
        const MeshModifierParamDef& def = modifier.getParamDefs()[paramIndex];
        ImGui::TextUnformatted( def._pName );
        EditorWidgets::drawTooltip( def._pTooltip );
        if ( def._pHint != nullptr )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "(%s)", def._pHint );
        }

        // 그리기는 모디파이어의 값을 그대로 읽고, 고르거나 누른 것이 있을 때만 사본을 만든다(항목 글을 프레임마다 복사하지 않는다).
        const MeshModifierParamValue& shown = modifier.getParamValue( paramIndex );
        const size_t                  limit = def.getListLimit();
        MeshModifierListAction        action{};
        size_t                        pickedItem = shown._listText.size(); // 이번 프레임에 새로 고른 항목(없으면 끝 번호)
        string                        picked;
        for ( size_t item = 0; item < shown._listText.size(); ++item )
        {
            const ScopedEditorID idScope( static_cast<int32>( item ) );
            ImGui::Text( "#%d", static_cast<int32>( item ) );
            ImGui::SameLine();
            MeshModifiersPanelInternal::drawItemButtons( item, action );
            const string&                          current = shown._listText[item];
            string                                 itemPicked;
            fixed_string<constant::buffer::kMax64> markKey;
            formatstring( markKey, "meshmodifiers.referenceList.%#", static_cast<uint32>( item ) );
            if ( MeshModifiersPanelInternal::drawReferencePicker( session, def, "##Item", current, itemPicked, markKey.c_str() ) && string_view( itemPicked ) != string_view( current ) )
            {
                pickedItem = item;
                picked     = std::move( itemPicked );
            }
        }
        bool bAddItem = false;
        if ( shown._listText.size() < limit )
        {
            bAddItem = EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdMeshModifiers", "AddItem" ) } );
            EditorAutomationTags::record( "meshmodifiers.referenceList.add" );
        }
        const bool bChange = pickedItem < shown._listText.size();
        const bool bAction = bAddItem || action._type != MeshModifierListActionType::None;
        if ( bChange == false && bAction == false )
            return;
        MeshModifierParamValue value = shown;
        if ( bChange )
            value._listText[pickedItem] = std::move( picked );
        if ( bAddItem )
        {
            value._listText.push_back( string() ); // 빈 항목 - 고를 때까지 건너뛴다
            action._type = MeshModifierListActionType::Added;
        }
        if ( MeshModifierParamUtil::applyListAction( action, value._listText, limit ) || bChange )
        {
            session.applyEdit( [&]
            {
                modifier.setParamValue( paramIndex, value );
                modifier.onParamsChanged();
            } );
        }
    }

    void MeshModifiersPanel::drawRegistrationTooltip( const MeshModifierRegistration& registration )
    {
        if ( ImGui::IsItemHovered() == false )
            return;
        EditorWidgets::showTooltip( _model.getOrCreateDescription( registration ) );
    }

    void MeshModifiersPanel::drawLatticePoints( MeshModifierEditorSubsystem& session, LatticeModifier& lattice )
    {
        // 뷰포트에서 점을 끄는 도구 모드 대신 패널 입력칸으로 제어점을 옮긴다 — 시각화가 고른 점을 강조해 보인다
        ImGui::SeparatorText( SW_LOCKEY( "EdMeshModifiers", "ControlPoints" ) );
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdMeshModifiers", "ResetLattice" ) } ) )
        {
            session.applyEdit( [&]
            { lattice.resetToIdentity(); } );
        }
        // 고른 점 · 대칭은 세션 상태다 — 뷰포트에서 점을 고르면 이 칸이 따라가고, 대칭 설정은 뷰포트 끌기에도 걸린다
        bool bMirror = session.isMirrorEditing();
        EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdMeshModifiers", "Mirror" ) ) );
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdMeshModifiers", "Mirror" ), &bMirror } ) )
            session.setMirrorEditing( bMirror );
        if ( session.isMirrorEditing() )
        {
            ImGui::SameLine();
            uint32 axis = session.getMirrorAxis();
            EditorChrome::setNextItemWidthColumns( MeshModifiersPanelInternal::kAxisComboColumns );
            if ( MeshModifiersPanelInternal::drawAxisCombo( SW_WIDGET_ID( "##CoordinateAxis" ), axis ) )
                session.setMirrorAxis( axis );
        }

        const int32 count = lattice.getControlPointCount();
        if ( count <= 0 )
            return;
        // 고른 점이 없으면(-1) 칸은 0 을 보이고, 칸을 움직이면 그 점을 고른다
        int32 selected = MathUtil::clamp( session.getSelectedControlPoint(), 0, count - 1 );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdMeshModifiers", "PointIndex" ) );
        if ( EditorWidgets::sliderInt( SW_WIDGET_ID( "##PointIndex" ), &selected, 0, count - 1 ) )
        {
            session.setSelectedControlPoint( selected );
            session.markDirty();
        }
        float3 position = lattice.getControlPoint( selected );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdMeshModifiers", "PointPosition" ) );
        if ( EditorWidgets::dragFloat3( SW_WIDGET_ID( "##PointPosition" ), position.data(), MeshModifiersPanelInternal::kPointDragSpeed ) )
        {
            session.setSelectedControlPoint( selected );
            session.applyEdit( [&]
            {
                const float3        delta = position - lattice.getControlPoint( selected );
                const vector<int32> listIndex{ selected };
                lattice.moveControlPoints( listIndex, delta, session.isMirrorEditing(), session.getMirrorAxis() );
            } );
        }
    }

    void MeshModifiersPanel::drawFooter( MeshModifierEditorSubsystem& session )
    {
        MeshModifierStack& stack      = session.getStack();
        bool               bRecompute = stack.isRecomputingNormals();
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdMeshModifiers", "RecomputeNormals" ), &bRecompute } ) )
        {
            session.applyEdit( [&]
            { stack.setRecomputingNormals( bRecompute ); } );
        }
        // 셰이딩 미리보기 - 켜진 모디파이어가 모두 GPU 표에 있으면 GPU 모프로, 아니면 CPU 결과 정점으로 셰이딩해 보인다. CPU 로 내려가면 무엇 때문인지 알린다
        bool bShadedPreview = session.isShadedPreviewEnabled();
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdMeshModifiers", "ShadedPreview" ), &bShadedPreview } ) )
            session.setShadedPreviewEnabled( bShadedPreview );
        EditorAutomationTags::record( "meshmodifiers.shadedPreview" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdMeshModifiers", "ShadedPreviewTooltip" ) );
        const bool bGPUPreviewBlocked = session.isShadedPreviewEnabled() && session.isGPUPreviewActive() == false && stack.getModifierCount() > 0;
        if ( bGPUPreviewBlocked )
        {
            ImGui::SameLine();
            const MeshModifier* pBlocking = stack.findModifier( session.getGPUPreviewBlockingIndex() );
            if ( pBlocking != nullptr )
                ImGui::TextDisabled( "%s %s", SW_LOCKEY( "EdMeshModifiers", "GPUPreviewBlockedBy" ), pBlocking->getName().c_str() );
            else
                ImGui::TextDisabled( "%s", SW_LOCKEY( "EdMeshModifiers", "GPUPreviewBlockedByStack" ) );
        }
        float32 time = session.getPreviewTime();
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdMeshModifiers", "PreviewTime" ) );
        if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##PreviewTime" ), &time, EditorWidgets::kFineDragSpeed, 0.0f, MeshModifierEditorSubsystem::kMaxPreviewTimeSeconds.toSecondsFloat32() ) )
            session.setPreviewTime( time );
        // 재생하면 시간만 바뀌는 애니메이션 모디파이어(Waving · Ripple · Vertex Anim …)가 칸을 끌지 않아도 움직인다
        bool bPlaying = session.isPreviewPlaying();
        EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdMeshModifiers", "PlayPreviewTime" ) ) );
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdMeshModifiers", "PlayPreviewTime" ), &bPlaying } ) )
            session.setPreviewPlaying( bPlaying );
        EditorAutomationTags::record( "meshmodifiers.playPreviewTime" );

        drawUndoRedoButtons( "meshmodifiers" );

        if ( EditorWidgets::drawButton( { EditorButtonType::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Save" ), SW_LOCKEY( "EdMeshModifiers", "SaveStack" ) ) } ) )
            (void)saveDocumentAndClearDirty(); // 저장 경로는 하나다(`saveDocument` → `saveSidecar`) — 실패는 saveSidecar 가 알린다
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdMeshModifiers", "ReloadStack" ) } ) )
        {
            if ( session.reloadSidecar() == false )
                SW_LOG_WARNING_ID( "MeshModifiersPanel.NoMeshModifierStack", "No mesh modifier stack next to %#", session.getMeshPath().c_str() );
        }
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdMeshModifiers", "Bake" ) } ) )
        {
            string bakedPath;
            (void)session.bake( &bakedPath ); // 성공 · 실패 모두 bake 가 알린다
        }
    }

    SW_EDITOR_PANEL( MeshModifiersPanel, "Mesh Modifiers", "Opens the mesh modifier stack panel", EditorPanelCategory::Level, 1000, SW_EDITOR_ICON_NAME( "Hammer" ) );
} // namespace sw::editor
