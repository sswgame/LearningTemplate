/**
 * @file SceneComponentInspector.cpp
 * @brief SceneComponent 와 그 하위 타입 전부의 트랜스폼 · 기즈모 컨트롤
 */
#include "pch.h"

#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/PropertyGrid/Model/PropertyGridLayout.h"
#include "Editor/Panels/Inspector/Model/IComponentInspector.h"
#include "Editor/Panels/Inspector/Model/InspectorComponentEdit.h"
#include "Editor/Panels/Inspector/Model/InspectorComponentSubsystem.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        /** @brief SceneComponent 와 그 하위 타입 전부의 트랜스폼 및 기즈모 컨트롤 */
        class SceneComponentInspector final : public IComponentInspector
        {
        public:
            void drawSection( const EditorPropertyGridTarget& target ) override
            {
                TransformSectionValues values;
                if ( InspectorComponentEdit::gatherTransform( target, values ) == false )
                    return;

                ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Transform" ) );

                if ( const optional<GizmoToolState> changed = EditorWidgets::drawGizmoOperationControls( "inspector.gizmo", InspectorComponentEdit::getGizmoTool() ) )
                    InspectorComponentEdit::setGizmoTool( *changed );

                if ( EditorWidgets::drawVector3Control( "Position", values._localPosition, 0.0f, EditorWidth::columns( 11.0f ), 0.1f ) )
                    InspectorComponentEdit::setLocalPosition( target, values._localPosition );
                if ( EditorWidgets::drawVector3Control( "Rotation", values._localRotationDegrees, 0.0f, EditorWidth::columns( 11.0f ), PropertyGridLayout::kAngleDragSpeed ) )
                    InspectorComponentEdit::setLocalRotationDegrees( target, values._localRotationDegrees );
                if ( EditorWidgets::drawVector3Control( "Scale", values._localScale, 1.0f, EditorWidth::columns( 11.0f ), 0.01f ) )
                    InspectorComponentEdit::setLocalScale( target, values._localScale );

                const float3& world = values._worldPosition;
                ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "World", TextArgumentList().addDecimal( "worldX", static_cast<float64>( world._x ), 2 ).addDecimal( "worldY", static_cast<float64>( world._y ), 2 ).addDecimal( "worldZ", static_cast<float64>( world._z ), 2 ) ).c_str() );
            }

            void collectDrawnProperties( vector<hashed_string>& outListName ) const override
            {
                static const hashed_string s_arrName[] = { hashed_string( "_localPosition" ), hashed_string( "_localRotation" ),
                                                           hashed_string( "_localScale" ) };
                outListName.insert( outListName.end(), std::begin( s_arrName ), std::end( s_arrName ) );
            }
        };
    } // namespace

    SW_EDITOR_INSPECTOR( SceneComponent, &InspectorComponentEdit::getSceneComponentType, SceneComponentInspector );
} // namespace sw::editor
