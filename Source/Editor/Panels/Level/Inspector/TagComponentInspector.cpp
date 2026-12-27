/**
 * @file TagComponentInspector.cpp
 * @brief TagComponent 헤더 뒤에 태그를 칩으로 그립니다
 */
#include "pch.h"

#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Panels/Level/Inspector/Model/ComponentInspectorSubsystem.h"
#include "Editor/Panels/Level/Inspector/Model/IComponentInspector.h"
#include "Editor/Panels/Level/Inspector/Model/InspectorComponentEditModel.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        /** @brief TagComponent 전용 칩 스타일 */
        class TagComponentInspector final : public IComponentInspector
        {
        public:
            void drawFooter( const EditorPropertyGridTarget& target ) override
            {
                InspectorComponentEditModel::collectTags( target, _listTag );
                EditorWidgets::drawChipsOnLine( _listTag, SW_THEME_COLOR( "Signal", "Success" ) );
            }

        private:
            vector<string> _listTag{}; ///< 프레임마다 다시 채운다(버퍼를 다시 쓴다)
        };
    } // namespace

    SW_EDITOR_INSPECTOR( TagComponent, &InspectorComponentEditModel::getTagComponentType, TagComponentInspector );
} // namespace sw::editor
