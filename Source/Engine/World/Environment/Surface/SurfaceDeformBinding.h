/**
 * @file SurfaceDeformBinding.h
 * @brief 씬의 표면 변형 층을 렌더러에 거는 값(층 + 게시한 프레임 번호)입니다 — 렌더 패킷(`RenderFramePacket::_surfaceDeform`)이 렌더 스레드로 나른다.
 * @details 렌더러가 층(`SurfaceDeformLayer`)을 이 프레임까지 풀고, 텍스처는 엔진 텍스처 칸 `SurfaceDeform`, 창은 엔진 상수 `g_SurfaceDeformParams` 로 건다. 지면 · 지형 머티리얼의 정점 셰이더와
 *          그림자 패스가 같은 오프셋을, 물의 픽셀 셰이더가 물결을 읽는다(언리얼 런타임 가상 텍스처 변위 · 유니티 `Shader.SetGlobalTexture` 와 같은 자리 — 머티리얼 인스턴스마다 싣지 않는다).
 *          패킷 · 환경 칸이 RHI 헤더를 보지 않도록 층은 앞선 선언만 둔다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    class SurfaceDeformLayer;

    /** @brief 표면 변형 층 한 벌입니다(파일 머리말 참고). 층이 없으면 비어 있다. */
    struct SurfaceDeformBinding
    {
        shared_ptr<SurfaceDeformLayer> _pLayer{};         ///< 게임 스레드가 자국을 넣고 렌더 스레드가 푸는 층(그리는 동안 참조를 쥔다)
        uint64                         _frameSerial{ 0 }; ///< 이 패킷이 그릴 프레임(`SurfaceDeformLayer::publishFrame`) — 뒤 프레임이 넣은 자국은 읽지 않는다
    };
} // namespace sw
