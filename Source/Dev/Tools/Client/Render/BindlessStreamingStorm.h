/**
 * @file BindlessStreamingStorm.h
 * @brief 텍스처 스트리밍 폭주를 흉내 내는 개발 전용 부하입니다(`BindlessStreamingStorm`, bindless 계획 장면 S4). `-gv_stressTestBindlessChurn=N` 이 켠다.
 * @details 프레임마다 앞 프레임에 등록한 번호 N 개를 놓고 새로 N 개를 등록한다. 텍스처 캐시가 로드 · 내림마다 번호를 받고 놓는 길(`registerBindlessTexture` ·
 *          `unregisterBindlessTexture`)을 같은 잠금(`_bindlessMutex`) 아래에서 돌려, 공간별 최고 생존 수(`RT.Bindless.peakTextures`)와 잠금 대기(`RT.Bindless.lockWait`)를 잰다.
 *          주 렌더러가 `IRenderDebugChecks` 로 부른다(배포 구성은 짓지 않는다).
 */
#pragma once
#include "Core/Container/vector.h"

#include "Engine/Graphics/RHI/RHITextureSlot.h"

namespace sw
{
    class IRHIDevice;

    /**
     * @class BindlessStreamingStorm
     * @brief 파일 머리말 참고. 렌더 스레드에서만 쓴다.
     */
    class BindlessStreamingStorm
    {
    public:
        /** @brief 앞 프레임의 번호를 놓고 새 번호를 등록합니다. 프레임 업로드 단계 바로 뒤(병렬 기록 밖)에 부른다. 스위치가 0 이면 쥔 것만 놓는다. */
        void service( IRHIDevice& device );
        /** @brief 번호와 텍스처를 놓습니다(렌더러가 장치 자원을 놓을 때). 여러 번 불러도 된다. */
        void release( IRHIDevice* pDevice );

    private:
        RHITextureSlot             _texture{};   ///< 번호가 가리킬 1x1 텍스처 하나(번호만 늘린다 — 텍스처를 만들고 부수는 비용은 재지 않는다)
        vector<RHITextureSRVIndex> _listIndex{}; ///< 앞 프레임에 등록한 번호
    };
} // namespace sw
