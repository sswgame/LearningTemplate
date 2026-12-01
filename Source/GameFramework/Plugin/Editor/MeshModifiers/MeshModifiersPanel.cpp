/**
 * @file MeshModifiersPanel.cpp
 * @brief Mesh Modifiers 패널을 구현합니다. 매개변수 입력칸은 선언 종류(Float · Int · Bool · Axis · Vector3 · Curve · Reference · AssetPath · NumberList · CurveList · ReferenceList)로 고릅니다.
 */
#include "pch.h"

#include "GameFramework/Plugin/Editor/MeshModifiers/MeshModifiersPanel.h"

#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/Foundation/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorWidgets.h"

#include "Engine/Curve/FloatCurve.h"
#include "Engine/Foundation/CoordinateAxis.h"
#include "Engine/Localization/LocalizedText.h"

#include "GameFramework/Plugin/Editor/MeshModifiers/Model/MeshModifierEditorSubsystem.h"
#include "GameFramework/Plugin/Editor/MeshModifiers/Model/Modifiers/DeformableModifier.h"
#include "GameFramework/Plugin/Editor/MeshModifiers/Model/Modifiers/LatticeModifier.h"
#include "GameFramework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierParamEdit.h"
#include "GameFramework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct MeshModifiersPanelInternal
        {
            static constexpr EditorPanelSize kInitialSize = EditorPanelSize::ofText( 75.0f, 47.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)

            /** @brief 축 번호(0 · 1 · 2, 수정자 칸이 번호로 저장한다)를 `CoordinateAxis` 콤보로 고릅니다. 골랐으면 true 이고 @p inoutAxisIndex 가 바뀝니다. */
            static bool drawAxisCombo( EditorWidgetID id, uint32& inoutAxisIndex )
            {
                CoordinateAxis axis = static_cast<CoordinateAxis>( MathUtil::min( inoutAxisIndex, 2u ) );
                if ( EditorWidgets::comboEnum( id, axis ) == false )
                    return false;
                inoutAxisIndex = static_cast<uint32>( axis );
                return true;
            }

            static bool drawTextInput( const utf8* pLabel, const string& value, string& outValue )
            {
                utf8         arrBuffer[constant::file::kMaxPathSize] = {};
                const size_t copyCount                               = MathUtil::min( value.size(), static_cast<size_t>( constant::file::kMaxPathSize - 1 ) );
                for ( size_t index = 0; index < copyCount; ++index )
                {
                    arrBuffer[index] = value[index];
                }
                EditorWidgets::drawPropertyRowLabel( pLabel ); // 이름표는 칸 앞에(칸에 주면 오른쪽에 붙는다)
                bool bEdited{};
                {
                    const EditorIDScope idScope( pLabel );
                    bEdited = EditorWidgets::inputText( SW_WIDGET_ID( "##text" ), arrBuffer, constant::file::kMaxPathSize );
                }
                if ( bEdited == false )
                    return false;
                outValue = string( arrBuffer );
                return true;
            }

            /** @brief 일반 숫자 표의 열 머리(원소 번호)입니다. 넘치는 열은 이름을 비웁니다. */
            static const utf8* getGenericColumnName( uint32 column )
            {
                static constexpr const utf8* kArrName[] = { "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13", "14", "15" };
                return column < static_cast<uint32>( sizeof( kArrName ) / sizeof( kArrName[0] ) ) ? kArrName[column] : "";
            }

            /** @brief 단위가 있으면 "%.3f deg" 처럼 값 서식 뒤에 붙입니다. 단위 글의 '%' 는 쓰지 않습니다(영문 단위 이름만). */
            static string makeFormat( const utf8* pBaseFormat, const utf8* pUnit )
            {
                StringBuilder<constant::buffer::kMax64> format;
                format.append( pBaseFormat );
                if ( pUnit != nullptr && pUnit[0] != '\0' )
                    format.appendFormat( " %#", pUnit );
                return string( format.view() );
            }

            /** @brief 자동화가 켜졌을 때만 `<접두>.<꼬리>` 키를 만들어 직전 위젯을 기록합니다(키 글 만드는 비용을 평소에는 내지 않는다). */
            static void recordMark( const utf8* pPrefix, string_view tail )
            {
                EditorAutomationMarks::recordFormat( "%#.%#", pPrefix, tail );
            }

            static void recordMark( const utf8* pPrefix, size_t index )
            {
                EditorAutomationMarks::recordFormat( "%#.%#", pPrefix, static_cast<uint32>( index ) );
            }

            /** @brief 직전 항목에 마우스가 있으면 툴팁을 보입니다. */
            static void drawItemTooltip( const utf8* pTooltip )
            {
                EditorWidgets::drawTooltip( pTooltip );
            }

            /** @brief 목록 항목 한 줄의 위 · 아래 · 복제 · 삭제 단추입니다. 눌린 것은 @p inoutAction 에 담고 목록은 그린 뒤에 고친다(그리는 도중에 바꾸면 항목 번호가 어긋난다). */
            static void drawItemButtons( size_t item, MeshModifierListAction& inoutAction )
            {
                if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, "^" } ) )
                    inoutAction = MeshModifierListAction{ MeshModifierListActionKind::MoveUp, item };
                drawItemTooltip( SW_LOCKEY( "EdMeshModifiers", "MoveRowUp" ) );
                EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( "v" ) );
                if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, "v" } ) )
                    inoutAction = MeshModifierListAction{ MeshModifierListActionKind::MoveDown, item };
                drawItemTooltip( SW_LOCKEY( "EdMeshModifiers", "MoveRowDown" ) );
                EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( "+" ) );
                if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, "+" } ) )
                    inoutAction = MeshModifierListAction{ MeshModifierListActionKind::Duplicate, item };
                drawItemTooltip( SW_LOCKEY( "EdMeshModifiers", "DuplicateRow" ) );
                EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( "x" ) );
                if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, "x" } ) )
                    inoutAction = MeshModifierListAction{ MeshModifierListActionKind::Remove, item };
                drawItemTooltip( SW_LOCKEY( "EdMeshModifiers", "RemoveRow" ) );
            }

            /**
             * @brief 씬 오브젝트 고르기 콤보와 "선택 사용" 단추를 그립니다(참조 하나 · 참조 목록 항목이 함께 쓴다).
             * @return 이름을 새로 골랐으면 true 이고 @p outPicked 에 이름이 들어 있다(빈 글 = 비우기). 같은 이름을 다시 골라도 true 일 수 있다.
             */
            static bool drawReferencePicker( const MeshModifierEditorSubsystem& session, const MeshModifierParamDef& def, const utf8* pLabel, const string& current, string& outPicked, const utf8* pMarkKey )
            {
                bool        bPicked  = false;
                const utf8* pPreview = current.empty() ? SW_LOCKEY( "EdMeshModifiers", "ReferenceNone" ) : current.c_str();
                if ( const EditorMenuScope combo = EditorWidgets::beginCombo( pLabel, pPreview ) )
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
                        const string&       name = listName[nameIndex];
                        const EditorIDScope idScope( static_cast<int32>( nameIndex ) );
                        if ( EditorWidgets::drawSelectable( { name.c_str(), string_view( current ) == string_view( name ) } ) )
                        {
                            outPicked = name;
                            bPicked   = true;
                        }
                    }
                }
                drawItemTooltip( def._pTooltip != nullptr ? def._pTooltip : def._pHint );

                const bool bUseSelection = EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdMeshModifiers", "UseSelectionForParam" ) } );
                recordMark( pMarkKey, "useSelection" );
                if ( bUseSelection )
                {
                    // 모델링 도구는 레벨의 오브젝트를 고친다(언리얼 Modeling Mode 는 레벨 선택) — 메인 씬의 선택이다.
                    if ( session.tryPickSelectedReference( def._pRequiredComponentHint, outPicked ) )
                        bPicked = true;
                }
                if ( def._pRequiredComponentHint != nullptr )
                {
                    ImGui::SameLine();
                    ImGui::TextDisabled( "(%s)", def._pRequiredComponentHint );
                }
                return bPicked;
            }

            /** @brief 숫자 목록 표에서 한 행에 눌린 행 조작(위로 · 아래로 · 복제 · 삭제)과 그 행입니다. 눌린 것이 없으면 `optional` 이 비어 있다. */
            struct NumberRowAction
            {
                enum class Kind : uint8
                {
                    MoveUp,
                    MoveDown,
                    Duplicate,
                    Remove
                };

                Kind   _kind;
                size_t _row;
            };

            /** @brief 행 끝의 위 · 아래 · 복제 · 삭제 단추를 그리고 눌린 것을 @p inoutAction 에 적습니다. */
            static void drawNumberRowButtons( size_t row, optional<NumberRowAction>& inoutAction )
            {
                using Kind = NumberRowAction::Kind;
                if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, "^" } ) )
                    inoutAction = NumberRowAction{ Kind::MoveUp, row };
                drawItemTooltip( SW_LOCKEY( "EdMeshModifiers", "MoveRowUp" ) );
                EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( "v" ) );
                if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, "v" } ) )
                    inoutAction = NumberRowAction{ Kind::MoveDown, row };
                drawItemTooltip( SW_LOCKEY( "EdMeshModifiers", "MoveRowDown" ) );
                EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( "+" ) );
                if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, "+" } ) )
                    inoutAction = NumberRowAction{ Kind::Duplicate, row };
                drawItemTooltip( SW_LOCKEY( "EdMeshModifiers", "DuplicateRow" ) );
                EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( "x" ) );
                if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, "x" } ) )
                    inoutAction = NumberRowAction{ Kind::Remove, row };
                drawItemTooltip( SW_LOCKEY( "EdMeshModifiers", "RemoveRow" ) );
            }

            /** @brief 눌린 행 조작 하나를 목록에 적용합니다. 표를 다 그린 뒤 부른다(그리는 도중에 바꾸면 행 번호와 입력칸이 어긋난다). 범위는 방금 그린 행이라 맞다. 바뀌었으면 true 입니다. */
            [[nodiscard]] static bool applyNumberRowAction( const NumberRowAction& action, vector<float32>& inoutListNumber, uint32 stride )
            {
                switch ( action._kind )
                {
                    case NumberRowAction::Kind::MoveUp:
                    {
                        return MeshModifierParamEdit::moveRowUp( inoutListNumber, stride, action._row );
                    }
                    case NumberRowAction::Kind::MoveDown:
                    {
                        return MeshModifierParamEdit::moveRowDown( inoutListNumber, stride, action._row );
                    }
                    case NumberRowAction::Kind::Duplicate:
                    {
                        return MeshModifierParamEdit::duplicateRow( inoutListNumber, stride, action._row );
                    }
                    case NumberRowAction::Kind::Remove:
                    {
                        return MeshModifierParamEdit::removeRow( inoutListNumber, stride, action._row );
                    }
                }
                return false;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    MeshModifiersPanel::MeshModifiersPanel()
        : EditorStateDocumentPanel( MeshModifiersPanelInternal::kInitialSize )
        , _model{}
        , _curveState{}
    {
    }

    void MeshModifiersPanel::drawContent()
    {
        MeshModifierEditorSubsystem* pSession = MeshModifierEditorSubsystem::find();
        if ( pSession == nullptr )
            return; // 이 확장의 서브시스템이 아직 걸리지 않았다(프레임 앞 sync 전)
        MeshModifierEditorSubsystem& session = *pSession;
        drawTargetRow( session );
        if ( session.hasTarget() == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdMeshModifiers", "HintPickTarget" ) );
            return;
        }
        if ( session.findTarget() == nullptr )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdMeshModifiers", "HintTargetGone" ) );
            return;
        }
        ImGui::Separator();
        drawStackList( session );
        ImGui::Separator();
        drawSelectedModifier( session );
        ImGui::Separator();
        drawFooter( session );
        session.advancePreviewTime( ImGui::GetIO().DeltaTime );
        session.refreshPreview();
    }

    bool MeshModifiersPanel::saveDocument( AssetWriter& writer )
    {
        MeshModifierEditorSubsystem* pSession = MeshModifierEditorSubsystem::find();
        return pSession != nullptr && pSession->saveSidecar( writer ); // 실패는 saveSidecar 가 알린다
    }

    EditorDocument& MeshModifiersPanel::getEditorDocument() const
    {
        MeshModifierEditorSubsystem* pSession = MeshModifierEditorSubsystem::find();
        return pSession != nullptr ? pSession->getDocument() : EditorStateDocumentPanel::getEditorDocument();
    }

    void MeshModifiersPanel::collectFilesToSave( vector<DiskPath>& outListPath ) const
    {
        const MeshModifierEditorSubsystem* pSession = MeshModifierEditorSubsystem::find();
        const optional<DiskPath>           sidecar  = pSession != nullptr ? pSession->findSidecarPath() : nullopt;
        if ( sidecar.has_value() )
            outListPath.push_back( *sidecar );
    }

    expected<string> MeshModifiersPanel::tryMakeFileText( const DiskPath& /*absolutePath*/ ) const
    {
        const MeshModifierEditorSubsystem* pSession = MeshModifierEditorSubsystem::find(); // 저장할 파일은 고른 메시의 사이드카 하나다
        if ( pSession == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "no mesh modifier session" } );
        return pSession->tryMakeSidecarText();
    }

    bool MeshModifiersPanel::isEditingFile( const DiskPath& absolutePath )
    {
        const MeshModifierEditorSubsystem* pSession = MeshModifierEditorSubsystem::find();
        const optional<DiskPath>           sidecar  = pSession != nullptr ? pSession->findSidecarPath() : nullopt;
        return sidecar.has_value() && PathText::isSameDiskPath( sidecar->str(), absolutePath.str() );
    }

    bool MeshModifiersPanel::applyFileText( const DiskPath& /*absolutePath*/, const string& text )
    {
        MeshModifierEditorSubsystem* pSession = MeshModifierEditorSubsystem::find();
        return pSession != nullptr && pSession->restoreSidecarText( text );
    }

    bool MeshModifiersPanel::canSaveDocument() const
    {
        const MeshModifierEditorSubsystem* pSession = MeshModifierEditorSubsystem::find();
        return pSession != nullptr && pSession->isStackUnsaved();
    }

    void MeshModifiersPanel::revertDocument()
    {
        MeshModifierEditorSubsystem* pSession = MeshModifierEditorSubsystem::find();
        if ( pSession != nullptr )
            pSession->revertStackToSaved();
    }

    void MeshModifiersPanel::drawTargetRow( MeshModifierEditorSubsystem& session )
    {
        // 저장하지 않은 스택이 있으면 대상을 바꾸지 않는다 — 바꾸면 세션이 스택을 비워 편집이 조용히 사라진다.
        const bool bUnsaved      = session.isStackUnsaved();
        bool       bUseSelection = false;
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bUnsaved );
            bUseSelection                         = EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdMeshModifiers", "UseSelection" ) } );
        }
        if ( bUnsaved )
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdPluginTip", "SaveStackBeforePickingMesh" ) );
        EditorAutomationMarks::record( "meshmodifiers.useSelection" );
        if ( bUseSelection )
        {
            const expected<void> picked = session.setTargetFromSelection(); // 메인 씬의 선택(위 `UseSelectionForParam` 과 같다)
            if ( picked.has_value() == false )
                SW_LOG_WARNING_ID( "MeshModifiersPanel.MeshModifiersNeedObject", "Mesh modifiers could not take the selection: %# (%#)", picked.error().message(), picked.error().detail() );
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
        int32 removeIndex = constant::invalid_index::kInt32;
        int32 upIndex     = constant::invalid_index::kInt32;
        int32 downIndex   = constant::invalid_index::kInt32;
        // 묶음(Deformable) 줄은 ">" 단추로 그 하위 스택에 들어간다 - 단추 칸만큼 이름 칸을 줄인다
        const float32 buttonWidth = pOutEnterIndex != nullptr ? 115.0f : 90.0f;
        for ( int32 index = 0; index < stack.getModifierCount(); ++index )
        {
            MeshModifier*       pModifier = stack.findModifier( index );
            const EditorIDScope idScope( index );
            bool                bEnabled = pModifier->isEnabled();
            if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, "##Enabled", &bEnabled } ) )
            {
                session.applyEdit( [&]
                { pModifier->setEnabled( bEnabled ); } );
            }
            ImGui::SameLine();
            if ( EditorWidgets::drawSelectable( { pModifier->getName().c_str(), selected == index, EditorSelectableFlags::None, ImGui::GetContentRegionAvail().x - buttonWidth } ) )
                selected = index;
            MeshModifiersPanelInternal::recordMark( pMarkPrefix, static_cast<size_t>( index ) );
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( "^" ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, "^" } ) )
                upIndex = index;
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( "v" ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, "v" } ) )
                downIndex = index;
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( "x" ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, "x" } ) )
                removeIndex = index;
            if ( pOutEnterIndex != nullptr && DeformableModifier::findFrom( *pModifier ) != nullptr )
            {
                EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( ">" ) );
                if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, ">" } ) )
                    *pOutEnterIndex = index;
                MeshModifiersPanelInternal::recordMark( "meshmodifiers.enter", static_cast<size_t>( index ) );
                MeshModifiersPanelInternal::drawItemTooltip( SW_LOCKEY( "EdMeshModifiers", "EnterNestedStack" ) );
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
                selected = MathUtil::min( selected, stack.getModifierCount() - 1 );
            } );
        }
        return selected;
    }

    void MeshModifiersPanel::drawNestedStack( MeshModifierEditorSubsystem& session, DeformableModifier& root )
    {
        ImGui::SeparatorText( SW_LOCKEY( "EdMeshModifiers", "NestedStack" ) );
        // 보여 줄 스택은 모델이 정한다(다른 묶음 · 무효 경로면 처음으로). 들어가기 · 나오기는 이 스택을 다 그린 뒤 적용한다.
        MeshModifierStack& shown = _model.resolveNestedStack( root );

        {
            const EditorIDScope idScope( "##NestedStack" );
            const EditorIDScope idScope2( static_cast<int32>( _model.getNestedDepth() ) );
            if ( _model.canLeaveNested() )
            {
                const bool bUp = EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdMeshModifiers", "NestedUp" ) } );
                EditorAutomationMarks::record( "meshmodifiers.nested.up" );
                if ( bUp )
                    _model.requestLeaveNested();
                ImGui::SameLine();
            }
            ImGui::TextDisabled( "%s %u", SW_LOCKEY( "EdMeshModifiers", "NestedDepth" ), _model.getNestedDepth() );
            const optional<int32> added = drawAddMenu( session, shown, "meshmodifiers.nested" );
            if ( added.has_value() )
                _model.setNestedSelectedIndex( *added );
            int32 enterIndex = constant::invalid_index::kInt32;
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
                const EditorIDScope idScope3( pSelected );
                drawGizmo( session, *pSelected );
                drawParams( session, *pSelected );
                LatticeModifier* pLattice = LatticeModifier::findFrom( *pSelected );
                if ( pLattice != nullptr )
                    drawLatticePoints( session, *pLattice );
            }
        }
        _model.applyNestedRequest();
    }

    void MeshModifiersPanel::drawWarpExport( const MeshModifierStack& shown )
    {
        // 보이는 하위 스택을 워프 정의 파일로 쓴다 — World Warp 모디파이어가 그 파일을 가리키면 여러 메시가 한 워프를 함께 받는다.
        string& warpExportPath = _model.editWarpExportPath();
        (void)MeshModifiersPanelInternal::drawTextInput( SW_LOCKEY( "EdMeshModifiers", "WarpExportPath" ), warpExportPath, warpExportPath );
        EditorAutomationMarks::record( "meshmodifiers.nested.warppath" );
        bool bExport = false;
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( _model.canExportWarp( shown ) == false );
            bExport                               = EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdMeshModifiers", "ExportWarp" ) } );
        }
        EditorAutomationMarks::record( "meshmodifiers.nested.exportwarp" );
        if ( bExport )
            _model.exportWarp( shown );
    }

    optional<int32> MeshModifiersPanel::drawAddMenu( MeshModifierEditorSubsystem& session, MeshModifierStack& stack, const utf8* pMarkPrefix )
    {
        optional<int32> addedIndex{};
        const bool      bOpenMenu = EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdMeshModifiers", "AddModifier" ) } );
        MeshModifiersPanelInternal::recordMark( pMarkPrefix, "add" );
        if ( bOpenMenu )
            EditorInputGUI::openPopup( "##AddModifier" );
        const EditorPopupScope popupScope = EditorInputGUI::beginPopup( "##AddModifier" );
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
            const EditorMenuScope categoryMenu = EditorWidgets::beginMenu( listRegistration[index]->_pCategory );
            EditorAutomationMarks::recordFormat( "%#.category.%#", pMarkPrefix, category ); // BeginMenu 는 마지막 항목을 메뉴 머리로 되돌려 둔다
            if ( categoryMenu.isOpen() )
            {
                for ( size_t item = index; item < end; ++item )
                {
                    const bool bClicked = EditorWidgets::drawMenuItem( { listRegistration[item]->_pDisplayName } );
                    EditorAutomationMarks::recordFormat( "%#.item.%#", pMarkPrefix, listRegistration[item]->_pID );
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
        const EditorIDScope idScope( pModifier );
        string              name = pModifier->getName();
        if ( MeshModifiersPanelInternal::drawTextInput( SW_LOCKEY( "EdMeshModifiers", "Name" ), name, name ) )
        {
            recordEdit( session );
            pModifier->setName( name );
        }
        finishItem();
        ImGui::TextDisabled( "%s", pModifier->getTypeID().c_str() );
        if ( pModifier->supportsGPU() == false )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdMeshModifiers", "CPUOnly" ) );
        }

        drawGizmo( session, *pModifier );
        drawParams( session, *pModifier );
        LatticeModifier* pLattice = LatticeModifier::findFrom( *pModifier );
        if ( pLattice != nullptr )
            drawLatticePoints( session, *pLattice );
        DeformableModifier* pDeformable = DeformableModifier::findFrom( *pModifier );
        if ( pDeformable != nullptr )
            drawNestedStack( session, *pDeformable );
    }

    void MeshModifiersPanel::drawGizmo( MeshModifierEditorSubsystem& session, MeshModifier& modifier )
    {
        MeshModifierGizmo& gizmo  = modifier.getGizmo();
        float3             center = gizmo._center;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdMeshModifiers", "Center" ) );
        if ( EditorWidgets::dragFloat3( SW_WIDGET_ID( "##Center" ), &center._x, 0.01f ) )
        {
            recordEdit( session );
            gizmo._center = center;
        }
        finishItem();
        float3 rotation = gizmo._rotationDegree;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdMeshModifiers", "Rotation" ) );
        if ( EditorWidgets::dragFloat3( SW_WIDGET_ID( "##Rotation" ), &rotation._x, 0.5f ) )
        {
            recordEdit( session );
            gizmo._rotationDegree = rotation;
        }
        finishItem();
        uint32 axis = gizmo._axisIndex;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdMeshModifiers", "Axis" ) );
        if ( MeshModifiersPanelInternal::drawAxisCombo( SW_WIDGET_ID( "##Axis" ), axis ) )
        {
            session.applyEdit( [&]
            { gizmo._axisIndex = axis; } );
        }
        bool bWorldSpace = modifier.isWorldSpace();
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdMeshModifiers", "WorldSpace" ), &bWorldSpace } ) )
        {
            session.applyEdit( [&]
            { modifier.setWorldSpace( bWorldSpace ); } );
        }
        if ( modifier.isWorldSpace() )
        {
            string reference = modifier.getSpaceReference();
            if ( MeshModifiersPanelInternal::drawTextInput( SW_LOCKEY( "EdMeshModifiers", "SpaceReference" ), reference, reference ) )
            {
                recordEdit( session );
                modifier.setSpaceReference( reference );
            }
            finishItem();
        }
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdMeshModifiers", "FitBounds" ) } ) )
        {
            session.applyEdit( [&]
            { modifier.fitToBounds( session.getSourceBounds() ); } );
        }
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdMeshModifiers", "ResetParams" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdMeshModifiers", "ResetParams" ) } ) )
        {
            session.applyEdit( [&]
            { modifier.resetParams(); } );
        }
    }

    void MeshModifiersPanel::drawParams( MeshModifierEditorSubsystem& session, MeshModifier& modifier )
    {
        const vector<MeshModifierParamDef>& listDef = modifier.getParamDefs();
        vector<string>                      listGroup;
        MeshModifierParamEdit::makeGroupOrder( listDef, listGroup );
        for ( const string& group : listGroup )
        {
            // 구역 없는 매개변수는 머리 없이 맨 위에 둔다(구역을 하나도 선언하지 않은 모디파이어는 예전 모양 그대로다)
            if ( group.empty() == false )
            {
                const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, group.c_str(), EditorTreeNodeFlags::DefaultOpen } );
                if ( section.isOpen() == false )
                    continue;
            }
            for ( uint32 paramIndex = 0; paramIndex < modifier.getParamCount(); ++paramIndex )
            {
                if ( MeshModifierParamEdit::isInGroup( listDef[paramIndex], group ) )
                    drawParam( session, modifier, paramIndex );
            }
        }
    }

    // 길이를 나누지 않는다: 매개변수 종류마다 짧은 경우(입력칸 하나 + 값 쓰기 + 툴팁)를 늘어놓은 switch 디스패처다. 긴 경우(곡선 · 참조 · 숫자 목록)는 이미 따로 뺐고,
    // 남은 경우를 더 가르면 같은 모양의 함수가 종류 수만큼 생겨 새 종류를 더할 때 고칠 곳이 둘이 된다.
    void MeshModifiersPanel::drawParam( MeshModifierEditorSubsystem& session, MeshModifier& modifier, uint32 paramIndex )
    {
        const MeshModifierParamDef& def = modifier.getParamDefs()[paramIndex];
        const EditorIDScope         idScope( static_cast<int32>( paramIndex ) );
        switch ( def._kind )
        {
            case MeshModifierParamKind::Float:
            {
                float32      value  = modifier.getFloat( paramIndex );
                const string format = MeshModifiersPanelInternal::makeFormat( "%.3f", def._pUnit );
                EditorWidgets::drawPropertyRowLabel( def._pName );
                if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##value" ), &value, MathUtil::max( ( def._range._max - def._range._min ) * 0.001f, 0.0001f ), def._range._min, def._range._max,
                                               format.c_str() ) )
                {
                    recordEdit( session );
                    modifier.setScalar( paramIndex, value );
                    modifier.onParamsChanged();
                }
                finishItem();
                MeshModifiersPanelInternal::drawItemTooltip( def._pTooltip );
                break;
            }
            case MeshModifierParamKind::Int:
            {
                int32        value  = modifier.getInt( paramIndex );
                const string format = MeshModifiersPanelInternal::makeFormat( "%d", def._pUnit );
                EditorWidgets::drawPropertyRowLabel( def._pName );
                if ( EditorWidgets::dragInt( SW_WIDGET_ID( "##value" ), &value, 0.1f, static_cast<int32>( def._range._min ), static_cast<int32>( def._range._max ), format.c_str() ) )
                {
                    recordEdit( session );
                    modifier.setScalar( paramIndex, static_cast<float32>( value ) );
                    modifier.onParamsChanged();
                }
                finishItem();
                MeshModifiersPanelInternal::drawItemTooltip( def._pTooltip );
                break;
            }
            case MeshModifierParamKind::Bool:
            {
                bool bValue = modifier.getBool( paramIndex );
                if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, def._pName, &bValue } ) )
                {
                    session.applyEdit( [&]
                    {
                        modifier.setScalar( paramIndex, bValue ? 1.0f : 0.0f );
                        modifier.onParamsChanged();
                    } );
                }
                MeshModifiersPanelInternal::drawItemTooltip( def._pTooltip );
                break;
            }
            case MeshModifierParamKind::Axis:
            {
                uint32 axis = static_cast<uint32>( modifier.getAxisIndex( paramIndex ) );
                EditorWidgets::drawPropertyRowLabel( def._pName );
                if ( MeshModifiersPanelInternal::drawAxisCombo( SW_WIDGET_ID( "##value" ), axis ) )
                {
                    session.applyEdit( [&]
                    {
                        modifier.setScalar( paramIndex, static_cast<float32>( axis ) );
                        modifier.onParamsChanged();
                    } );
                }
                MeshModifiersPanelInternal::drawItemTooltip( def._pTooltip );
                break;
            }
            case MeshModifierParamKind::Vector3:
            {
                float3       value  = modifier.getVector3( paramIndex );
                const string format = MeshModifiersPanelInternal::makeFormat( "%.3f", def._pUnit );
                EditorWidgets::drawPropertyRowLabel( def._pName );
                if ( EditorWidgets::dragFloat3( SW_WIDGET_ID( "##value" ), &value._x, 0.01f, def._range._min, def._range._max, format.c_str() ) )
                {
                    recordEdit( session );
                    modifier.setVector3( paramIndex, value );
                    modifier.onParamsChanged();
                }
                finishItem();
                MeshModifiersPanelInternal::drawItemTooltip( def._pTooltip );
                break;
            }
            case MeshModifierParamKind::Curve:
            {
                drawCurveParam( session, modifier, paramIndex );
                break;
            }
            case MeshModifierParamKind::Reference:
            {
                drawReferenceParam( session, modifier, paramIndex );
                break;
            }
            case MeshModifierParamKind::AssetPath:
            {
                // 콘텐츠 브라우저 끌어놓기 · 지우기 · 찾아보기는 에디터 공용 슬롯이 맡는다. 바뀌는 순간이 한 번이라 바로 기록한다
                string text = modifier.getText( paramIndex );
                if ( EditorWidgets::drawAssetSlot( def._pName, text, def._pAssetFilterHint ) )
                {
                    session.applyEdit( [&]
                    {
                        modifier.setText( paramIndex, text );
                        modifier.onParamsChanged();
                    } );
                }
                MeshModifiersPanelInternal::drawItemTooltip( def._pTooltip != nullptr ? def._pTooltip : def._pHint );
                break;
            }
            case MeshModifierParamKind::NumberList:
            {
                drawNumberListParam( session, modifier, paramIndex );
                break;
            }
            case MeshModifierParamKind::CurveList:
            {
                drawCurveListParam( session, modifier, paramIndex );
                break;
            }
            case MeshModifierParamKind::ReferenceList:
            {
                drawReferenceListParam( session, modifier, paramIndex );
                break;
            }
        }
        MeshModifiersPanelInternal::recordMark( "meshmodifiers.param", string_view( def._pName ) ); // 스칼라 · 벡터 칸은 입력칸 자신이다
    }

    void MeshModifiersPanel::drawCurveParam( MeshModifierEditorSubsystem& session, MeshModifier& modifier, uint32 paramIndex )
    {
        const MeshModifierParamDef& def = modifier.getParamDefs()[paramIndex];
        ImGui::TextUnformatted( def._pName );
        MeshModifiersPanelInternal::drawItemTooltip( def._pTooltip );
        drawCurveField( session, modifier, paramIndex, constant::invalid_index::kInt32, modifier.getParamValue( paramIndex )._curve );
    }

    void MeshModifiersPanel::drawCurveField( MeshModifierEditorSubsystem& session, MeshModifier& modifier, uint32 paramIndex, int32 itemIndex, const FloatCurve& curve )
    {
        const MeshModifierParamDef& def = modifier.getParamDefs()[paramIndex];
        // 매개변수의 곡선은 편집기와 같은 FloatCurve(보간 · 접선 포함)라 그대로 넘기고 그대로 받는다
        const bool bOpen = EditorCurveEditorState::drawPreview( "##CurvePreview", curve, ImGui::GetFrameHeight() * 2.0f );
        if ( itemIndex < 0 )
            EditorAutomationMarks::record( "meshmodifiers.curve" );
        else
            MeshModifiersPanelInternal::recordMark( "meshmodifiers.curve", static_cast<size_t>( itemIndex ) );
        if ( bOpen )
        {
            _curveState          = EditorCurveEditorState{};
            _curveState._working = curve;
            _model.openCurvePopup( modifier, paramIndex, itemIndex );
            EditorInputGUI::openPopup( "##CurveEditor" );
        }
        MeshModifiersPanelInternal::drawItemTooltip( SW_LOCKEY( "EdMeshModifiers", "CurveEditHint" ) );

        EditorChrome::setNextWindowExtent( EditorTextExtent::ofText( 75.0f, 17.0f ), EditorSizeCond::Appearing );
        const EditorPopupScope popupScope = EditorInputGUI::beginPopup( "##CurveEditor", ImGuiWindowFlags_NoScrollbar );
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
                    value._listCurve[static_cast<size_t>( itemIndex )] = _curveState._working;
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
        MeshModifiersPanelInternal::drawItemTooltip( def._pTooltip );
        if ( def._pHint != nullptr )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "(%s)", def._pHint );
        }

        MeshModifierParamValue value = modifier.getParamValue( paramIndex );
        const size_t           limit = def.getListLimit();
        MeshModifierListAction action{};
        for ( size_t item = 0; item < value._listCurve.size(); ++item )
        {
            const EditorIDScope idScope( static_cast<int32>( item ) );
            ImGui::Text( "#%d", static_cast<int32>( item ) );
            ImGui::SameLine();
            MeshModifiersPanelInternal::drawItemButtons( item, action );
            drawCurveField( session, modifier, paramIndex, static_cast<int32>( item ), value._listCurve[item] );
        }
        bool bAddItem = false;
        if ( value._listCurve.size() < limit )
        {
            bAddItem = EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdMeshModifiers", "AddItem" ) } );
            EditorAutomationMarks::record( "meshmodifiers.curveList.add" );
        }
        if ( bAddItem )
        {
            // 새 항목은 선형 0 → 1 곡선으로 시작한다(모양 곡선의 기본과 같다)
            FloatCurve curve{};
            (void)curve.addKey( 0.0f, 0.0f, CurveInterpolation::Linear );
            (void)curve.addKey( 1.0f, 1.0f, CurveInterpolation::Linear );
            for ( FloatCurveKey& key : curve._listKey )
            {
                key._bAutoTangent = false;
            }
            value._listCurve.push_back( curve );
            action._kind = MeshModifierListActionKind::Added;
        }
        if ( MeshModifierParamEdit::applyListAction( action, value._listCurve, limit ) )
        {
            _model.closeCurvePopup(); // 항목 번호가 바뀌었으니 열린 곡선 팝업은 닫는다
            session.applyEdit( [&]
            {
                modifier.setParamValue( paramIndex, value );
                modifier.onParamsChanged();
            } );
        }
    }

    bool MeshModifiersPanel::drawNumberCell( MeshModifierEditorSubsystem& session, const MeshModifierParamDef& def, bool bHasColumns, uint32 column, float32* pValue )
    {
        bool                             bChanged = false;
        const MeshModifierListColumnKind kind     = bHasColumns ? def._pColumn[column]._kind : MeshModifierListColumnKind::Float;
        switch ( kind )
        {
            case MeshModifierListColumnKind::Float:
            {
                if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##Value" ), pValue, 0.01f, def._range._min, def._range._max, "%.3f" ) )
                {
                    recordEdit( session );
                    bChanged = true;
                }
                finishItem();
                break;
            }
            case MeshModifierListColumnKind::Int:
            {
                int32 value = MathUtil::roundToInt<int32>( *pValue );
                if ( EditorWidgets::dragInt( SW_WIDGET_ID( "##Value" ), &value, 0.1f, static_cast<int32>( def._range._min ), static_cast<int32>( def._range._max ) ) )
                {
                    recordEdit( session );
                    *pValue  = static_cast<float32>( value );
                    bChanged = true;
                }
                finishItem();
                break;
            }
            case MeshModifierListColumnKind::Combo:
            {
                const int32 itemCount = static_cast<int32>( MeshModifierParamEdit::getComboItemCount( def._pColumn[column]._pComboItems ) );
                int32       item      = MathUtil::clamp( MathUtil::roundToInt<int32>( *pValue ), 0, MathUtil::max( itemCount - 1, 0 ) );
                if ( EditorWidgets::combo( SW_WIDGET_ID( "##Value" ), &item, def._pColumn[column]._pComboItems ) )
                {
                    session.recordUndo();
                    *pValue  = static_cast<float32>( item );
                    bChanged = true;
                }
                break;
            }
            case MeshModifierListColumnKind::Vector3:
            {
                if ( EditorWidgets::dragFloat3( SW_WIDGET_ID( "##Value" ), pValue, 0.01f, def._range._min, def._range._max, "%.3f" ) )
                {
                    recordEdit( session );
                    bChanged = true;
                }
                finishItem();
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
        Internal::drawItemTooltip( def._pTooltip );
        if ( def._pHint != nullptr )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "(%s)", def._pHint );
        }

        vector<float32>                     listNumber  = modifier.getNumberList( paramIndex );
        const uint32                        stride      = MathUtil::max<uint32>( def._stride, 1 );
        const bool                          bHasColumns = MeshModifierParamEdit::isColumnLayoutValid( def );
        const uint32                        columnCount = bHasColumns ? def._columnCount : stride;
        const size_t                        rowCount    = MeshModifierParamEdit::getRowCount( listNumber, stride );
        bool                                bChanged    = false;
        optional<Internal::NumberRowAction> rowAction;
        const ImGuiTableFlags               tableFlags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp;
        vector<EditorTableColumn>           listTableColumn;
        listTableColumn.reserve( columnCount + 2 );
        listTableColumn.push_back( EditorTableColumn{ "#", ImGuiTableColumnFlags_WidthFixed } );
        for ( uint32 column = 0; column < columnCount; ++column )
        {
            const utf8* pColumnName = bHasColumns ? def._pColumn[column]._pName : Internal::getGenericColumnName( column );
            const bool  bWide       = bHasColumns && def._pColumn[column]._kind == MeshModifierListColumnKind::Vector3;
            listTableColumn.push_back( EditorTableColumn{ pColumnName != nullptr ? pColumnName : "", ImGuiTableColumnFlags_WidthStretch, bWide ? 3.0f : 1.0f } );
        }
        listTableColumn.push_back( EditorTableColumn{ "##Actions", ImGuiTableColumnFlags_WidthFixed } );
        if ( rowCount > 0 )
            if ( const EditorTableScope table = EditorWidgets::beginHeaderTable( "##Rows", listTableColumn, tableFlags, ImVec2{ 0.0f, 0.0f } ) )
            {

                for ( size_t row = 0; row < rowCount; ++row )
                {
                    ImGui::TableNextRow();
                    const EditorIDScope idScope( static_cast<int32>( row ) );
                    ImGui::TableNextColumn();
                    ImGui::Text( "%d", static_cast<int32>( row ) );
                    size_t element = row * stride;
                    for ( uint32 column = 0; column < columnCount; ++column )
                    {
                        ImGui::TableNextColumn();
                        {
                            const EditorIDScope idScope2( static_cast<int32>( column ) );
                            ImGui::SetNextItemWidth( -1.0f );
                            bChanged |= drawNumberCell( session, def, bHasColumns, column, &listNumber[element] );
                        }
                        element += bHasColumns ? MeshModifierParamEdit::getColumnWidth( def._pColumn[column] ) : 1;
                    }

                    ImGui::TableNextColumn();
                    Internal::drawNumberRowButtons( row, rowAction );
                }
            }
        if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdMeshModifiers", "AddItem" ) } ) )
        {
            session.recordUndo();
            MeshModifierParamEdit::appendRow( listNumber, stride );
            bChanged = true;
        }

        // 표를 다 그린 뒤 행을 옮긴다(그리는 도중에 바꾸면 행 번호와 입력칸이 어긋난다). 범위는 방금 그린 행이라 맞다
        if ( rowAction.has_value() )
        {
            session.recordUndo();
            bChanged |= Internal::applyNumberRowAction( *rowAction, listNumber, stride );
        }
        if ( bChanged )
        {
            modifier.setNumberList( paramIndex, listNumber );
            modifier.onParamsChanged();
            session.markDirty();
        }
    }

    void MeshModifiersPanel::drawReferenceParam( MeshModifierEditorSubsystem& session, MeshModifier& modifier, uint32 paramIndex )
    {
        const MeshModifierParamDef& def     = modifier.getParamDefs()[paramIndex];
        const string&               current = modifier.getText( paramIndex );
        string                      picked  = current;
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
        MeshModifiersPanelInternal::drawItemTooltip( def._pTooltip );
        if ( def._pHint != nullptr )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "(%s)", def._pHint );
        }

        MeshModifierParamValue value   = modifier.getParamValue( paramIndex );
        const size_t           limit   = def.getListLimit();
        bool                   bChange = false;
        MeshModifierListAction action{};
        for ( size_t item = 0; item < value._listText.size(); ++item )
        {
            const EditorIDScope idScope( static_cast<int32>( item ) );
            ImGui::Text( "#%d", static_cast<int32>( item ) );
            ImGui::SameLine();
            MeshModifiersPanelInternal::drawItemButtons( item, action );
            const string                           current = value._listText[item];
            string                                 picked  = current;
            fixed_string<constant::buffer::kMax64> markKey;
            formatstring( markKey.data(), markKey.capacity(), "meshmodifiers.referenceList.%#", static_cast<uint32>( item ) );
            if ( MeshModifiersPanelInternal::drawReferencePicker( session, def, "##Item", current, picked, markKey.c_str() ) && string_view( picked ) != string_view( current ) )
            {
                value._listText[item] = picked;
                bChange               = true;
            }
        }
        bool bAddItem = false;
        if ( value._listText.size() < limit )
        {
            bAddItem = EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdMeshModifiers", "AddItem" ) } );
            EditorAutomationMarks::record( "meshmodifiers.referenceList.add" );
        }
        if ( bAddItem )
        {
            value._listText.push_back( string() ); // 빈 항목 - 고를 때까지 건너뛴다
            action._kind = MeshModifierListActionKind::Added;
        }
        if ( MeshModifierParamEdit::applyListAction( action, value._listText, limit ) || bChange )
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
        EditorWidgets::showTooltip( _model.findDescription( registration ) );
    }

    void MeshModifiersPanel::drawLatticePoints( MeshModifierEditorSubsystem& session, LatticeModifier& lattice )
    {
        // 뷰포트에서 점을 끄는 도구 모드 대신 패널 입력칸으로 제어점을 옮긴다 — 시각화가 고른 점을 강조해 보인다
        ImGui::SeparatorText( SW_LOCKEY( "EdMeshModifiers", "ControlPoints" ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdMeshModifiers", "ResetLattice" ) } ) )
        {
            session.applyEdit( [&]
            { lattice.resetToIdentity(); } );
        }
        // 고른 점 · 대칭은 세션 상태다 — 뷰포트에서 점을 고르면 이 칸이 따라가고, 대칭 설정은 뷰포트 끌기에도 걸린다
        bool bMirror = session.isMirrorEditing();
        EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdMeshModifiers", "Mirror" ) ) );
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdMeshModifiers", "Mirror" ), &bMirror } ) )
            session.setMirrorEditing( bMirror );
        if ( session.isMirrorEditing() )
        {
            ImGui::SameLine();
            uint32 axis = session.getMirrorAxis();
            EditorChrome::setNextItemWidthColumns( 8.0f );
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
        if ( EditorWidgets::dragFloat3( SW_WIDGET_ID( "##PointPosition" ), &position._x, 0.005f ) )
        {
            recordEdit( session );
            session.setSelectedControlPoint( selected );
            const float3        delta = position - lattice.getControlPoint( selected );
            const vector<int32> listIndex{ selected };
            lattice.moveControlPoints( listIndex, delta, session.isMirrorEditing(), session.getMirrorAxis() );
        }
        finishItem();
    }

    void MeshModifiersPanel::drawFooter( MeshModifierEditorSubsystem& session )
    {
        MeshModifierStack& stack      = session.getStack();
        bool               bRecompute = stack.isRecomputingNormals();
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdMeshModifiers", "RecomputeNormals" ), &bRecompute } ) )
        {
            session.applyEdit( [&]
            { stack.setRecomputingNormals( bRecompute ); } );
        }
        // 셰이딩 미리보기 - 켜진 모디파이어가 모두 GPU 표에 있으면 GPU 모프로, 아니면 CPU 결과 정점으로 셰이딩해 보인다. CPU 로 내려가면 무엇 때문인지 알린다
        bool bShadedPreview = session.isShadedPreviewEnabled();
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdMeshModifiers", "ShadedPreview" ), &bShadedPreview } ) )
            session.setShadedPreviewEnabled( bShadedPreview );
        EditorAutomationMarks::record( "meshmodifiers.shadedPreview" );
        MeshModifiersPanelInternal::drawItemTooltip( SW_LOCKEY( "EdMeshModifiers", "ShadedPreviewTooltip" ) );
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
        if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##PreviewTime" ), &time, 0.01f, 0.0f, MeshModifierEditorSubsystem::kMaxPreviewTimeSeconds.toSecondsFloat32() ) )
            session.setPreviewTime( time );
        // 재생하면 시간만 바뀌는 애니메이션 모디파이어(Waving · Ripple · Vertex Anim …)가 칸을 끌지 않아도 움직인다
        bool bPlaying = session.isPreviewPlaying();
        EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdMeshModifiers", "PlayPreviewTime" ) ) );
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdMeshModifiers", "PlayPreviewTime" ), &bPlaying } ) )
            session.setPreviewPlaying( bPlaying );
        EditorAutomationMarks::record( "meshmodifiers.playPreviewTime" );

        drawUndoRedoButtons( "meshmodifiers" );

        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Save" ), SW_LOCKEY( "EdMeshModifiers", "SaveStack" ) ) } ) )
            (void)saveDocumentAndClearDirty(); // 저장 경로는 하나다(`saveDocument` → `saveSidecar`) — 실패는 saveSidecar 가 알린다
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdMeshModifiers", "ReloadStack" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdMeshModifiers", "ReloadStack" ) } ) )
        {
            session.recordUndo();
            if ( session.loadSidecar() == false )
                SW_LOG_WARNING_ID( "MeshModifiersPanel.NoMeshModifierStack", "No mesh modifier stack next to %#", session.getMeshPath().c_str() );
        }
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdMeshModifiers", "Bake" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdMeshModifiers", "Bake" ) } ) )
        {
            string bakedPath;
            (void)session.bake( &bakedPath ); // 성공 · 실패 모두 bake 가 알린다
        }
    }

    void MeshModifiersPanel::recordEdit( MeshModifierEditorSubsystem& session )
    {
        _model.recordEdit( session, ImGui::IsItemActive() );
    }

    void MeshModifiersPanel::finishItem()
    {
        if ( ImGui::IsItemDeactivated() )
            _model.finishEdit();
    }

    SW_EDITOR_PANEL( MeshModifiersPanel, MeshModifiersPanel::kPanelID, EditorPanelCategory::Custom, 9010 );
} // namespace sw::editor
