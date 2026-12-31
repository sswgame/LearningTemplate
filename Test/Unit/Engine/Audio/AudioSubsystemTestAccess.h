/**
 * @file AudioSubsystemTestAccess.h
 * @brief 테스트가 `AudioSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Audio/AudioSubsystem.h"
#include "Engine/System/Config/EngineConfig.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "AudioSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AudioSubsystemTestAccess @brief `AudioSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AudioSubsystemTestAccess
    {
        static constexpr const utf8* kInitialize = "initialize";
        static constexpr const utf8* kTryResolveLayout = "tryResolveLayout";
        static constexpr const utf8* kUpdate = "update";
        static constexpr const utf8* kCompleteFrame = "completeFrame";

        static bool initialize( AudioSubsystem& self, const AudioSettings& config ) { return test::ReflectedMethod<bool( const AudioSettings& )>::call( self, kInitialize, config ); }
        static bool tryResolveLayout( AudioSpeakerMode mode, const AudioOutputDeviceInfo& device, AudioChannelLayout& outLayout ) { return test::ReflectedMethod<bool( AudioSpeakerMode, const AudioOutputDeviceInfo&, AudioChannelLayout& )>::callStatic<AudioSubsystem>( kTryResolveLayout, mode, device, outLayout ); }
        /** @brief 엔진 루프의 한 프레임입니다 — 갱신한 뒤 워커에 넘긴 렌더와 합류합니다. */
        static void update( AudioSubsystem& self, float32 deltaSeconds )
        {
            test::ReflectedMethod<void( float32 )>::call( self, kUpdate, deltaSeconds );
            test::ReflectedMethod<void()>::call( self, kCompleteFrame );
        }
    };
} // namespace sw
