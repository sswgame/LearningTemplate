#include "pch.h"

#include "Engine/Audio/Interface/IMonoAudioDecoder.h"

#include "Core/Delegate/Subscription.h"
#include "Core/Registry/RegistrationUtil.h"

namespace sw
{
    namespace
    {
        struct IMonoAudioDecoderInternal
        {
            /** @brief 걸린 창구입니다(이미지에 하나 — 둘째는 거절). 함수 정적이라 등록자의 정적 초기화 순서와 무관하다. */
            static SW_DEFINE_SUBSCRIPTION_TARGET( getTarget, IMonoAudioDecoder, "VoiceDecoder" )
        };
    } // namespace

    IMonoAudioDecoder* IMonoAudioDecoder::find()
    {
        return IMonoAudioDecoderInternal::getTarget().get();
    }

    Subscription IMonoAudioDecoder::subscribe( IMonoAudioDecoder* pDecoder )
    {
        return RegistrationUtil::bindOrLogError( IMonoAudioDecoderInternal::getTarget(), pDecoder, "Voice decoder" );
    }
} // namespace sw
