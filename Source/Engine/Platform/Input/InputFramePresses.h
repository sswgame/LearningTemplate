/**
 * @file InputFramePresses.h
 * @brief 이번 프레임의 누름마다 그 순간과 시선 누적을 적는 `InputFramePresses` 를 선언합니다(서브틱 입력).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/Platform/Input/IInputDevice.h"

namespace sw
{
    struct RawInputEvent;

    /**
     * @struct InputPressInstant
     * @brief 이번 프레임에 컨트롤 하나가 눌린 순간입니다(CS2 식 서브틱 입력 — 클릭한 순간의 시선으로 쏜다).
     * @details 프레임 안의 자리와, 그 순간 직전까지 이 프레임에 쌓인 마우스 원시 이동량(시선 누적)을 함께 준다. 게임은 프레임 시작의 시선에
     *          `_lookDeltaBefore` 를 자기 감도로 더해 그 순간의 시선을 만든다. 폴링하는 장치(패드)의 누름은 폴링한 순간 = 프레임 끝(1)이다.
     */
    struct InputPressInstant
    {
        float2  _lookDeltaBefore{};     ///< 프레임 시작부터 누름 직전까지의 마우스 원시 이동량(`RawInputEvent` 의 원시 델타 합)
        float32 _frameFraction{ 0.0f }; ///< 0 = 프레임 창의 시작, 1 = 이번 `beginFrame`
        int64   _timeMicroseconds{ 0 }; ///< 누름이 큐에 들어온 시각(단조 시계). 가상 입력이면 0 이다

        /**
         * @brief 프레임 전체의 시선 입력(`getFrameLookDelta`) 중 누름 직전까지의 비율을 축마다 줍니다.
         * @details 시선 액션의 값(감도 · 반전을 거친 것)에 곱하면 그 순간까지의 시선 이동이 된다. 원시 이동량 자체에 감도를 다시 곱하지 않으므로 액션의 가공이 그대로 남는다.
         *          프레임 안에서 이동 방향이 오갔으면 비율이 0..1 밖일 수 있다(앞에서 크게 돌렸다가 되돌린 경우) — 가공이 선형이라 그대로 곱해도 맞다.
         *          프레임 전체 이동량이 그 축에서 0 이면(스틱처럼 이벤트가 아닌 시선) 비율은 1 이다 — 폴링한 값은 프레임 끝의 것이다.
         */
        float2 computeLookFraction( const float2& frameLookDelta ) const
        {
            const float32 fractionX = frameLookDelta._x != 0.0f ? _lookDeltaBefore._x / frameLookDelta._x : 1.0f;
            const float32 fractionY = frameLookDelta._y != 0.0f ? _lookDeltaBefore._y / frameLookDelta._y : 1.0f;
            return float2{ fractionX, fractionY };
        }
    };

    /**
     * @class InputFramePresses
     * @brief 이번 프레임에 눌린 컨트롤마다의 첫 누름 순간과, 이번 프레임의 마우스 원시 이동량 합입니다.
     */
    class SW_API InputFramePresses
    {
    public:
        InputFramePresses();

        /** @brief 지금을 프레임 끝으로 잡고, OS 이벤트마다 프레임 안 자리(0 ~ 1)를 채웁니다. 창은 [지금 - @p deltaSeconds, 지금] 입니다. */
        void markFrame( float32 deltaSeconds, vector<RawInputEvent>& inoutListEvent );
        /** @brief 지난 프레임의 누름과 이동량을 지웁니다. */
        void clear();
        /** @brief 적용할 이벤트 하나를 차례대로 적습니다 — 누름이면 그 컨트롤의 첫 순간을, 마우스 원시 이동이면 이동량을. */
        void record( const RawInputEvent& rawEvent );
        /** @brief 적은 것을 따로 두고 비웁니다(`InputSubsystem::hideFrameEdges`). */
        void hide();
        /** @brief `hide` 가 따로 둔 것을 되돌립니다. */
        void restore();

        /** @brief 이벤트로 눌린 @p slot 의 첫 누름 순간입니다. 이벤트로 눌리지 않았으면 nullptr 입니다. */
        const InputPressInstant* findInstant( const InputKey& slot ) const;
        /** @brief 폴링이 본 누름의 순간입니다 — 프레임 끝이다. */
        InputPressInstant makeFrameEndInstant() const { return InputPressInstant{ _lookDelta, 1.0f, _frameEndMicroseconds }; }
        /** @brief 이번 프레임에 적은 마우스 원시 이동량의 합입니다. */
        const float2& getLookDelta() const { return _lookDelta; }

    private:
        struct Press
        {
            InputKey          _slot{};
            InputPressInstant _instant{};
        };

    private:
        vector<Press> _listPress;
        vector<Press> _listHiddenPress; ///< `hide` 가 따로 둔 `_listPress`
        float2        _lookDelta;
        float2        _hiddenLookDelta;      ///< `hide` 가 따로 둔 `_lookDelta`
        int64         _frameEndMicroseconds; ///< 이번 프레임 끝의 시각. 녹화 파일에 저장하는 이벤트 시각(`RawInputEvent::_timeMicroseconds`)과 견주므로 그 단위로 든다
    };
} // namespace sw
