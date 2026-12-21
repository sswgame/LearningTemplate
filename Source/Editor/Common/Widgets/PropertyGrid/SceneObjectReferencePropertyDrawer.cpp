/**
 * @file SceneObjectReferencePropertyDrawer.cpp
 * @brief `SceneObjectReference` 프로퍼티의 그리기 확장입니다 — 올라와 있는 씬들의 오브젝트에서 하나를 고르는 콤보(다른 씬 · 프리팹 파일의 오브젝트 참조).
 * @details 미리보기와 고를 줄은 Model `SceneObjectReferencePickerState` 가 값으로 모은다(씬 매니저를 읽는 일은 거기 있다). 고르면 그 오브젝트의 값 글을 그때 만들어 편집 모델의 한 길
 *          (`PropertyGridViewModel::setPropertyText`)로 쓴다. 지금 값이 올라와 있지 않은 씬을 가리키면 정상 상태(하위 레벨 · 셀이 내려감)로, 씬은 있는데
 *          오브젝트가 없으면 결함으로 미리보기에 색을 달리해 알린다.
 */
#include "pch.h"

#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorVirtualList.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/PropertyGrid/IPropertyDrawer.h"
#include "Editor/Common/Widgets/PropertyGrid/Model/PropertyGridViewModel.h"
#include "Editor/Common/Widgets/PropertyGrid/Model/PropertyGridViewState.h"
#include "Editor/Common/Widgets/PropertyGrid/Model/SceneObjectReferencePickerState.h"

#include "Engine/Localization/LocalizedText.h"

