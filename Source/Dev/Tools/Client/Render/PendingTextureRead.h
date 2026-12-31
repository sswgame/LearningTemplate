/**
 * @file PendingTextureRead.h
 * @brief 텍스처 밉 하나를 기다리지 않고 CPU 로 읽는 전송 하나입니다(`PendingTextureRead`) — 프레임 끝에 내고 이후 프레임이 폴링한다.
 */
#pragma once
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHITransferTicket.h"

namespace sw
{
    class IRHIDevice;

    /**
     * @class PendingTextureRead
     * @brief 읽기 티켓의 소유자입니다. 가져가지 않은 채 사라지면 버립니다. 렌더 스레드에서만 쓴다.
     * @details `RHITransferUtil::PendingReadback` 은 쥔 동안 같은 스레드의 `...AndWait`(스크린샷)를 단언으로 막아 여러 프레임에 걸쳐 쥘 수 없다.
     */
    class PendingTextureRead
    {
    public:
        PendingTextureRead() = default;
        ~PendingTextureRead() { discard(); }
        PendingTextureRead( const PendingTextureRead& )            = delete;
        PendingTextureRead& operator=( const PendingTextureRead& ) = delete;

        /** @brief 낸 읽기가 있으면 true 입니다. */
        bool isSubmitted() const { return _ticket.isValid(); }
        /** @brief @p texture 의 밉 @p mip 읽기를 냅니다. `Accepted` 가 아니면 아무것도 쥐지 않는다(`Busy` 는 다음 프레임에 다시 낸다). */
        [[nodiscard]] RHISubmitResult submit( IRHIDevice& device, RHITextureHandle texture, uint32 mip );
        /** @brief 낸 읽기를 봅니다. `Pending` 이면 아직이고, `Ready` 면 @p outBytes 에 옮겼으며, 나머지는 실패다(뒤의 둘은 읽기를 놓는다). */
        [[nodiscard]] AsyncLoadState poll( vector<uint8>& outBytes );
        /** @brief 마지막으로 낸 읽기의 밉 크기 · 행 바이트입니다. */
        const RHITextureMipSpan& getLayout() const { return _layout; }
        /** @brief 낸 읽기를 버립니다. 멱등입니다. */
        void discard();

    private:
        IRHIDevice*       _pDevice{ nullptr };
        RHITransferTicket _ticket{};
        RHITextureMipSpan _layout{};
    };
} // namespace sw
