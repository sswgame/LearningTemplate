#include "pch.h"

#include "Editor/Common/Widgets/EditorNetModeCombo.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Workspace/NetPlay/EditorNetPlayOptions.h"

#include "Engine/Localization/LocalizedText.h"
#include "Engine/Reflection/EnumNameCache.h"

#include <imgui.h>

namespace sw::editor
{
    bool EditorNetModeCombo::draw( EditorNetPlayOptions& inoutPlayOptions, bool bLocked, const utf8* pMark )
    {
        EditorNetPlayOptions& playOptions = inoutPlayOptions;
        bool                  bChanged    = false;
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bLocked );
            ImGui::SetNextItemWidth( ImGui::GetFontSize() * SW_THEME_METRIC( "Layout", "FieldModeEm" ) );
            if ( const EditorMenuScope combo = EditorWidgets::beginCombo( "##NetMode", LocalizedText::findEnum( playOptions._mode ) ) )
            {
                constexpr EditorNetMode kArrMode[] = { EditorNetMode::Standalone, EditorNetMode::DedicatedServer, EditorNetMode::ListenHost };
                for ( const EditorNetMode mode : kArrMode )
                {
                    if ( EditorWidgets::drawSelectable( { EditorThemeUtil::makeStableLabel( LocalizedText::findEnum( mode ), getEnumName( mode ) ), playOptions._mode == mode } ) )
                    {
                        playOptions._mode = mode;
                        bChanged          = true;
                    }
                }
            }
            EditorAutomationMarks::record( pMark );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "NetMode" ) );
            if ( playOptions._mode != EditorNetMode::Standalone )
            {
                ImGui::SameLine();
                ImGui::SetNextItemWidth( EditorChrome::measureStepperInput( 2.0f ) ); // -/+ 단추 몫까지(숫자 칸 폭만 주면 숫자가 눌린다)
                if ( EditorWidgets::inputInt( SW_WIDGET_ID( "##PlayerCount" ), &playOptions._clientCount, 1, 1 ) )
                    bChanged = true;
                playOptions._clientCount = MathUtil::clamp( playOptions._clientCount, 1, EditorNetPlayOptions::kMaxPlayerCount );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "NetPlayerCount" ) );
            }
        }
        return bChanged;
    }
} // namespace sw::editor
