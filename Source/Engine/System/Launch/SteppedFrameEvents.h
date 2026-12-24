#pragma once

#include "Core/Base/TypeAliases.h"
#include "Core/Time/TimeSeconds.h"

namespace sw
{
    class GameTimeScaleSubsystem;
    class InputSubsystem;

    /**
     * @class SteppedFrameEvents
     * @brief 배속 프레임에서 한 번만 써야 하는 값(눌림 · 뗌, 실제 경과)을 첫 걸음 뒤에 가리고 마지막 걸음 뒤에 되돌립니다.
     * @details 가리기와 되돌리기가 짝이 맞게 한 깃발이 듭니다. 창 · 장치가 없는 테스트도 같은 코드를 지납니다.
     */
    class SW_API SteppedFrameEvents
    {
    public:
        SteppedFrameEvents();

        /** @brief 앞 걸음이 끝났습니다. 프레임의 첫 번째만 가리고 뒤 번은 아무것도 하지 않습니다. @p pInput 은 없어도 됩니다(입력 없는 구성). */
        void consume( InputSubsystem* pInput, GameTimeScaleSubsystem& timeScale );
        /** @brief 마지막 걸음이 끝났습니다. 가린 적이 있으면 되돌립니다. */
        void restore( InputSubsystem* pInput, GameTimeScaleSubsystem& timeScale, RealSeconds unscaledDelta );

    private:
        uint8 _bConsumed;
    };
} // namespace sw
