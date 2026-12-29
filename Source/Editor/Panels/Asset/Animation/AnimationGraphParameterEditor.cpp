#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"

#include "Editor/Panels/Asset/Animation/AnimationGraphPanel.h"
#include "Editor/Panels/Asset/Animation/Model/AnimationGraphEditModel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Animation/Graph/AnimationGraphAsset.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <imgui.h>

// shortcut: 이 탭의 글은 아직 현지화 키(SW_LOCKEY)가 아니다. 키를 더하면 원문 · ko 표를 --gather-text 로 다시 지어야 해서, 빌드한 App 으로 수집을 돌릴 때 함께 옮긴다.
namespace sw::editor
{
    namespace
    {
        struct AnimationGraphParameterEditorInternal
        {
            static constexpr AnimationParameterType kArrType[] = { AnimationParameterType::Float, AnimationParameterType::Bool, AnimationParameterType::Trigger };

            /** @brief 기본값 칸의 끌기 속도(값 / 픽셀)입니다. 전이 비교값 칸과 같다. */
            static constexpr float32 kDefaultDragSpeed = 0.05f;
            /** @brief 켜진 불 · 꺼진 불의 값입니다(불 파라미터는 0 · 1 이다). */
            static constexpr float32 kBoolOn  = 1.0f;
            static constexpr float32 kBoolOff = 0.0f;
            /** @brief 이름 · 기본값 열의 늘어남 가중치입니다(이름이 더 넓다). */
            static constexpr float32 kNameColumnWeight    = 3.0f;
            static constexpr float32 kDefaultColumnWeight = 2.0f;

            static bool isAcceptedType( AnimationParameterType declared, AnimationParameterType type, AnimationParameterType otherType )
            {
                return declared == type || declared == otherType;
            }
        };
    } // namespace

