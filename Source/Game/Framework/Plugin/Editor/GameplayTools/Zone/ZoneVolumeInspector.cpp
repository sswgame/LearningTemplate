/**
 * @file ZoneVolumeInspector.cpp
 * @brief 지역 볼륨의 인스펙터 구역 — 프리셋(프로필 · 변형)에서 물려받은 모듈과 이 자리가 바꾼 모듈을 가르고, 바꾼 것마다 되돌리기를 둡니다.
 * @details 프리팹 덮어쓰기 화면과 같은 길이다: 줄마다 출처(물려받음 · 바꿈 · 통째로 바꿈 · 더함 · 뺌)를 흐린 글로 붙이고, 덮어쓴 모듈마다 되돌리기가 덮어쓰기 항목 하나를 지운다
 *          (되돌리기 기록 · 씬 dirty 는 `PropertyGridObjectEdit`, 쓰기는 게임 단계 요청 `InspectorComponentEditModel::requestComponentEdit` 하나). 매개변수는 합친 값을 칸으로 보인다 — 물려받은 값을 고치면 이 자리의 합치기 덮어쓰기가 되고, 이 자리가 적은 값은 표시와
 *          되돌리기(그 매개변수만 — 항목이 비면 항목째, `ZoneBehaviorDef::revertOverrideParam`)를 단다. 통째로 바꾸기 · 빼기 항목과 칸 밖의 것(조건 · 경우)은 반사 칸에서 고친다.
 *          언리얼 Details 의 "Reset to default" 화살표 ·
 *          유니티 Prefab Overrides 창(굵은 글 · 파란 막대 · Revert)과 같은 자리다(기억). 강조색은 쓰지 않는다(상태는 글 — 앱 화면 규칙).
 */
#include "pch.h"

