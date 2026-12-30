/**
 * @file SpriteComponentInspector.cpp
 * @brief SpriteComponent 푸터에 스프라이트 클립 도구를 여는 버튼을 둡니다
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
        /** @brief SpriteComponent 전용 프리뷰 및 애셋 슬롯 */
        class SpriteComponentInspector final : public IComponentInspector
        {
        public:
            void drawFooter( const EditorPropertyGridTarget& /*target*/ ) override
            {
                if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdText", "OpenSpriteClipTool" ) } ) )
                    InspectorComponentEditModel::openSpriteClipTool();
            }
        };
    } // namespace

    SW_EDITOR_REGISTER( EditorInspectorRegistration, SpriteComponentInspector, { "SpriteComponent", 0 }, &InspectorComponentEditModel::getSpriteComponentType,
                        &EditorExtensionRegistration::makeExtension<SpriteComponentInspector> );
} // namespace sw::editor
