/**
 * @file IMonoAudioDecoder.h
 * @brief 립싱크가 음성 파일을 모노 PCM 으로 푸는 창구입니다 — 얼굴 애니메이션 · 립싱크 임포트는 오디오 헤더를 읽지 않습니다.
 *        층 2(`Audio/Interface`)에 둔다 — 구현하는 오디오(바닥 기능 층)가 부르는 애니메이션(그 위 층)을 보지 않도록, `ISoundPlayer` 와 같은 자리다.
 * @details 구현은 오디오 폴더(`Engine/Audio/Asset/MonoAudioDecoder.cpp`)의 정적 등록 하나다. 전용 서버 구성은 오디오를 짓지 않아 창구가 없다 —
 *          에디터의 립싱크 임포트(`LipSyncImporter`)는 창구가 없으면 오류로 멈추고, 런타임 립싱크는 임포트가 만든 비즘 트랙만 쓴다(`IShaderCookProvider` 와 같은 갈림).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/EngineFwd.h"

namespace sw
{
    /** @class IMonoAudioDecoder @brief 음성 에셋을 모노 샘플로 풉니다. 어느 스레드에서 불러도 됩니다(상태가 없다). */
    class SW_API IMonoAudioDecoder
    {
    public:
        virtual ~IMonoAudioDecoder() = default;

        /**
         * @brief @p assetID 를 읽어 모노 샘플(-1..1)과 표본율로 풉니다.
         * @return 읽지 못했거나 풀 수 없는 형식이면 false 입니다(오류는 디코더가 남긴다).
         */
        [[nodiscard]] virtual bool decodeMono( const AssetID& assetID, vector<float32>& outListSample, uint32& outSampleRate ) = 0;

        /** @brief 등록된 창구입니다. 오디오를 짓지 않는 구성(전용 서버)은 nullptr 입니다. */
        [[nodiscard]] static IMonoAudioDecoder* find();

        /** @struct AutoRegister @brief 오디오 폴더가 정적 객체로 창구를 겁니다(이미지에 하나) — 공통 틀 `StaticAutoRegister` 라 건 이미지가 내려가면 뗀다. */
        SW_DEFINE_STATIC_AUTO_REGISTER( AutoRegister, IMonoAudioDecoder*, &IMonoAudioDecoder::subscribe );

    private:
        /** @brief 창구를 걸고 그 걸기를 소유하는 구독을 돌려줍니다(정적 등록자가 든다). 이미 다른 창구가 걸려 있으면 공용 거절 로그를 남기고 빈 구독입니다(이미지에 하나다). */
        [[nodiscard]] static Subscription subscribe( IMonoAudioDecoder* pDecoder );
    };
} // namespace sw
