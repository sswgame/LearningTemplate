/**
 * @file CameraComponentInspector.cpp
 * @brief CameraComponent 의 투영 컨트롤(트랜스폼은 SceneComponent 단계가 그린다). 값은 `InspectorComponentEditModel` 가 모으고 넣는다(MVVM 계약).
 */
#include "pch.h"

#include "Editor/Panels/Level/Inspector/Model/ComponentInspectorSubsystem.h"
#include "Editor/Panels/Level/Inspector/Model/IComponentInspector.h"
#include "Editor/Panels/Level/Inspector/Model/InspectorComponentEditModel.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        constexpr float32 kMinFOVDegrees  = 10.0f; ///< 슬라이더가 고르는 화각 범위(도) — 컴포넌트가 받는 범위(`CameraFieldOfView`)보다 좁다
        constexpr float32 kMaxFOVDegrees  = 140.0f;
        constexpr float32 kMinNearPlane   = 0.001f;
        constexpr float32 kMaxNearPlane   = 10.0f;
        constexpr float32 kMaxFarPlane    = 10000.0f;
        constexpr float32 kMinOrthoHeight = 0.1f;
        constexpr float32 kMaxOrthoHeight = 100.0f;

        /** @brief CameraComponent 의 투영 컨트롤(트랜스폼은 SceneComponent 단계가 그린다) */
        class CameraComponentInspector final : public IComponentInspector
        {
        public:
            void drawSection( const EditorPropertyGridTarget& target ) override
            {
                InspectorComponentEditModel::CameraSectionValues values;
                if ( InspectorComponentEditModel::gatherCamera( target, values ) == false )
                    return;
                bool bChanged = false;

                ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Camera" ) );
                EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "FOVDeg" ) );
                bChanged |= EditorWidgets::sliderFloat( SW_WIDGET_ID( "##FOVDeg" ), &values._fovYDegrees, kMinFOVDegrees, kMaxFOVDegrees, "%.1f" );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "CameraFOV" ) );

                EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "NearPlane" ) );
                bChanged |= EditorWidgets::dragFloat( SW_WIDGET_ID( "##NearPlane" ), &values._nearPlane, EditorWidgets::kFineDragSpeed, kMinNearPlane, kMaxNearPlane );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "CameraNear" ) );

                EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "FarPlane" ) );
                bChanged |= EditorWidgets::dragFloat( SW_WIDGET_ID( "##FarPlane" ), &values._farPlane, 1.0f, 1.0f, kMaxFarPlane );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "CameraFar" ) );

                bool bOrtho = values._bOrthographic != SW_FALSE;
                if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "Orthographic" ), &bOrtho } ) )
                {
                    values._bOrthographic = bOrtho ? SW_TRUE : SW_FALSE;
                    bChanged              = true;
                }
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "CameraOrthographic" ) );

                if ( bOrtho )
                {
                    EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "OrthoHeight" ) );
                    bChanged |= EditorWidgets::dragFloat( SW_WIDGET_ID( "##OrthoHeight" ), &values._orthoHeight, EditorWidgets::kDefaultDragSpeed, kMinOrthoHeight, kMaxOrthoHeight );
                    EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "CameraOrthoHeight" ) );
                }
                if ( bChanged )
                    InspectorComponentEditModel::applyCamera( target, values );
            }
        };
    } // namespace

    SW_EDITOR_REGISTER( EditorInspectorRegistration, CameraComponentInspector, { "CameraComponent", 0 }, &InspectorComponentEditModel::getCameraComponentType,
                        &EditorExtensionRegistration::makeExtension<CameraComponentInspector> );
} // namespace sw::editor
