#pragma once

#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @enum RHIIndirectDrawPath @brief 간접 드로우 하나를 내는 길입니다(`RHIIndirectDrawPathInfo::select`). 개수 버퍼나 멀티 드로우를 가진 백엔드(DX12 · Vulkan · GL)가 쓴다. */
    ENUM()
    enum class RHIIndirectDrawPath : uint8
    {
        CountBuffer, ///< GPU 가 적은 개수로 한 번(`vkCmdDraw*IndirectCount` · `glMultiDraw*IndirectCount` · 개수 버퍼를 준 `ExecuteIndirect`)
        MultiDraw,   ///< 커맨드 수만큼 한 번에
        EachCommand, ///< 멀티 드로우가 없어 커맨드마다 한 번
        Drop,        ///< 준 개수 버퍼가 부서져 버린다
    };

    /** @brief `RHIIndirectDrawPath` 의 주인입니다. */
    struct RHIIndirectDrawPathInfo
    {
        /**
         * @brief 간접 드로우의 길을 고릅니다. 개수 버퍼 → 멀티 드로우 → 커맨드마다 차례다.
         * @param bCountBufferGiven     부르는 쪽이 개수 버퍼를 줬는가
         * @param bCountBufferSupported 장치가 개수 버퍼 그리기를 하는가
         * @param bCountBufferResolved  준 개수 버퍼가 산 네이티브 버퍼로 풀렸는가
         * @param bMultiDrawIndirect    장치가 한 번에 여러 커맨드를 그리는가
         * @details 개수 버퍼를 줬고 장치가 하는데 버퍼가 부서졌으면 버린다. 상한만큼 그리면 GPU 가 적지 않은 뒤쪽 인자까지 그린다.
         *          장치가 못 하면 상한만큼 그리는 것이 `drawIndirect` 계약이다. 부르는 쪽은 `RHICapabilities::_bDrawIndirectCount` 로 압축 여부를 정한다.
         */
        static constexpr RHIIndirectDrawPath select( bool bCountBufferGiven, bool bCountBufferSupported, bool bCountBufferResolved, bool bMultiDrawIndirect )
        {
            if ( bCountBufferGiven && bCountBufferSupported )
                return bCountBufferResolved ? RHIIndirectDrawPath::CountBuffer : RHIIndirectDrawPath::Drop;
            return bMultiDrawIndirect ? RHIIndirectDrawPath::MultiDraw : RHIIndirectDrawPath::EachCommand;
        }
    };
} // namespace sw
