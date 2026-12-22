/**
 * @file EditorThemeWatches.cpp
 * @brief 에디터 테마의 자동화 감시 값입니다 — `Editor.ThemeName` · `Editor.AccentColor` · `Editor.UIScale`.
 * @details 감시 값 레지스트리(`Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry`)가 기능 층보다 아래라 기능이 자기 감시 값을 등록합니다. 등록은 이 .cpp 의 정적 등록자가 하며 대상 id 를 정하는 시나리오용 전역 변수는
 *          `EditorWatchState.h` 에 있습니다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"

#include "Editor/Common/Config/EditorThemeConfig.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"

namespace sw::editor
{
    namespace
    {
        [[nodiscard]] bool tryGetThemeName( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
        {
            outValue.setText( EditorThemeUtil::getActiveTheme()._name );
            return true;
        }

        /** @brief 액센트 색을 0xRRGGBB 정수로 반환합니다. 채널마다 0..255 로 반올림하므로 `equals` 로 정확히 비교할 수 있습니다. */
        [[nodiscard]] bool tryGetAccentColor( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = static_cast<float64>( SW_THEME_COLOR( "Base", "Accent" ).toRGBA() >> 8 ); // 0xRRGGBBAA 에서 알파를 뺀다
            return true;
        }

        [[nodiscard]] bool tryGetUIScale( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = static_cast<float64>( EditorThemeUtil::getDPIScale() );
            return true;
        }
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( editorThemeName, "Editor.ThemeName", "Active theme token set name (dark, light, high_contrast, ...)", &tryGetThemeName,
                               false, false, Simulation );
    SW_AUTOMATION_WATCH( editorAccentColor, "Editor.AccentColor", "Accent color as 0xRRGGBB", &tryGetAccentColor, Simulation );
    SW_AUTOMATION_WATCH( editorUIScale, "Editor.UIScale", "Editor UI scale (1 = 96 DPI)", &tryGetUIScale, Simulation );
} // namespace sw::editor
