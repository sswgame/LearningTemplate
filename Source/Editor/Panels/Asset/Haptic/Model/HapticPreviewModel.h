/**
 * @file HapticPreviewModel.h
 * @brief 편집 중인 진동 효과를 0 번 패드로 재생해 보는 상태입니다. ImGui 를 모릅니다.
 * @details 패드에는 게임과 같은 길(`GamepadDevice::playHaptic`)로 낸다. 패드가 없어도 재생 시각은 흘러 창이 곡선 위에 자리를 보인다. 저장하지 않은 값을 바로 느끼는 것이
 *          언리얼 Force Feedback Effect 의 Play 단추와 같다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    struct HapticEffectDef;
} // namespace sw

namespace sw::editor
{
    /**
     * @class HapticPreviewModel
     * @brief 파일 머리말 참고.
     */
    class SW_EDITOR_API HapticPreviewModel
    {
    public:
        HapticPreviewModel();

        /** @brief 앞 재생을 멈추고 @p effect 의 사본을 처음부터 냅니다. 재생하는 동안 고친 값은 다음 재생에서 난다. */
        void play( const HapticEffectDef& effect );
        /** @brief 재생을 멈추고 패드의 진동을 끕니다. 재생하고 있지 않으면 아무 일도 하지 않는다. */
        void stop();
        /** @brief 재생 시각을 @p deltaSeconds 만큼 옮깁니다. 반복하지 않는 효과는 끝나면 멈춘다. */
        void advance( float32 deltaSeconds );

        bool isPlaying() const { return _pEffect != nullptr; }
        /** @brief 곡선 위의 재생 자리 [0, 1] 입니다. 되풀이하면 처음으로, 되짚으면 거꾸로 간다. 재생하고 있지 않거나 길이가 0 이면 0 입니다. */
        float32 computeCurveRatio() const;

    private:
        shared_ptr<const HapticEffectDef> _pEffect; ///< 재생 중인 사본. 없으면 멈춘 것이다
        float32                           _time;    ///< 재생을 시작한 뒤의 초
    };
} // namespace sw::editor