#include "Foundation/Reflection/TypeInfo.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        class SceneObjectReferencePropertyDrawer final : public IPropertyDrawer
        {
        public:
            bool draw( const PropertyValueRow& row, PropertyGridViewModel& model ) override
            {
                if ( SceneObjectReferencePickerState::gatherPreview( model, row._rowID, _choices ) == false )
                    return false;
                const bool    bWarn       = _choices._bWarn == SW_TRUE;
                const string* pPickedText = nullptr;
                uint64        pickedObjectID{ 0 };
                {
                    // 경고 색은 콤보 칸에만 입힌다 — 펼친 목록이 닫히기 전에 색을 빼야 해서 범위가 엇갈린다(떼어 낸 넣기 · 빼기).
                    EditorStyleScope::Pushed textColor{};
                    if ( bWarn )
                    {
                        textColor = EditorStyleScope::pushDetached( {
                            EditorStyleColor{ ImGuiCol_Text, SW_THEME_COLOR( "Signal", "Warning" ) }
                        } );
                    }
                    // 씬 오브젝트 목록은 길다(기본 높이는 8 줄이라 이름 순으로 뒤에 있는 오브젝트가 스크롤 아래로 가려져 눌 수 없다) — 큰 높이로 연다.
                    const EditorMenuScope combo = EditorWidgets::beginCombo( "##sceneObjectReference", _choices._preview.c_str(), ImGuiComboFlags_HeightLarge );
                    EditorStyleScope::popDetached( textColor );
                    acceptReferenceDrop( row, model );
                    if ( combo.isOpen() == false )
                        return true;
                    if ( SceneObjectReferencePickerState::gatherValueTexts( model, row._rowID, _choices ) == false )
                        return true;

                    const bool bSet = _choices._currentText != _choices._noneText;
                    if ( EditorWidgets::drawSelectable( { SW_LOCKEY( "EdCommon", "NoneChoice" ), bSet == false } ) && bSet )
                        pPickedText = &_choices._noneText;
                    EditorAutomationMarks::record( "inspector.sceneref.none" ); // 시나리오가 누른다 — 콤보를 연 프레임에만 그려진다
                    // 씬마다 모든 오브젝트를 모아 정렬하는 일은 콤보를 연 프레임에만 한다 — 열린 동안 프레임마다 하지 않는다.
                    if ( ImGui::IsWindowAppearing() )
                        SceneObjectReferencePickerState::gatherScenes( model, row._rowID, _choices );
                    for ( const SceneObjectReferenceScene& scene : _choices._listScene )
                    {
                        const uint64 sceneObjectID = drawSceneChoices( scene );
                        if ( sceneObjectID != 0 )
                            pickedObjectID = sceneObjectID;
                    }
                }
                // 고른 오브젝트 하나에만 참조(파일 id)를 만든다 — 목록을 그리는 일은 씬을 바꾸지 않는다.
                string pickedText;
                if ( pickedObjectID != 0 && SceneObjectReferencePickerState::makeObjectValueText( model, row._rowID, pickedObjectID, pickedText ) )
                    pPickedText = &pickedText;
                if ( pPickedText != nullptr )
                    model.setPropertyText( row._rowID, *pPickedText, "Pick Scene Object" );
                return true;
            }

        private:
            /**
             * @brief 계층 행(`GameObject` 페이로드)을 콤보에 놓으면 그 오브젝트를 가리키게 씁니다(유니티 · 언리얼의 오브젝트 칸 끌어 놓기).
             * @details 참조를 만들 수 없는 오브젝트(저장한 적 없는 씬)는 놓을 자리를 열지 않는다(R11). 참조는 놓은 순간에만 만든다 — 끄는 동안 지나간 오브젝트에 파일 id 를 주지 않는다.
             */
            void acceptReferenceDrop( const PropertyValueRow& row, PropertyGridViewModel& model )
            {
                const EditorPayloadKindSet kinds{ EditorPayloadKind::GameObject };
                EditorDragPayload          dragged{};
                EditorDropResult           drop{};
                const bool                 bDropped = EditorInputGUI::peekPayload( kinds, dragged ) && SceneObjectReferencePickerState::canReferenceObject( dragged._id ) && EditorInputGUI::acceptDrop( EditorDropTargetDesc{ kinds }, drop );
                if ( bDropped == false )
                    return;
                string     valueText;
                const bool bMade     = SceneObjectReferencePickerState::makeObjectValueText( model, row._rowID, drop._payload._id, valueText );
                const bool bGathered = bMade && SceneObjectReferencePickerState::gatherValueTexts( model, row._rowID, _choices );
                if ( bGathered && valueText != _choices._currentText )
                    model.setPropertyText( row._rowID, valueText, "Pick Scene Object" );
            }

            /** @brief 씬 하나의 오브젝트 줄을 보이고, 지금 값과 다른 줄을 골랐으면 그 오브젝트의 런타임 id 를 돌려줍니다(없으면 0). */
            static uint64 drawSceneChoices( const SceneObjectReferenceScene& scene )
            {
                if ( scene._title.empty() )
                {
                    ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorInspector", "SceneRefUnsavedScene" ) );
                    return 0;
                }
                uint64 pickedObjectID{ 0 };
                ImGui::SeparatorText( scene._title.c_str() );
                EditorVirtualList virtualList( static_cast<int32>( scene._listChoice.size() ) ); // 보이는 줄만 그린다(씬 오브젝트 수천 개)
                while ( virtualList.step() )
                {
                    for ( int32 choiceIndex = virtualList.getBegin(); choiceIndex < virtualList.getEnd(); ++choiceIndex )
                    {
                        const SceneObjectReferenceChoice& choice = scene._listChoice[static_cast<size_t>( choiceIndex )];
                        {
                            const EditorIDScope idScope( choice._objectID );
                            const bool          bCurrent = choice._objectID == scene._currentObjectID;
                            if ( EditorWidgets::drawSelectable( { choice._label.c_str(), bCurrent } ) && bCurrent == false )
                                pickedObjectID = choice._objectID;
                        }
                        EditorAutomationMarks::recordFormat( "inspector.sceneref.choice.%#", choice._label );
                    }
                }
                return pickedObjectID;
            }

        private:
            SceneObjectReferencePickerState _choices{}; ///< 그리는 프레임의 값 — 벡터의 저장 공간을 다시 쓴다
        };
    } // namespace

    SW_EDITOR_PROPERTY_DRAWER( SceneObjectReference, "SceneObjectReference", SceneObjectReferencePropertyDrawer );
} // namespace sw::editor