#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Editor/Base/Workspace/Undo/EditorTransaction.h"
#include "Editor/Panels/Level/Inspector/Model/ComponentInspectorSubsystem.h"
#include "Editor/Panels/Level/Inspector/Model/IComponentInspector.h"
#include "Editor/Panels/Level/Inspector/Model/InspectorComponentEditModel.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridObjectEdit.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Zone/ZoneBehaviorOrigin.h"
#include "Game/Framework/Runtime/Gameplay/Zone/ZoneVolumeComponent.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kZoneVolumeInspectorField{};
        template <>
        constexpr PrivateField<&ZoneVolumeComponent::_zoneProfile> kZoneVolumeInspectorField<struct ProfileReference>{};

        /** @brief 지역 볼륨의 물려받은 · 바꾼 모듈 구역입니다(파일 머리말 참고). 도우미는 이 클래스의 private 정적 멤버다(같은 .cpp 에 선언된 클래스). */
        class ZoneVolumeInspector final : public IComponentInspector
        {
        public:
            void drawSection( const EditorPropertyGridTarget& target ) override
            {
                const ZoneVolumeComponent* pVolume = static_cast<const ZoneVolumeComponent*>( InspectorComponentEditModel::findComponent( target ) ); // 이 형에 등록한 확장이다 — 읽기만 한다
                if ( pVolume == nullptr )
                    return;
                ImGui::SeparatorText( SW_LOCKEY( "EdSection", "ZoneBehaviors" ) );
                const shared_ptr<const ZoneProfile> pPreset = kZoneVolumeInspectorField<ProfileReference>.read( *pVolume ).load().snapshot();
                if ( pPreset == nullptr )
                {
                    EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorTip", "ZoneNoProfile" ) );
                    return;
                }
                ZoneProfile merged;
                if ( pVolume->composeProfile( merged ) == false )
                    EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorTip", "ZoneOverridesInvalid" ) );

                const vector<ZoneBehaviorDef>& listOverride = pVolume->getModuleOverrides();
                hashed_string                  revertName{};
                PendingParamEdit               paramEdit{};
                bool                           bParamEdited = false;
                // 줄마다 세 목록을 이름으로 찾으므로 그리기 한 번에 색인을 한 번 짓는다.
                const ModuleIndex mapPreset   = indexByName( pPreset->_listModule );
                const ModuleIndex mapMerged   = indexByName( merged._listModule );
                const ModuleIndex mapOverride = indexByName( listOverride );
                // 프리셋 순서대로(합친 결과의 순서), 이 자리가 더한 모듈은 끝에 — 뺀 모듈도 줄로 남겨 되돌릴 수 있게 한다.
                const auto drawRow = [&]( const hashed_string& name, bool bInPreset )
                {
                    const ZoneBehaviorDef*   pMerged   = findIndexed( mapMerged, name );
                    const ZoneBehaviorDef*   pOverride = findIndexed( mapOverride, name );
                    const ZoneBehaviorOrigin origin    = ZoneBehaviorOriginClassifier::classify( pOverride, bInPreset );
                    const ScopedEditorID     idScope( name.c_str() );
                    {
                        // 이 자리가 바꾼 모듈은 펼친 채 연다 — 바꾼 것을 먼저 보인다(프리팹 덮어쓰기 화면의 "바뀐 것만" 과 같은 뜻).
                        const EditorTreeNodeFlags               flags = pOverride != nullptr ? EditorTreeNodeFlags::SpanAvailWidth | EditorTreeNodeFlags::DefaultOpen : EditorTreeNodeFlags::SpanAvailWidth;
                        fixed_string<constant::buffer::kMax128> label;
                        formatstring( label, "%#  %#", name.c_str(), pMerged != nullptr ? pMerged->_type.c_str() : "" );
                        const ScopedEditorTreeNode node = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Node, label.c_str(), flags, "##module" } );
                        ImGui::SameLine();
                        ImGui::TextDisabled( "%s", LocalizedText::findEnum( origin ) );
                        if ( pOverride != nullptr )
                        {
                            ImGui::SameLine();
                            if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdButton", "ZoneRevert" ) } ) )
                                revertName = name;
                            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "ZoneRevert" ) );
                        }
                        if ( node.isOpen() && pMerged != nullptr )
                            drawParams( *pMerged, pOverride, bInPreset, paramEdit, bParamEdited );
                    }
                };
                for ( const ZoneBehaviorDef& presetModule : pPreset->_listModule )
                {
                    drawRow( presetModule._name, true );
                }
                for ( const ZoneBehaviorDef& over : listOverride )
                {
                    if ( findIndexed( mapPreset, over._name ) == nullptr )
                        drawRow( over._name, false );
                }
                // 쓰기는 요청 하나 — 게임 단계가 이 UI 프레임 뒤에 적용한다(그리는 동안 목록이 바뀌지 않는다).
                if ( revertName.empty() == false )
                    requestRevert( target, revertName );
                else if ( bParamEdited )
                    requestParamEdit( target, paramEdit );
            }

        private:
            /** @brief 모듈 이름 → 모듈입니다. */
            using ModuleIndex = unordered_map<hashed_string, const ZoneBehaviorDef*>;

            /** @brief 이름 색인입니다. 겹친 이름은 첫 모듈입니다. */
            static ModuleIndex indexByName( const vector<ZoneBehaviorDef>& listModule )
            {
                ModuleIndex mapModule;
                for ( const ZoneBehaviorDef& module : listModule )
                {
                    mapModule.emplace( module._name, &module );
                }
                return mapModule;
            }

            /** @brief 색인에서 @p name 의 모듈입니다. 없으면 nullptr 입니다. */
            static const ZoneBehaviorDef* findIndexed( const ModuleIndex& mapModule, const hashed_string& name )
            {
                const auto iter = mapModule.find( name );
                return iter != mapModule.end() ? iter->second : nullptr;
            }

            /** @brief 그리는 동안 모은 매개변수 편집 하나입니다 — 목록은 그리기가 끝난 뒤 바꾼다. */
            struct PendingParamEdit
            {
                hashed_string _module{};
                hashed_string _param{};
                string        _value{};
                bool          _bRevert{ false };
            };

            /** @brief 덮어쓰기 항목 @p name 지우기를 요청합니다(게임 단계가 되돌리기 기록과 함께 지운다 — `InspectorComponentEditModel::requestComponentEdit`). */
            static void requestRevert( const EditorPropertyGridTarget& target, const hashed_string& name )
            {
                InspectorComponentEditModel::requestComponentEdit( target, SW_DELEGATE_LAMBDA( InspectorComponentEditModel::ComponentEditDelegate, [name]( Component& component, EditorTransaction& transaction )
                {
                    ZoneVolumeComponent& volume = static_cast<ZoneVolumeComponent&>( component ); // 이 형에 등록한 확장의 대상이다
                    PropertyGridObjectEdit::applyObjectEdit( transaction, &volume.getOwner(), SW_LOCKEY( "EdUndo", "ZoneRevertModule" ), [&volume, &name]()
                    { (void)ZoneBehaviorDef::revertOverrideModule( volume.getModuleOverrides(), name ); } );
                } ) );
            }

            /** @brief 매개변수 덮어쓰기 · 되돌리기를 요청합니다(게임 단계가 되돌리기 기록과 함께 적용한다). @p edit 는 값으로 붙잡는다. */
            static void requestParamEdit( const EditorPropertyGridTarget& target, const PendingParamEdit& edit )
            {
                // 편집(글을 든다)을 값으로 캡처하면 인라인 버퍼(40 B)를 넘어 공유 사본으로 넘긴다.
                InspectorComponentEditModel::requestComponentEdit( target, SW_DELEGATE_LAMBDA( InspectorComponentEditModel::ComponentEditDelegate, [pEdit = make_shared<const PendingParamEdit>( edit )]( Component& component, EditorTransaction& transaction )
                {
                    const PendingParamEdit& edit   = *pEdit;
                    ZoneVolumeComponent&    volume = static_cast<ZoneVolumeComponent&>( component ); // 이 형에 등록한 확장의 대상이다
                    const utf8*             pUndo  = edit._bRevert ? SW_LOCKEY( "EdUndo", "ZoneRevertParam" ) : SW_LOCKEY( "EdUndo", "ZoneOverrideParam" );
                    PropertyGridObjectEdit::applyObjectEdit( transaction, &volume.getOwner(), pUndo, [&volume, &edit]()
                    {
                        if ( edit._bRevert )
                            (void)ZoneBehaviorDef::revertOverrideParam( volume.getModuleOverrides(), edit._module, edit._param );
                        else
                            (void)ZoneBehaviorDef::setOverrideParam( volume.getModuleOverrides(), edit._module, edit._param, edit._value );
                    } );
                } ) );
            }

            /**
             * @brief 모듈 하나의 매개변수(합친 값)를 칸으로 그립니다. 이 자리가 적은 값은 표시(*)와 되돌리기, 물려받은 값은 흐린 이름표입니다.
             *        통째로 바꾸기 · 빼기 항목의 모듈은 칸을 읽기 전용 글로 둔다(그 항목은 반사 칸에서 고친다).
             */
            static void drawParams( const ZoneBehaviorDef& merged, const ZoneBehaviorDef* pOverride, bool bInPreset, PendingParamEdit& outEdit, bool& outbEdited )
            {
                const bool bEditable = pOverride == nullptr || pOverride->_op == ZoneOverrideOp::Merge;
                // 매개변수 하나의 되돌리기는 물려받을 값이 있을 때만(프리셋에 있는 모듈) — 이 자리가 더한 모듈은 모듈째 되돌린다.
                const utf8*                  pRevertLabel = SW_LOCKEY( "EdButton", "ZoneRevert" );
                const float32                revertWidth  = ImGui::CalcTextSize( pRevertLabel ).x + ImGui::GetStyle().FramePadding.x * 2.0f + ImGui::GetStyle().ItemSpacing.x;
                unordered_set<hashed_string> uniqueOwnParam; // 이 자리가 적은 매개변수 이름
                if ( pOverride != nullptr )
                {
                    for ( const ZoneParamDef& param : pOverride->_listParam )
                    {
                        uniqueOwnParam.insert( param._name );
                    }
                }
                for ( const ZoneParamDef& param : merged._listParam )
                {
                    const bool           bOwn        = ContainerUtil::contains( uniqueOwnParam, param._name );
                    const bool           bRevertable = bOwn && bInPreset;
                    const ScopedEditorID idScope( param._name.c_str() );
                    if ( bEditable == false )
                    {
                        ImGui::TextDisabled( "    %s = %s", param._name.c_str(), param._value.c_str() );
                        continue;
                    }
                    ImGui::TextUnformatted( bOwn ? "*" : " " ); // 이 자리가 적은 값 — 글 표시(강조색 없음, 앱 화면 규칙)
                    ImGui::SameLine();
                    StringBuilder<constant::buffer::kMax128> label;
                    label.appendFormat( "%###value", param._name.c_str() );
                    string value = param._value;
                    if ( EditorWidgets::drawTextField( label.c_str(), value, EditorWidth::fillLeaving( bRevertable ? revertWidth : 0.0f ) ) && value != param._value )
                    {
                        outEdit    = PendingParamEdit{ merged._name, param._name, value, false };
                        outbEdited = true;
                    }
                    if ( bRevertable )
                    {
                        ImGui::SameLine();
                        if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, pRevertLabel } ) )
                        {
                            outEdit    = PendingParamEdit{ merged._name, param._name, {}, true };
                            outbEdited = true;
                        }
                        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "ZoneRevertParam" ) );
                    }
                }
                if ( merged._condition.empty() == false )
                {
                    fixed_string<constant::buffer::kMax256> text;
                    formatstring( text, "%# %#", SW_LOCKEY( "EdLabel", "ZoneCondition" ), merged._condition );
                    EditorWidgets::drawEmptyHint( text.c_str() );
                }
            }
        };
    } // namespace

    SW_EDITOR_REGISTER( EditorInspectorRegistration, ZoneVolumeInspector, { "ZoneVolumeComponent", 0 }, &ZoneVolumeComponent::StaticType,
                        &EditorExtensionRegistration::makeExtension<ZoneVolumeInspector> );
} // namespace sw::editor
