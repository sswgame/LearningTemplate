/**
 * @file AudioSnapshotMixerTestAccess.h
 * @brief 테스트가 `AudioSnapshotMixer` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Audio/Mix/AudioSnapshotMixer.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#if defined( SW_SHIPPING )
    #error "AudioSnapshotMixerTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AudioSnapshotMixerTestAccess @brief `AudioSnapshotMixer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AudioSnapshotMixerTestAccess
    {
        static constexpr const utf8* kListSnapshotField = "_listSnapshot";

        static float32 getSnapshotIntensity( const AudioSnapshotMixer& self, const hashed_string& name )
        {
            const AudioSnapshotMixer::SnapshotState* const pSnapshot = VectorUtil::findBy<&AudioSnapshotMixer::SnapshotState::_name>( test::ReflectedFieldRead::readReference<vector<AudioSnapshotMixer::SnapshotState>>( self, kListSnapshotField ), name );
            return pSnapshot != nullptr ? pSnapshot->_intensity : 0.0f;
        }
    };
} // namespace sw
