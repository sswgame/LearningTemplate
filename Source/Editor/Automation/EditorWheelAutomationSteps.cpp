/**
 * @file EditorWheelAutomationSteps.cpp
 * @brief 시나리오 단계 `EditorWheel` 입니다. 커서 아래 에디터 창에 세로 휠 눈금을 넣습니다.
 * @details 엔진의 `Wheel` 단계는 엔진 입력(게임)으로 가므로 ImGui 에 닿지 않는다. 이 단계는 ImGui 입력 큐에 넣는다.
 *          커서는 앞서 `EditorHover` 나 `EditorClick state="down"` 이 레이블 위에 붙잡아 둔 자리다.
 *          예: `<EditorWheel dy="3"/>` 은 위로 세 눈금이다(씬 뷰에서는 가까워진다).
 */
#include "pch.h"

#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationStepParams.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Diagnostics/Automation/IAutomationStepContext.h"

#include "Editor/Shell/Input/EditorAutomationInput.h"

#include "Engine/Platform/Input/RawInputEvent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief `EditorWheel` 의 인자입니다. */
    REFLECT()
    struct EditorWheelParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        float32 _dy{ 0.0f }; ///< 휠 눈금. 양수가 위
    };

    namespace
    {
        struct EditorWheelAutomationStepsInternal
        {
            /** @brief 입력 큐가 에디터 범위에 있으므로 에디터가 없는 실행은 오류로 멈춘다. */
            [[nodiscard]] static expected<void> prepare( IAutomationStepContext& /*runner*/, const AutomationStep& /*step*/ )
            {
                if ( EditorAutomationTags::setEnabled( true ) )
                    return {};
                return unexpected( Error{ Error::Type::Unsupported, "needs the editor (no editor context to queue the wheel - run with -EnableEditor)" } );
            }

            static bool run( IAutomationStepContext& /*runner*/, const AutomationStep& step )
            {
                EditorAutomationInput::scrollMouseWheel( step.readValidatedProperties<EditorWheelParams>()._dy );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_STEP( editorWheel, "EditorWheel", &EditorWheelAutomationStepsInternal::run, AutomationStepSchema::of<EditorWheelParams>(), AutomationStepDesc{}.withPrepare( &EditorWheelAutomationStepsInternal::prepare ), Render );
} // namespace sw::editor

#include "EditorWheelAutomationSteps.cpp.gen.inl"
