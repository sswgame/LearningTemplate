/**
 * @file RHIBufferTransition.h
 * @brief 버퍼 · 텍스처 상태 전이와 서브리소스 범위, 버퍼 전이를 모아 한 번에 내는 묶음입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/vector.h"
#include "Core/Memory/LinearAllocator.h"

#include "Engine/Rendering/Graphics/Core/RHIFormat.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"

namespace sw
{
    class IRHICommandList;

    /**
     * @struct RHIBufferTransition
     * @brief 버퍼 하나의 상태 전이입니다(`IRHICommandList::transitionBuffers` 의 한 원소). 모으는 쪽은 `RHIBufferTransitionBatch` 다.
     */
    struct RHIBufferTransition
    {
        RHIBufferHandle _buffer{ 0 };
        RHIBufferState  _state{ RHIBufferState::Common };
    };

    /**
     * @struct RHISubresourceRange
     * @brief 텍스처의 밉 · 면(배열 칸) 구간입니다. 개수 `kAll` 은 "처음부터 끝까지" 다(기본값 — 자원 전체).
     * @details 언리얼 `FRHITransitionInfo` 의 MipIndex · ArraySlice(전부는 `AllSubresources`), Godot RD 의 슬라이스 범위와 같은 자리다.
     */
    struct RHISubresourceRange
    {
        static constexpr uint16 kAll = 0xFFFFu;

        uint16 _firstMip{ 0 };
        uint16 _mipCount{ kAll };
        uint16 _firstSlice{ 0 };
        uint16 _sliceCount{ kAll };

        // (밉, 면) 마다 하나인 뷰 · 프레임버퍼 표의 칸이다. 밉이 바깥, 면이 안쪽이다. 백엔드 넷이 같은 식을 따로 적던 것을 이 넷으로 모았다.
        /** @brief 표의 칸 수입니다(밉 수 × 면 수). */
        static constexpr uint32 getViewCount( uint32 mipCount, uint32 sliceCount ) { return mipCount * sliceCount; }
        /** @brief (@p mip, @p slice) 의 칸 번호입니다. 부르는 쪽이 `slice < sliceCount` 를 먼저 본다(아니면 다음 밉의 칸으로 샌다). */
        static constexpr uint32 getViewIndex( uint32 mip, uint32 slice, uint32 sliceCount ) { return mip * sliceCount + slice; }
        /** @brief 칸 번호 @p viewIndex 의 밉입니다. */
        static constexpr uint32 getViewMip( uint32 viewIndex, uint32 sliceCount ) { return viewIndex / sliceCount; }
        /** @brief 칸 번호 @p viewIndex 의 면입니다. */
        static constexpr uint32 getViewSlice( uint32 viewIndex, uint32 sliceCount ) { return viewIndex % sliceCount; }
    };

    /**
     * @struct RHITextureTransition
     * @brief 텍스처 하나의 상태 전이입니다(`IRHICommandList::transitionTextures` 의 한 원소). 그래프 레벨 프롤로그가 레벨의 장벽을 모은다.
     */
    struct RHITextureTransition
    {
        RHITextureHandle    _texture{ 0 };
        RHITextureState     _state{ RHITextureState::ShaderResource };
        RHISubresourceRange _range{}; ///< 옮길 밉 · 면(기본은 전체). 밉 하나를 그리며 다른 밉을 읽는 체인이 쓴다
    };

    /**
     * @class RHIBufferTransitionBatch
     * @brief 한 단계에서 낼 버퍼 전이 목록입니다. 같은 버퍼를 다시 넣으면 나중 상태가 이긴다(한 단계 안에서 한 버퍼는 한 상태로만 간다).
     * @details 프레임 패스는 디스패치마다 자기 버퍼를 전이했다 — 컬링은 뷰 수 × 넷(앞 둘 · 뒤 둘)의 `transitionBuffer` 를 냈고, DX12 는 그때마다 `ResourceBarrier( 1 )`,
     *          Vulkan 은 `vkCmdPipelineBarrier` 한 번이었다. 같은 단계의 전이를 모아 한 번에 내면 드라이버가 배리어를 한 번에 풀고 그 사이 GPU 가 비지 않는다
     *          (언리얼 RDG 가 패스 앞 전이를 한 배치로 내는 것과 같은 자리, 기억에 의존한 비교).
     *          목록과 칸 표는 받은 프레임 아레나에서 잡아 레벨마다 하나씩 만들어도 힙을 쓰지 않는다. GPU 방출기가 많은 레벨은 전이가 수백이라 같은 버퍼를 해시 표로 찾는다. 기록 스레드 하나가 쓴다.
     */
    class SW_API RHIBufferTransitionBatch
    {
    public:
        using TransitionList = vector<RHIBufferTransition, FrameAllocator<RHIBufferTransition>>;

        /** @param frameArena 목록이 사는 아레나입니다. 이 묶음보다 뒤에 비운다. 첫 `add` 전에는 아무것도 잡지 않는다. */
        explicit RHIBufferTransitionBatch( LinearAllocator& frameArena );
        ~RHIBufferTransitionBatch()                                            = default;
        RHIBufferTransitionBatch( const RHIBufferTransitionBatch& )            = delete;
        RHIBufferTransitionBatch& operator=( const RHIBufferTransitionBatch& ) = delete;

        /** @brief 버퍼 @p buffer 를 @p state 로 옮길 전이를 넣습니다. 핸들 0 은 넣지 않는다. 이미 든 버퍼면 상태만 바꾼다. */
        void add( RHIBufferHandle buffer, RHIBufferState state );
        /** @brief 모은 전이를 `transitionBuffers` 한 번으로 내고 목록을 비웁니다. 비었으면 아무것도 내지 않는다. */
        void flush( IRHICommandList& commands );
        /** @brief 아직 내지 않은 전이입니다(넣은 차례). */
        const TransitionList& getPending() const { return _listPending; }

    private:
        /** @brief @p buffer 가 든 칸이나, 없으면 넣을 빈 칸의 번호입니다. 표에는 늘 빈 칸이 있다. */
        size_t findSlot( RHIBufferHandle buffer ) const;
        /** @brief 칸 표를 두 배 넘게 키우고 목록을 다시 넣습니다. */
        void growSlots();

    private:
        TransitionList                         _listPending; ///< 넣은 차례
        vector<uint32, FrameAllocator<uint32>> _listSlot;    ///< 버퍼 → `_listPending` 번호 + 1(0 은 빈 칸). 크기는 2의 거듭제곱이고 절반까지만 채운다
    };
} // namespace sw
