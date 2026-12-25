/**
 * @file InputTestUtil.h
 * @brief 입력 테스트가 함께 쓰는 엔진 입력 설정입니다. `InputSubsystem::initialize` · `InputTriggerEvaluator` 는 설정 값을 받아야 만들어진다.
 * @details 값은 테스트가 기대하는 숫자라 여기에 적는다. 엔진 설정 파일(`Config/Engine/EngineConfig.json` 의 `_input`)을 읽지 않으므로 그 파일을 고쳐도 단위 테스트의 판정은 그대로다.
 */
#pragma once
#include "Core/Base/Duration.h"

#include "Engine/System/Config/InputSettings.h"

namespace sw::test
{
    /** @struct InputTestUtil @brief 입력 테스트의 설정 값입니다. */
    struct InputTestUtil
    {
        /** @brief 테스트가 쓰는 판정 문턱입니다(더블클릭 0.35 초 · 6 픽셀, 끌기 6 픽셀, 홀드 0.4 초, 탭 0.2 초, 펄스 0.1 초, 반복 0.4 초 뒤 0.08 초마다, 스틱 데드존 0.15, 트리거 데드존 0.05 · 눌림 0.5, 가상 커서 900 px/s · 데드존 0.2 · 지수 2, 활성 장치 스틱 0.2 · 트리거 0.1, UI 탐색 방식 축 0.5 · 스틱 이동 0.5 · 소비 해제 0.35). */
        static InputSettings makeSettings()
        {
            InputSettings settings{};
            settings._doubleClick                  = Duration::fromSeconds( 0.35 );
            settings._doubleClickMaxDistance       = 6.0f;
            settings._dragThreshold                = 6.0f;
            settings._holdThreshold                = Duration::fromSeconds( 0.4 );
            settings._tapMax                       = Duration::fromSeconds( 0.2 );
            settings._pulseInterval                = Duration::fromSeconds( 0.1 );
            settings._navRepeatDelay               = Duration::fromSeconds( 0.4 );
            settings._navRepeatRate                = Duration::fromSeconds( 0.08 );
            settings._stickDeadzone                = 0.15f;
            settings._triggerDeadzone              = 0.05f;
            settings._triggerPressThreshold        = 0.5f;
            settings._virtualCursorSpeed           = 900.0f;
            settings._virtualCursorDeadzone        = 0.2f;
            settings._virtualCursorExponent        = 2.0f;
            settings._activeDeviceStickMagnitude   = 0.2f;
            settings._activeDeviceTriggerMagnitude = 0.1f;
            settings._uiNavigationAxisMagnitude    = 0.5f;
            settings._uiStickNavigateMagnitude     = 0.5f;
            settings._uiStickReleaseMagnitude      = 0.35f;
            return settings;
        }
    };
} // namespace sw::test
