// 캐릭터 편집 창의 자동화 감시 값입니다. 패널 감시 매크로(`EditorPanelWatch.h`)는 뷰 헤더라 Model 폴더(`Model/CharacterEditorPanelScene.cpp`)에서 쓸 수 없어 여기에 둔다.
#include "pch.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Common/GUI/Panel/EditorPreviewViewport.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/CharacterEditorPanel.h"

namespace sw::editor
{
    namespace
    {
        struct CharacterEditorWatchesInternal
        {
            /** @brief 미리보기 뷰포트의 오빗 거리입니다. 미리보기 시나리오가 휠 줌(`EditorWheel`)을 단언하는 데 쓴다. 패널이 없으면 false 입니다. */
            [[nodiscard]] static bool readPreviewOrbitDistance( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const CharacterEditorPanel* pPanel = EditorPanelWatch::findPanel<CharacterEditorPanel, false>();
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getPreviewViewport().getOrbitDistance() );
                return true;
            }
        };
    } // namespace

    // 패널이 그릴 때 게시한 값이라 닫힌 패널도 읽는다(지난 그리기의 값).
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorBodyLayerCount, "Editor.CharacterEditorBodyLayerCount", "Skin layers in the Character Editor appearance selection (published while the Body tab draws)",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_bodyLayerCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorBodyHiddenSlots, "Editor.CharacterEditorBodyHiddenSlots", "Slots the player hid in the Character Editor selection (published while the Body tab draws)",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_bodyHiddenSlotCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorBodyDataDirty, "Editor.CharacterEditorBodyDataDirty", "1 while the body data files (channel mapping, body profiles, sections) have unsaved edits",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_bodyDataDirty, Simulation );
    // shortcut: 아래 둘은 참조 0 예외(Config/Rules/Lint/FeatureRefs.json)에 올라 있어 feature-refs 정규식이 읽는 SW_AUTOMATION_WATCH 꼴로 둔다. 정규식이 패널 매크로를 읽게 되면 옮긴다.
    SW_AUTOMATION_WATCH( editorCharacterEditorBodyDataSerializeMicros, "Editor.CharacterEditorBodyDataSerializeMicros",
                         "Microseconds the last body data edit spent writing the file text again (largest of the three files, published while the Body tab draws)",
                         (&EditorPanelWatch::readField<CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_bodyDataSerializeMicros, false>), Simulation );
    SW_AUTOMATION_WATCH( editorCharacterEditorPenetrationMarks, "Editor.CharacterEditorPenetrationMarks", "Penetration points the Character Editor preview drew last frame (red crosses on the body)",
                         (&EditorPanelWatch::readField<CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_penetrationMarkCount, false>), Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorBoneCount, "Editor.CharacterEditorBoneCount", "Bones of the skeleton the Character Editor has loaded",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_boneCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorStatusSet, "Editor.CharacterEditorStatusSet", "1 while the Character Editor status line holds a message (an edit error or progress)",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_statusSet, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorSocketCount, "Editor.CharacterEditorSocketCount", "Sockets in the socket file the Character Editor has loaded",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_socketCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorEquippedSlotCount, "Editor.CharacterEditorEquippedSlotCount", "Slots that hold an item in the appearance selection",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_equippedSlotCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorExportCount, "Editor.CharacterEditorExportCount", "Data presets the Character Editor exported in this run",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_exportCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorPresetCount, "Editor.CharacterEditorPresetCount", "Presets in the Character Editor's preset store",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_presetCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorPreviewAssembleCount, "Editor.CharacterEditorPreviewAssembleCount",
                                         "Times the Character Editor preview body was assembled (published while the Preview tab draws)",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_previewAssembleCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorPreviewPickVertices, "Editor.CharacterEditorPreviewPickVertices",
                                         "Mesh vertices of the Character Editor preview body and its part objects (published while the Preview tab draws)",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_previewPickVertexCount, Render );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorBodyPickCount, "Editor.CharacterEditorBodyPickCount", "Surface picks (skin layer placement or section) the Character Editor hit on the posed body or a part in the preview viewport",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_bodyPickCount, Render );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorBoneGizmoPlaced, "Editor.CharacterEditorBoneGizmoPlaced", "1 while the Character Editor preview holds a gizmo marker on the selected bone",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_boneGizmoPlaced, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorSocketGizmoPlaced, "Editor.CharacterEditorSocketGizmoPlaced", "1 while the Character Editor preview holds the gizmo on the selected socket",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_socketGizmoPlaced, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorSelectedSocketX, "Editor.CharacterEditorSelectedSocketX", "Local translation x (m) of the socket selected in the Character Editor",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_selectedSocketX, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorPreviewClipPlaying, "Editor.CharacterEditorPreviewClipPlaying", "1 while the Character Editor preview body plays the selected clip (published while the Preview tab draws)",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_clipPlaying, Simulation );
    SW_AUTOMATION_WATCH( editorPreviewViewportOrbitDistance, "Editor.PreviewViewportOrbitDistance",
                         "Orbit distance of the Character Editor preview viewport camera (wheel zoom shrinks it)", &CharacterEditorWatchesInternal::readPreviewOrbitDistance, Simulation );
} // namespace sw::editor
