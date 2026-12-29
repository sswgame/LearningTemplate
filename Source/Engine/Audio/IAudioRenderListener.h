/**
 * @file Engine/Audio/IAudioRenderListener.h
 * @brief 장치 없는 오프라인 렌더(믹서 최종 출력)를 보는 리스너 등록입니다 — 보는 쪽이 `SW_AUDIO_RENDER_LISTENER` 한 줄로 스스로 등록하고, 오디오 서비스는 렌더한 블록을 등록에 넘기기만 합니다.
 * @details 오프라인 렌더 덤프(`Dev/Tools/Client/Audio/AudioDumpSubsystem.cpp` 의 `-gv_audioDumpPath` — 배포 구성이 짓지 않는다)가 등록한다. 배포본에는 등록이 없어 서비스는 블록을 넘기지 않는다.
 *          언리얼 오디오 믹서의 `ISubmixBufferListener`(마스터 서브믹스 출력에 붙는 관찰자 등록)와 같은 자리다.
 *          오디오 서비스의 멤버(`Subscription::Target`)으로 두지 않는 까닭: 서비스는 게임 인스턴스마다 다시 서고, 덤프는 기동 범위에서 Dev DLL 정적 객체로 산다.
 *          정적 등록은 그 DLL 을 내리면 함께 빠져 두 수명을 잇는 자리가 따로 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Audio/AudioChannelLayout.h"

namespace sw
{
    /**
     * @class IAudioRenderListener
     * @brief 오프라인 렌더 출력을 보는 쪽입니다. 오프라인 렌더를 돌리는 스레드(게임 스레드의 서비스 `update`)에서 불립니다.
     */
    class IAudioRenderListener
    {
    public:
        virtual ~IAudioRenderListener() = default;

        /** @brief 렌더한 블록 하나입니다. @p pSample 은 채널 교차 표본 @p frameCount × 채널 수(@p layout)이고 호출 안에서만 유효합니다. */
        virtual void onRenderedBlock( const float32* pSample, uint32 frameCount, AudioChannelLayout layout ) = 0;
        /** @brief 지금 레이아웃의 스트림이 끝났습니다(레이아웃을 바꾸기 직전 · 서비스를 내릴 때). 쌓은 것을 마무리합니다. */
        virtual void onStreamEnded( AudioChannelLayout layout ) = 0;
    };

    /** @struct AudioRenderListenerRegistration @brief 등록 항목 하나입니다. 이름과 리스너는 등록한 이미지의 정적 저장소에 있습니다. */
    struct AudioRenderListenerRegistration
    {
        static constexpr const utf8* kEntryType = "audio render listener";

        const utf8*           _pName; ///< 리스너 이름(예: `AudioDump`)
        IAudioRenderListener* _pListener;

        const utf8* getEntryName() const { return _pName; }
        bool        isEntryValid() const { return _pListener != nullptr; }
        /** @brief 등록 목록입니다(이름 순). Engine 이미지의 함수 정적이라 등록한 이미지보다 오래 산다. */
        SW_API static RegistrationList<build::PresentInDev<const AudioRenderListenerRegistration>>& getEntries();
    };

    /**
     * @class AudioRenderListenerRegistry
     * @brief 오프라인 렌더 리스너 레지스트리입니다. 같은 이름이 둘이면 뒤의 것을 거절하고 오류를 남깁니다. 목록은 이름 순입니다. 게임 스레드와 정적 초기화에서만 쓴다.
     */
    class AudioRenderListenerRegistry : public NamedEntryRegistry<AudioRenderListenerRegistration>
    {
    public:
        /** @brief 등록 수입니다. 0 이면 서비스가 블록을 넘기지 않는다. */
        static uint32 getCount() { return AudioRenderListenerRegistration::getEntries().getCount(); }
        /** @brief 블록을 등록마다 넘깁니다. */
        SW_API static void notifyRenderedBlock( const float32* pSample, uint32 frameCount, AudioChannelLayout layout );
        /** @brief 스트림 끝을 등록마다 알립니다. */
        SW_API static void notifyStreamEnded( AudioChannelLayout layout );
    };

    /** @brief `SW_AUDIO_RENDER_LISTENER` 이 두는 정적 등록자입니다. */
    SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER( AudioRenderListenerAutoRegister, AudioRenderListenerRegistration );
} // namespace sw

/** @brief 오프라인 렌더 리스너를 등록합니다(.cpp 의 파일 범위, `namespace sw` 안). @p pListener 은 정적 수명의 리스너 객체 주소입니다. */
#define SW_AUDIO_RENDER_LISTENER( id, pName, pListener ) SW_STATIC_REGISTRATION( audioRenderListener, ::sw::AudioRenderListenerRegistration, ::sw::AudioRenderListenerAutoRegister, id, pName, pListener )