    bool AnimationGraphPanel::ParameterEditor::draw( AnimationGraphAsset& inoutGraph, const DocumentEditRecorder& recorder )
    {
        bool bEdited = false;
        // 종류마다 더하기 단추 하나(유니티 Parameters 탭의 + 메뉴). 새 이름은 겹치지 않게 모델이 짓는다.
        for ( const AnimationParameterType type : AnimationGraphParameterEditorInternal::kArrType )
        {
            fixed_string<constant::buffer::kMax32> label;
            formatstring( label, "Add %#", EnumNameCache::getEnumName( type ) );
            const EditorWidgets::ButtonDesc addDesc{ EditorButtonType::SmallText, label.c_str() };
            const bool                      bAdd = type != AnimationParameterType::Float ? EditorWidgets::drawInlineButton( addDesc ) : EditorWidgets::drawButton( addDesc ); // 첫 단추는 새 줄에서 시작한다
            if ( bAdd )
            {
                AnimationGraphEditModel::addParameter( inoutGraph, recorder, type );
                bEdited = true;
            }
            EditorAutomationTags::recordFormat( "animationGraph.parameter.add.%#", EnumNameCache::getEnumName( type ) );
        }
        if ( inoutGraph._listParameter.empty() )
        {
            EditorWidgets::drawEmptyHint( "No parameters yet. Transition conditions, layer weights and montage branches pick their parameter from this list." );
            return bEdited;
        }

        hashed_string removeName{};
        AnimationGraphEditModel::collectParameterUseCounts( inoutGraph, _useCount );
        if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##parameters",
                                                                              {
                                                                                  EditorWidgets::TableColumn::stretch( "Name", AnimationGraphParameterEditorInternal::kNameColumnWeight ),
                                                                                  {    "Type", ImGuiTableColumnFlags_WidthFixed},
                                                                                  EditorWidgets::TableColumn::stretch( "Default", AnimationGraphParameterEditorInternal::kDefaultColumnWeight ),
                                                                                  {    "Uses", ImGuiTableColumnFlags_WidthFixed},
                                                                                  {"##remove", ImGuiTableColumnFlags_WidthFixed},
        },
                                                                              ImGuiTableFlags_SizingStretchProp ) )
        {
            for ( size_t index = 0; index < inoutGraph._listParameter.size(); ++index )
            {
                // 사본으로 읽는다 — 이름 바꾸기 · 종류 바꾸기가 이 칸을 고친다.
                const AnimationParameterEntry entry = inoutGraph._listParameter[index];
                const ScopedEditorID          idScope( static_cast<int32>( index ) );
                ImGui::TableNextRow();

                // 이름: 치는 동안은 버퍼에 두고 칸을 떠날 때 한 번 바꾼다(쓰는 칸도 함께 따라간다).
                ImGui::TableNextColumn();
                string newName;
                if ( EditorWidgets::drawCommittedText( "##name", _nameDraft, entry._name.view(), newName ) )
                {
                    AnimationGraphEditModel::renameParameter( inoutGraph, recorder, entry._name, hashed_string( newName.c_str() ) );
                    bEdited = true;
                }
                EditorAutomationTags::recordFormat( "animationGraph.parameter.%#.name", static_cast<uint64>( index ) );

                ImGui::TableNextColumn();
                if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##type", EnumNameCache::getEnumName( entry._type ) ) )
                {
                    for ( const AnimationParameterType type : AnimationGraphParameterEditorInternal::kArrType )
                    {
                        if ( EditorWidgets::drawSelectable( { EnumNameCache::getEnumName( type ), type == entry._type } ) && type != entry._type )
                        {
                            AnimationGraphEditModel::setParameterType( inoutGraph, recorder, entry._name, type );
                            bEdited = true;
                        }
                        EditorAutomationTags::recordFormat( "animationGraph.parameter.%#.type.%#", static_cast<uint64>( index ), EnumNameCache::getEnumName( type ) );
                    }
                }
                EditorAutomationTags::recordFormat( "animationGraph.parameter.%#.type", static_cast<uint64>( index ) );

                // 기본값: 실수는 끄는 동안 칸에 바로 쓰고 놓을 때 한 번 알린다(전이 비교값 칸과 같은 꼴). 트리거는 늘 꺼진 채 시작한다.
                ImGui::TableNextColumn();
                if ( entry._type == AnimationParameterType::Float )
                {
                    EditorWidth::fill().applyToNextItem();
                    float32& value = inoutGraph._listParameter[index]._value;
                    (void)EditorWidgets::dragFloat( SW_WIDGET_ID( "##default" ), &value, AnimationGraphParameterEditorInternal::kDefaultDragSpeed );
                    if ( ImGui::IsItemDeactivatedAfterEdit() )
                    {
                        AnimationGraphEditModel::setParameterDefault( inoutGraph, recorder, entry._name, value );
                        bEdited = true;
                    }
                }
                else if ( entry._type == AnimationParameterType::Bool )
                {
                    bool bOn = entry._value != AnimationGraphParameterEditorInternal::kBoolOff;
                    if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, "##default", &bOn } ) )
                    {
                        AnimationGraphEditModel::setParameterDefault( inoutGraph, recorder, entry._name, bOn ? AnimationGraphParameterEditorInternal::kBoolOn : AnimationGraphParameterEditorInternal::kBoolOff );
                        bEdited = true;
                    }
                }
                else
                {
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextDisabled( "off" );
                }
                EditorAutomationTags::recordFormat( "animationGraph.parameter.%#.default", static_cast<uint64>( index ) );

                // 쓰임 수는 오른쪽 정렬한 숫자다. 쓰는 칸이 있는 파라미터는 지우지 못한다.
                ImGui::TableNextColumn();
                const auto                             foundCount = _useCount.find( entry._name );
                const uint32                           useCount   = foundCount != _useCount.end() ? foundCount->second : 0u;
                fixed_string<constant::buffer::kMax32> useText;
                formatstring( useText, "%#", useCount );
                ImGui::AlignTextToFramePadding();
                EditorChrome::alignNextRight( ImGui::CalcTextSize( useText.c_str() ).x );
                if ( useCount == 0 )
                    ImGui::TextDisabled( "%s", useText.c_str() );
                else
                    ImGui::TextUnformatted( useText.c_str() );

                ImGui::TableNextColumn();
                fixed_string<constant::buffer::kMax128> disabledReason;
                if ( useCount > 0 ) // 쓰는 칸이 있을 때만 이유 글을 짓는다
                    formatstring( disabledReason, "Used by %# field(s). Pick another parameter there before removing this one.", useCount );
                EditorWidgets::ButtonDesc removeDesc{ EditorButtonType::SmallText, "x" };
                removeDesc._pTooltip        = "Remove this parameter";
                removeDesc._pDisabledReason = useCount > 0 ? disabledReason.c_str() : nullptr;
                if ( EditorWidgets::drawButton( removeDesc ) )
                    removeName = entry._name;
                EditorAutomationTags::recordFormat( "animationGraph.parameter.%#.remove", static_cast<uint64>( index ) );
            }
        }
        if ( removeName.empty() == false )
        {
            AnimationGraphEditModel::removeParameter( inoutGraph, recorder, removeName );
            bEdited = true;
        }
        return bEdited;
    }

    bool AnimationGraphPanel::ParameterEditor::drawPicker( const utf8* pID, const utf8* pMark, const AnimationGraphAsset& graph, hashed_string& inoutName, const AnimationParameterType type,
                                                           const AnimationParameterType otherType, const bool bAllowNone )
    {
        const AnimationParameterEntry*          pCurrent  = graph.findParameter( inoutName );
        const bool                              bDeclared = pCurrent != nullptr && AnimationGraphParameterEditorInternal::isAcceptedType( pCurrent->_type, type, otherType );
        fixed_string<constant::buffer::kMax128> preview;
        if ( inoutName.empty() )
            formatstring( preview, "(none)" );
        else
            formatstring( preview, bDeclared ? "%#" : "%# (undeclared)", inoutName.c_str() );

        bool bChanged = false;
        EditorWidth::fill().applyToNextItem();
        const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( pID, preview.c_str() );
        EditorAutomationTags::record( pMark );
        if ( combo.isOpen() == false )
            return false;
        if ( bAllowNone )
        {
            if ( EditorWidgets::drawSelectable( { "(none)", inoutName.empty() } ) && inoutName.empty() == false )
            {
                inoutName = hashed_string{};
                bChanged  = true;
            }
            EditorAutomationTags::recordFormat( "%#.none", pMark );
        }
        bool bAnyListed = false;
        for ( const AnimationParameterEntry& entry : graph._listParameter )
        {
            if ( AnimationGraphParameterEditorInternal::isAcceptedType( entry._type, type, otherType ) == false )
                continue;
            bAnyListed = true;
            if ( EditorWidgets::drawSelectable( { entry._name.c_str(), entry._name == inoutName } ) && entry._name != inoutName )
            {
                inoutName = entry._name;
                bChanged  = true;
            }
            EditorAutomationTags::recordFormat( "%#.%#", pMark, entry._name.c_str() );
        }
        if ( bAnyListed == false )
        {
            fixed_string<constant::buffer::kMax128> hint;
            formatstring( hint, "No %# parameter. Add one in the Parameters tab.", EnumNameCache::getEnumName( type ) );
            EditorWidgets::drawEmptyHint( hint.c_str() );
        }
        return bChanged;
    }
} // namespace sw::editor
