/**
 * @file FrameRendererTestAccess.h
 * @brief 렌더러 안의 협력 객체(PSO 관리자 · 화면 출력 인코딩)를 테스트가 읽는 창구입니다(`FrameRenderer` 의 friend).
 * @details 배포 구성은 `Tests/` 를 짓지 않으므로 이 창구도 배포에 없다. 고치지 않고 읽기만 한다.
 */
#pragma once
#include "Engine/Renderer/Frame/FrameRenderer.h"

namespace sw
{
    struct FrameRendererTestAccess
    {
        /** @brief @p renderer 가 PSO 를 만들고 찾는 관리자입니다. 화면 쓰기가 고른 출력 PSO 를 테스트가 같은 조회(`findOutputPSO`)로 본다. */
        static const FramePSOManager& getPSOManager( const FrameRenderer& renderer ) { return renderer._psoManager; }
        /** @brief @p renderer 의 HDR 화면 출력 인코딩입니다. */
        static const FrameDisplayEncode& getDisplayEncode( const FrameRenderer& renderer ) { return renderer._displayEncode; }
    };
} // namespace sw
