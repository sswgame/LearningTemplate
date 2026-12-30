/**
 * @file SceneComponentInspector.cpp
 * @brief SceneComponent 와 그 하위 타입 전부의 트랜스폼 · 기즈모 컨트롤
 */
#include "pch.h"

#include "Editor/Base/Workspace/View/GizmoOperation.h"
#include "Editor/Panels/Level/Inspector/Model/ComponentInspectorSubsystem.h"
#include "Editor/Panels/Level/Inspector/Model/IComponentInspector.h"
#include "Editor/Panels/Level/Inspector/Model/InspectorComponentEditModel.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridLayout.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        constexpr float32 kAxisFieldColumns = 11.0f; ///< 축 하나의 칸 폭(글자 칸 수)

        /** @brief SceneComponent 와 그 하위 타입 전부의 트랜스폼 및 기즈모 컨트롤 */
        class SceneComponentInspector final : public IComponentInspector
        {
        public:
            void drawSection( const EditorPropertyGridTarget& target ) override
            {
                InspectorComponentEditModel::TransformSectionValues values;
                if ( InspectorComponentEditModel::gatherTransform( target, values ) == false )
                    return;

                ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Transform" ) );

                if ( const optional<GizmoToolState> changed = EditorWidgets::drawGizmoOperationControls( "inspector.gizmo", InspectorComponentEditModel::getGizmoTool() ) )
                    InspectorComponentEditModel::setGizmoTool( *changed );

                if ( EditorWidgets::drawVector3Control( "Position", values._localPosition, 0.0f, EditorWidth::columns( kAxisFieldColumns ), EditorWidgets::kDefaultDragSpeed ) != 0 )
                    InspectorComponentEditModel::setLocalPosition( target, values._localPosition );
                if ( EditorWidgets::drawVector3Control( "Rotation", values._localRotationDegrees, 0.0f, EditorWidth::columns( kAxisFieldColumns ), PropertyGridLayout::kAngleDragSpeed ) != 0 )
                    InspectorComponentEditModel::setLocalRotationDegrees( target, values._localRotationDegrees );
                if ( EditorWidgets::drawVector3Control( "Scale", values._localScale, 1.0f, EditorWidth::columns( kAxisFieldColumns ), EditorWidgets::kFineDragSpeed ) != 0 )
                    InspectorComponentEditModel::setLocalScale( target, values._localScale );

                const float3& world = values._worldPosition;
                ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "World", TextArgumentList().addDecimal( "worldX", static_cast<float64>( world._x ), 2 ).addDecimal( "worldY", static_cast<float64>( world._y ), 2 ).addDecimal( "worldZ", static_cast<float64>( world._z ), 2 ) ).c_str() );
            }
        };
    } // namespace

    SW_EDITOR_REGISTER( EditorInspectorRegistration, SceneComponentInspector, { "SceneComponent", 0 }, &InspectorComponentEditModel::getSceneComponentType,
                        &EditorExtensionRegistration::makeExtension<SceneComponentInspector> );
} // namespace sw::editor
