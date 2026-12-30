#include "pch.h"

#include "Engine/Audio/Interface/IMonoAudioDecoder.h"

#include "Core/Delegate/Subscription.h"
#include "Core/Registry/RegistrationUtil.h"

namespace sw
{
    namespace
    {
        /** @brief 걸린 창구입니다(이미지에 하나 — 둘째는 거절). 함수 정적이라 등록자의 정적 초기화 순서와 무관하다. */
        SW_DEFINE_SUBSCRIPTION_TARGET( getVoiceDecoderTarget, IMonoAudioDecoder, "VoiceDecoder" )
    } // namespace

    IMonoAudioDecoder* IMonoAudioDecoder::find()
    {
        return getVoiceDecoderTarget().get();
    }

    Subscription IMonoAudioDecoder::subscribe( IMonoAudioDecoder* pDecoder )
    {
        return RegistrationUtil::bindOrLogError( getVoiceDecoderTarget(), pDecoder, "Voice decoder" );
    }
} // namespace sw
