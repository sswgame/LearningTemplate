/**
 * @file RenderGraphDump.h
 * @brief 컴파일된 렌더 그래프를 사람이 읽을 글로 적습니다(개발 명령 `render.graph`). 그래프 그림은 에디터가 `RenderGraphSnapshot` 으로 그린다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"

namespace sw
{
    class RenderGraph;

    /** @struct RenderGraphDump @brief 렌더 그래프의 컴파일된 순서를 글로 만듭니다. */
    struct SW_DEV_TOOLS_API RenderGraphDump
    {
        /**
         * @brief 컴파일된 순서를 레벨마다 적습니다. 레벨, 패스, 읽는 자원, 쓰는 자원이 들어 있습니다.
         * @details 무엇이 어떤 순서로, 무엇과 같은 레벨에서 나란히 기록되는지 알 수 있다. "왜 이 패스가 저 패스보다 먼저 도나" 에 답하는 함수다.
         */
        [[nodiscard]] static string describeCompiledOrder( const RenderGraph& graph );
    };
} // namespace sw
