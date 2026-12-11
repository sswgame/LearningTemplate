#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Dev/Engine/Automation/AutomationComponentWatch.h"

#include "Engine/Object/Component/Component.h"

#include "sw/dev/HotReloadProbeVariant.h" // 빌드 트리의 판 머리(`SW_HOTRELOAD_PROBE_STEP`) — 시나리오 단계 `<RebuildModule variant>` 가 덮는다(Config/Dev/DevConfig.json)

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class HotReloadTestComponent
     * @brief 판(`computeVersion`)과 리로드를 건너야 하는 칸(`_keptValue`)을 내는 확인용 컴포넌트입니다.
     */
    REFLECT()
    class HotReloadTestComponent : public Component
    {
    public:
        REFLECT_BODY();

        HotReloadTestComponent();
        ~HotReloadTestComponent() override = default;

        /** @brief 이 모듈 판의 숫자입니다. 디버거가 여기에 브레이크포인트를 건다(인라인되지 않게 — 리로드 전후 두 모듈에 같은 자리가 있다). */
        SW_NOINLINE int32 computeVersion() const;
        /** @brief 씬이 정한 값입니다 — 리로드가 리플렉션 칸으로 옮겨야 같다. */
        int32 getKeptValue() const { return _keptValue; }
        /** @brief 헤더 변형(칸 추가)에서 더한 칸의 값입니다. 칸이 없으면 0 입니다 — 스크립트가 이 함수 몸도 함께 바꾼다. */
        int32 getAddedValue() const;

    private:
        PROPERTY( Category = "Probe", Tooltip = "Value the scene sets; a hot reload must carry it over" )
        int32 _keptValue{ 0 };
        // HOTRELOAD-LAYOUT
    };

    namespace
    {
        struct HotReloadTestInternal
        {
            /** @brief 모듈 판입니다 — `Scripts/verify/hot_reload_debug_check.py` 가 이 줄의 숫자만 바꿔 다시 짓고 끝나면 되돌린다. */
            static constexpr int32 kTestVersion = 100;
        };
    } // namespace

#if defined( SW_HOTRELOAD_PROBE_FOREIGN_REGISTRAR )
    // probe-foreign 판(playreload 음성 구간): 남의 모듈 이름을 단 전역 변수 등록자라 리로드 준비(`ModuleLibrary::open` 의 `verifyModuleRegistrars`)가
    // 새 이미지를 거절하고 연쇄가 적용 전에 진다. 정의 매크로는 `SW_REGISTRAR_MODULE` 을 달므로 이 한 줄 동안만 그 이름을 바꾼다.
    #pragma push_macro( "SW_REGISTRAR_MODULE" )
    #undef SW_REGISTRAR_MODULE
    #define SW_REGISTRAR_MODULE "HotReloadProbeForeign"
    SW_TEST_GLOBAL_VARIABLE( int32, gv_hotReloadProbeForeign, 0, "probe-foreign variant: registrar stamped with another module's name" );
    #pragma pop_macro( "SW_REGISTRAR_MODULE" )
#endif

    HotReloadTestComponent::HotReloadTestComponent()
    // HOTRELOAD-LAYOUT-INIT
    {
    }

    int32 HotReloadTestComponent::computeVersion() const
    {
        return HotReloadTestInternal::kTestVersion + SW_HOTRELOAD_PROBE_STEP; // 판 머리의 걸음 — 기본 0, 다시 짓기 판(probe-next)은 1
    }

    int32 HotReloadTestComponent::getAddedValue() const
    {
        return 0; // HOTRELOAD-LAYOUT-READ
    }

    SW_AUTOMATION_GETTER_WATCH( hotReloadTestVersion, "HotReload.TestVersion", "Module version number the probe component's code returns (changes when the hot reload check relinks it)",
                                HotReloadTestComponent, &HotReloadTestComponent::computeVersion, Simulation );
    SW_AUTOMATION_GETTER_WATCH( hotReloadTestKept, "HotReload.TestKept", "Scene-set value on the probe component (a hot reload must carry it over)", HotReloadTestComponent,
                                &HotReloadTestComponent::getKeptValue, Simulation );
    SW_AUTOMATION_GETTER_WATCH( hotReloadTestAdded, "HotReload.TestAdded", "Field the layout variant of the hot reload check adds (0 when absent, its constructor value after the reload)",
                                HotReloadTestComponent, &HotReloadTestComponent::getAddedValue, Simulation );
} // namespace sw

#include "HotReloadTestComponent.cpp.gen.inl"
