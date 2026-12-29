/**
 * @file AudioSubsystemTestAccess.h
 * @brief 테스트가 `AudioSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Audio/AudioSubsystem.h"
#include "Engine/System/Config/EngineConfig.h"

#if defined( SW_SHIPPING )
    #error "AudioSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AudioSubsystemTestAccess @brief `AudioSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AudioSubsystemTestAccess
    {
        static bool initialize( AudioSubsystem& self, const AudioSettings& config ) { return self.initialize( config ); }
        static bool tryResolveLayout( AudioSpeakerMode mode, const AudioOutputDeviceInfo& device, AudioChannelLayout& outLayout ) { return AudioSubsystem::tryResolveLayout( mode, device, outLayout ); }
        static void update( AudioSubsystem& self, float32 deltaSeconds ) { self.update( deltaSeconds ); }
    };
} // namespace sw
