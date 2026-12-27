#include "pch.h"

#include "Engine/Audio/Interface/IMonoAudioDecoder.h"

#include "Core/Registry/RegistrationSlot.h"

namespace sw
{
    namespace
    {
        struct IMonoAudioDecoderInternal
        {
            /** @brief 걸린 창구입니다(이미지에 하나 — 둘째는 거절). 함수 정적이라 등록자의 정적 초기화 순서와 무관하다. */
            static SW_DEFINE_REGISTRATION_SLOT( getSlot, IMonoAudioDecoder, "VoiceDecoder" )
        };
    } // namespace

    IMonoAudioDecoder* IMonoAudioDecoder::find()
    {
        return IMonoAudioDecoderInternal::getSlot().get();
    }

    Subscription IMonoAudioDecoder::subscribe( IMonoAudioDecoder* pDecoder )
    {
        return IMonoAudioDecoderInternal::getSlot().bind( pDecoder, "Voice decoder" );
    }
} // namespace sw
