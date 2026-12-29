/**
 * @file AudioStreamWindowTestAccess.h
 * @brief 테스트가 `AudioStreamWindow` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Concurrency/DevCounter.h"

#include "Engine/Audio/Asset/AudioStreamSource.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "AudioStreamWindowTestAccess.h is test-only"
#endif

namespace sw
{
    /** @brief 스트림 창의 개발 카운터(되감은 횟수 · 푼 프레임 수)를 칸으로 읽습니다(`PROPERTY( Transient )` 개발 구성 칸). */
    struct AudioStreamWindowTestAccess
    {
        static constexpr const utf8* kDecoderField = "_pDecoder";
        static constexpr const utf8* kClose = "close";

        static constexpr const utf8* kSeekCountField         = "_seekCount";
        static constexpr const utf8* kDecodedFrameCountField = "_decodedFrameCount";

        static const DevCounter& getSeekCount( const AudioStreamWindow& window ) { return test::ReflectedFieldRead::readReference<DevCounter>( window, kSeekCountField ); }
        static const DevCounter& getDecodedFrameCount( const AudioStreamWindow& window ) { return test::ReflectedFieldRead::readReference<DevCounter>( window, kDecodedFrameCountField ); }
        static bool              isOpen( const AudioStreamWindow& self ) { return test::ReflectedFieldRead::readReference<shared_ptr<IAudioStreamDecoder>>( self, kDecoderField ) != nullptr; }
        static void              close( AudioStreamWindow& self ) { test::ReflectedMethod<void()>::call( self, kClose ); }
    };
} // namespace sw
