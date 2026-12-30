#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Runtime/Base/Flow/ScreenTransitionSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct ScreenTransitionDevEntries
     * @brief `ScreenTransitionSubsystem` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct ScreenTransitionDevEntries final : DevEntryExtension<ScreenTransitionDevEntries, ScreenTransitionSubsystem>
    {
        REFLECT_BODY();

        /** @brief 화면을 덮은 검은 페이드의 불투명도입니다(0 = 걷힘, 1 = 완전 검정). 시나리오가 씬 전환 뒤 덮개가 걷히는 것을 본다. */
        FUNCTION( Watch = "Screen.CoverAlpha", Tooltip = "Opacity of the black screen fade (0 clear, 1 black)" )
        float32 getCoverAlpha() const { return getTarget().getFade().getOverlayAlpha(); }
    };
} // namespace sw

#include "ScreenTransitionDevEntries.cpp.gen.inl"
