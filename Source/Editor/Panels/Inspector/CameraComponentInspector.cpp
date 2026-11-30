/**
 * @file CameraComponentInspector.cpp
 * @brief CameraComponent 의 투영 컨트롤(트랜스폼은 SceneComponent 단계가 그린다). 값은 `InspectorComponentEdit` 가 모으고 넣는다(MVVM 계약).
 */
#include "pch.h"

#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Panels/Inspector/Model/IComponentInspector.h"
#include "Editor/Panels/Inspector/Model/InspectorComponentEdit.h"
#include "Editor/Panels/Inspector/Model/InspectorComponentSubsystem.h"

#include "Engine/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        /** @brief CameraComponent 의 투영 컨트롤(트랜스폼은 SceneComponent 단계가 그린다) */
        class CameraComponentInspector final : public IComponentInspector
        {
        public:
            void collectDrawnProperties( vector<hashed_string>& outListName ) const override
            {
                static const hashed_string s_arrName[] = { hashed_string( "_fovY" ), hashed_string( "_nearZ" ), hashed_string( "_farZ" ),
                                                           hashed_string( "_bOrthographic" ), hashed_string( "_orthoHeight" ) };
                outListName.insert( outListName.end(), std::begin( s_arrName ), std::end( s_arrName ) );
            }

            void drawSection( const EditorPropertyGridTarget& target ) override
            {
                CameraSectionValues values;
                if ( InspectorComponentEdit::gatherCamera( target, values ) == false )
                    return;
                bool bChanged = false;

                ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Camera" ) );
                EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "FOVDeg" ) );
                bChanged |= EditorWidgets::sliderFloat( SW_WIDGET_ID( "##FOVDeg" ), &values._fovYDegrees, 10.0f, 140.0f, "%.1f" );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "CameraFOV" ) );

                EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "NearPlane" ) );
                bChanged |= EditorWidgets::dragFloat( SW_WIDGET_ID( "##NearPlane" ), &values._nearPlane, 0.01f, 0.001f, 10.0f );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "CameraNear" ) );

                EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "FarPlane" ) );
                bChanged |= EditorWidgets::dragFloat( SW_WIDGET_ID( "##FarPlane" ), &values._farPlane, 1.0f, 1.0f, 10000.0f );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "CameraFar" ) );

                bool bOrtho = values._bOrthographic != SW_FALSE;
                if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdLabel", "Orthographic" ), &bOrtho } ) )
                {
                    values._bOrthographic = bOrtho ? SW_TRUE : SW_FALSE;
                    bChanged              = true;
                }
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "CameraOrthographic" ) );

                if ( bOrtho )
                {
                    EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "OrthoHeight" ) );
                    bChanged |= EditorWidgets::dragFloat( SW_WIDGET_ID( "##OrthoHeight" ), &values._orthoHeight, 0.1f, 0.1f, 100.0f );
                    EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "CameraOrthoHeight" ) );
                }
                if ( bChanged )
                    InspectorComponentEdit::applyCamera( target, values );
            }
        };
    } // namespace

    SW_EDITOR_INSPECTOR_FOR_TYPE( CameraComponent, &InspectorComponentEdit::getCameraComponentType, CameraComponentInspector );
} // namespace sw::editor
