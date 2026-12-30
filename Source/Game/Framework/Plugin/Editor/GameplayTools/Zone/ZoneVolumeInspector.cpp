/**
 * @file ZoneVolumeInspector.cpp
 * @brief 지역 볼륨의 인스펙터 구역 — 프리셋(프로필 · 변형)에서 물려받은 모듈과 이 자리가 바꾼 모듈을 가르고, 바꾼 것마다 되돌리기를 둡니다. 값과 쓰기는 `ZoneVolumeEditModel` 이 맡는다.
 * @details 프리팹 덮어쓰기 화면과 같은 길이다: 줄마다 출처(물려받음 · 바꿈 · 통째로 바꿈 · 더함 · 뺌)를 흐린 글로 붙이고, 덮어쓴 모듈마다 되돌리기가 덮어쓰기 항목 하나를 지운다.
 *          매개변수는 합친 값을 칸으로 보인다 — 물려받은 값을 고치면 이 자리의 합치기 덮어쓰기가 되고, 이 자리가 적은 값은 표시와
 *          되돌리기(그 매개변수만 — 항목이 비면 항목째)를 단다. 통째로 바꾸기 · 빼기 항목과 칸 밖의 것(조건 · 경우)은 반사 칸에서 고친다.
 *          언리얼 Details 의 "Reset to default" 화살표 ·
 *          유니티 Prefab Overrides 창(굵은 글 · 파란 막대 · Revert)과 같은 자리다(기억). 강조색은 쓰지 않는다(상태는 글 — 앱 화면 규칙).
 */
#include "pch.h"

#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Panels/Level/Inspector/Model/ComponentInspectorSubsystem.h"
#include "Editor/Panels/Level/Inspector/Model/IComponentInspector.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Zone/Model/ZoneVolumeEditModel.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        /** @brief 지역 볼륨의 물려받은 · 바꾼 모듈 구역입니다(파일 머리말 참고). 줄은 그 프레임의 사본이고 쓰기는 게임 단계 요청이라, 그리는 동안 목록이 바뀌지 않는다. */
        class ZoneVolumeInspector final : public IComponentInspector
        {
        public:
            void drawSection( const EditorPropertyGridTarget& target ) override
            {
                ZoneVolumeEditModel::ViewState state;
                if ( ZoneVolumeEditModel::gather( target, state ) == false )
                    return;
                ImGui::SeparatorText( SW_LOCKEY( "EdSection", "ZoneBehaviors" ) );
                if ( state._bHasProfile == false )
                {
                    EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorTip", "ZoneNoProfile" ) );
                    return;
                }
                if ( state._bOverridesValid == false )
                    EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorTip", "ZoneOverridesInvalid" ) );
                for ( const ZoneVolumeEditModel::BehaviorRow& row : state._listBehavior )
                {
                    drawBehavior( target, row );
                }
            }

        private:
            static void drawBehavior( const EditorPropertyGridTarget& target, const ZoneVolumeEditModel::BehaviorRow& row )
            {
                const bool           bOverridden = row._origin != ZoneBehaviorOrigin::Inherited;
                const ScopedEditorID idScope( row._name.c_str() );
                // 이 자리가 바꾼 모듈은 펼친 채 연다 — 바꾼 것을 먼저 보인다(프리팹 덮어쓰기 화면의 "바뀐 것만" 과 같은 뜻).
                const EditorTreeNodeFlags               flags = bOverridden ? EditorTreeNodeFlags::SpanAvailWidth | EditorTreeNodeFlags::DefaultOpen : EditorTreeNodeFlags::SpanAvailWidth;
                fixed_string<constant::buffer::kMax128> label;
                formatstring( label, "%#  %#", row._name.c_str(), row._type.c_str() );
                const ScopedEditorTreeNode node = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Node, label.c_str(), flags, "##module" } );
                ImGui::SameLine();
                ImGui::TextDisabled( "%s", LocalizedText::findEnum( row._origin ) );
                if ( bOverridden )
                {
                    ImGui::SameLine();
                    if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdButton", "ZoneRevert" ) } ) )
                        ZoneVolumeEditModel::requestRevertBehavior( target, row._name );
                    EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "ZoneRevert" ) );
                }
                if ( node.isOpen() )
                    drawParams( target, row );
            }

            /** @brief 모듈 하나의 매개변수(합친 값)를 칸으로 그립니다. 이 자리가 적은 값은 표시(*)와 되돌리기, 물려받은 값은 흐린 이름표입니다. 고칠 수 없는 모듈은 읽기 전용 글로 둔다. */
            static void drawParams( const EditorPropertyGridTarget& target, const ZoneVolumeEditModel::BehaviorRow& row )
            {
                const utf8*   pRevertLabel = SW_LOCKEY( "EdButton", "ZoneRevert" );
                const float32 revertWidth  = ImGui::CalcTextSize( pRevertLabel ).x + ImGui::GetStyle().FramePadding.x * 2.0f + ImGui::GetStyle().ItemSpacing.x;
                for ( const ZoneVolumeEditModel::ParamRow& param : row._listParam )
                {
                    const ScopedEditorID idScope( param._name.c_str() );
                    if ( row._bParamEditable == false )
                    {
                        ImGui::TextDisabled( "    %s = %s", param._name.c_str(), param._value.c_str() );
                        continue;
                    }
                    ImGui::TextUnformatted( param._bOwn ? "*" : " " ); // 이 자리가 적은 값 — 글 표시(강조색 없음, 앱 화면 규칙)
                    ImGui::SameLine();
                    StringBuilder<constant::buffer::kMax128> label;
                    label.appendFormat( "%###value", param._name.c_str() );
                    string value = param._value;
                    if ( EditorWidgets::drawTextField( label.c_str(), value, EditorWidth::fillLeaving( param._bRevertable ? revertWidth : 0.0f ) ) && value != param._value )
                        ZoneVolumeEditModel::requestOverrideParam( target, row._name, param._name, value );
                    if ( param._bRevertable )
                    {
                        ImGui::SameLine();
                        if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, pRevertLabel } ) )
                            ZoneVolumeEditModel::requestRevertParam( target, row._name, param._name );
                        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "ZoneRevertParam" ) );
                    }
                }
                if ( row._condition.empty() == false )
                {
                    fixed_string<constant::buffer::kMax256> text;
                    formatstring( text, "%# %#", SW_LOCKEY( "EdLabel", "ZoneCondition" ), row._condition );
                    EditorWidgets::drawEmptyHint( text.c_str() );
                }
            }
        };
    } // namespace

    SW_EDITOR_REGISTER( EditorInspectorRegistration, ZoneVolumeInspector, { "ZoneVolumeComponent", 0 }, &ZoneVolumeEditModel::getZoneVolumeComponentType,
                        &EditorExtensionRegistration::makeExtension<ZoneVolumeInspector> );
} // namespace sw::editor
