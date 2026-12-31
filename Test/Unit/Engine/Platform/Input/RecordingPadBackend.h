/**
 * @file RecordingPadBackend.h
 * @brief 패드에 나간 진동 · 방아쇠 효과를 적기만 하는 테스트용 패드 백엔드입니다. 하드웨어를 열지 않는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Platform/Input/Device/GamepadDevice.h"

namespace sw
{
    /** @brief 받은 진동 · 방아쇠 효과와 읽기 · 내보내기 횟수를 기록하는 패드 백엔드입니다. */
    class RecordingPadBackend final : public IGamepadBackend
    {
    public:
        GamepadTriggerEffect _lastEffect{};
        GamepadTrigger       _lastTrigger{ GamepadTrigger::Left };
        float32              _lowFrequency{ 0.0f };
        uint32               _effectCount{ 0 };
        uint32               _pollCount{ 0 };
        uint32               _flushCount{ 0 };
        bool                 _bSupported{ true };

    public:
        void poll( GamepadDevice&, float32 ) override { ++_pollCount; }
        bool setVibration( float32 lowFrequency, float32 ) override
        {
            _lowFrequency = lowFrequency;
            return true;
        }
        void stopVibration() override { _lowFrequency = 0.0f; }
        void flushOutput( float32 ) override { ++_flushCount; }
        bool setTriggerEffect( GamepadTrigger trigger, const GamepadTriggerEffect& effect ) override
        {
            _lastTrigger = trigger;
            _lastEffect  = effect;
            ++_effectCount;
            return _bSupported;
        }
    };
} // namespace sw
