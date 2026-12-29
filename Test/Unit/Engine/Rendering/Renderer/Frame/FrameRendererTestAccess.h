/**
 * @file FrameRendererTestAccess.h
 * @brief 렌더러 안의 협력 객체(PSO 관리자 · 화면 출력 인코딩)를 테스트가 읽는 도우미입니다(`PROPERTY( NoSave )` 개발 구성 칸).
 * @details 배포 구성은 `Test/` 를 짓지 않으므로 이 도우미도 배포에 없다. 고치지 않고 읽기만 한다.
 */
#pragma once
#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

namespace sw
{
    struct FrameRendererTestAccess
    {
        static constexpr const utf8* kStatusField = "_status";

        static constexpr const utf8* kPSOManagerField    = "_psoManager";
        static constexpr const utf8* kDisplayEncodeField = "_displayEncode";

        /** @brief @p renderer 가 PSO 를 만들고 찾는 관리자입니다. 화면 쓰기가 고른 출력 PSO 를 테스트가 같은 조회(`findOutputPSO`)로 본다. */
        static const FramePSOManager& getPSOManager( const FrameRenderer& renderer ) { return test::ReflectedFieldRead::readReference<FramePSOManager>( renderer, kPSOManagerField ); }
        /** @brief @p renderer 의 HDR 화면 출력 인코딩입니다. */
        static const FrameDisplayEncode& getDisplayEncode( const FrameRenderer& renderer ) { return test::ReflectedFieldRead::readReference<FrameDisplayEncode>( renderer, kDisplayEncodeField ); }
        static FrameRendererStatus       getStatus( const FrameRenderer& self ) { return test::ReflectedFieldRead::readReference<atomic<FrameRendererStatus>>( self, kStatusField ); }
    };
} // namespace sw
