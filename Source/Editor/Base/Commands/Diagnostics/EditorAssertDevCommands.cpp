/**
 * @file EditorAssertDevCommands.cpp
 * @brief 단언 대화상자의 에디터 제어입니다 — 환경설정 Editor/Diagnostics 의 등록, 바뀐 값을 Core 에 입히기, 기억한 "늘 무시" 자리 지우기 명령, 감시 값.
 * @details 대화상자를 거는 것은 개발 도구다(실행 종류로 정한다 — `Dev/Tools/Client/DevToolsClientSubsystem.cpp` 의 단언 대화상자). 여기서는 걸린 대화상자를 띄울지와 "늘 무시" 를 기억할지만 정한다.
 *          설정은 모든 구성에 있고, 기억한 자리는 대화상자가 있는 검사 구성에만 있다(배포는 0 이다).
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Radians.h"
#include "Core/Time/Duration.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Editor/Base/Config/EditorPreferencesStore.h"

#include "Engine/Data/Serialization/Reference/DataPath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /**
     * @brief 진단 — 단언 대화상자(Windows Debug 대화형 실행에서 App 이 건다)를 띄울지와 "이 자리 늘 무시" 를 기억할지입니다.
     * @details 값은 `EditorAssertDevCommands.cpp` 가 바뀔 때마다 Core 의 대화상자 설정(`internal::AssertUtil::setAssertDialogParams`)에 입힌다. 환경설정을 읽기 전의
     *          초기화 구간은 Core 의 기본값(둘 다 켬)으로 돈다. 자동 실행(-scenario · -unattended)은 대화상자를 걸지 않으므로 이 값과 상관없이 멈춘다.
     */
    REFLECT()
    struct EditorDiagnosticsPreferences
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Ask in a dialog when an assert fails (Windows Debug editor runs). Off: stop at the assert as automated runs do" )
        bool _bShowAssertDialog{ true };

        PROPERTY( Tooltip = "Cancel in the assert dialog ignores that file and line until the editor closes. Off: Cancel ignores it this time only" )
        bool _bRememberIgnoredAsserts{ true };
    };

    namespace
    {
        struct EditorAssertDevCommandsInternal
        {
            /** @brief 환경설정 값을 Core 의 대화상자 설정에 입힙니다. 창에서 고쳤거나 파일을 읽었거나 섹션을 되돌렸을 때 불린다. */
            static void onDiagnosticsChanged( const EditorPreferencesRegistration& registration )
            {
                const EditorDiagnosticsPreferences& preferences = *static_cast<const EditorDiagnosticsPreferences*>( registration._pInstance ); // 이 섹션의 등록 줄만 부른다
                ::sw::internal::AssertUtil::setAssertDialogParams( preferences._bShowAssertDialog, preferences._bRememberIgnoredAsserts );
            }

            /** @brief 기억한 "늘 무시" 자리 수입니다. 대화상자가 없는 구성은 0 입니다. */
            static uint32 countIgnoredSites()
            {
#if defined( SW_DO_CHECKS )
                return ::sw::internal::AssertUtil::getIgnoredAssertSiteCount();
#else
                return 0;
#endif
            }

            /** @brief `assert.clearIgnored` — 기억한 "늘 무시" 자리를 모두 잊는다. 다음 단언부터 다시 묻는다. */
            static DevCommandResult runClearIgnored( const vector<string>& /*listArgument*/ )
            {
                const uint32 count = countIgnoredSites();
#if defined( SW_DO_CHECKS )
                ::sw::internal::AssertUtil::clearIgnoredAssertSites();
#endif
                return DevCommandReply::okFormat( "forgot %# ignored assert site(s)", count );
            }

            /** @brief 감시 값 `Editor.AssertDialogShown` — 걸린 대화상자를 띄우는 설정이면 1 입니다. */
            [[nodiscard]] static bool tryGetAssertDialogShown( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = ::sw::internal::AssertUtil::isAssertDialogShown() ? 1.0 : 0.0;
                return true;
            }

            /** @brief 감시 값 `Editor.AssertIgnoreRemembered` — "늘 무시" 를 기억하는 설정이면 1 입니다. */
            [[nodiscard]] static bool tryGetAssertIgnoreRemembered( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = ::sw::internal::AssertUtil::isIgnoredAssertSiteRemembered() ? 1.0 : 0.0;
                return true;
            }

            /** @brief 감시 값 `Editor.AssertIgnoredSites` — 기억한 "늘 무시" 자리 수입니다. */
            [[nodiscard]] static bool tryGetAssertIgnoredSites( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = static_cast<float64>( countIgnoredSites() );
                return true;
            }
        };
    } // namespace

    static const EditorPreferencesAutoRegister<EditorDiagnosticsPreferences> s_editorDiagnosticsPreferences{ "diagnostics", "Editor/Diagnostics", 380, &EditorAssertDevCommandsInternal::onDiagnosticsChanged };

    SW_DEV_COMMAND( AssertClearIgnored, "assert.clearIgnored", "assert.clearIgnored",
                    "Forget every assert site the assert dialog was told to ignore for the rest of the run (Cancel) - the next failure asks again",
                    &EditorAssertDevCommandsInternal::runClearIgnored );

    SW_AUTOMATION_WATCH( editorAssertDialogShown, "Editor.AssertDialogShown",
                         "1 when an installed assert dialog asks (preference Editor/Diagnostics), 0 when asserts stop without asking",
                         &EditorAssertDevCommandsInternal::tryGetAssertDialogShown, Simulation );
    SW_AUTOMATION_WATCH( editorAssertIgnoreRemembered, "Editor.AssertIgnoreRemembered",
                         "1 when Cancel in the assert dialog ignores that site for the rest of the run (preference Editor/Diagnostics)",
                         &EditorAssertDevCommandsInternal::tryGetAssertIgnoreRemembered, Simulation );
    SW_AUTOMATION_WATCH( editorAssertIgnoredSites, "Editor.AssertIgnoredSites", "Assert sites the dialog remembers to ignore for the rest of the run",
                         &EditorAssertDevCommandsInternal::tryGetAssertIgnoredSites, Simulation );
} // namespace sw::editor

#include "EditorAssertDevCommands.cpp.gen.inl"
