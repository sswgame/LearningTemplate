/**
 * @file VFXEmitterBufferPool.h
 * @brief GPU 방출기들이 나눠 쓰는 입자 버퍼의 페이지와 그 구간 할당(`VFXEmitterBufferPool`)입니다. `VFXGPUSimulation` 이 소유합니다(렌더 스레드).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/Core/SpanAllocator.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"

namespace sw
{
    class IRHIDevice;

    /** @brief 방출기 여럿이 나눠 쓰는 버퍼 한 벌입니다. 프레임 그래프 등록 · 전이 · 바인딩의 단위다. */
    struct SW_API VFXEmitterPage
    {
        RHIStructuredBuffer _stateBuffer;    ///< 입자 상태(입자마다 두 칸 — 두 반쪽)
        RHIStructuredBuffer _particleBuffer; ///< 렌더 입력(GPUParticle)
        RHIStructuredBuffer _argsBuffer;     ///< 간접 인자 · 살아 있는 수 · 빈 인스턴스 칸 스택(vfx_simulate.hlsli 의 SW_VFX_ARGS_WORD_* — 방출기 구간의 첫 단어 기준)
        SpanAllocator       _particleSpans;  ///< 입자 단위 구간(렌더 입력은 그대로, 상태는 두 배 자리)
        SpanAllocator       _argsSpans;      ///< 인자 버퍼의 단어 단위 구간
        uint32              _frameSlot;      ///< 이번 프레임 표의 칸(`assignFrameSlots`). 쓰지 않는 프레임은 무효 번호
        uint8               _bSimulated : 1; ///< 이번 프레임 이 페이지의 방출기를 시뮬레이션한다 — 표 이름(`Particles` · `IdleParticles`)을 가른다
        uint8               _bRead      : 1; ///< 이번 프레임 정렬 · 메시 쓰기가 이 페이지를 읽는다

        VFXEmitterPage();
    };

    /** @brief 방출기 하나가 페이지에서 받은 구간입니다. `_pPage` 가 없으면 받지 않았다. */
    struct VFXEmitterSpan
    {
        VFXEmitterPage* _pPage{ nullptr }; ///< 풀이 소유한다. 구간이 남은 페이지는 놓지 않아 구간이 사는 동안 유효하다
        uint32          _particleFirst{ 0 };
        uint32          _particleCount{ 0 };
        uint32          _argsFirst{ 0 };
        uint32          _argsWordCount{ 0 };
    };

    /**
     * @class VFXEmitterBufferPool
     * @brief 방출기마다 버퍼 셋을 만드는 대신 큰 페이지에서 구간을 내줍니다.
     * @details 버퍼가 방출기마다 따로면 프레임 그래프 등록 · 전이 · 바인딩이 방출기 수만큼 든다. 페이지로 묶으면 그 비용이 페이지 수다(유니티 VFX Graph 의 인스턴싱이 같은 효과의
     *          인스턴스를 버퍼 하나에 모으는 것과 같은 자리, 언리얼 Niagara 는 디스패치를 묶는다).
     *          모자라면 페이지를 더한다 — 있는 페이지를 키우면 GPU 가 든 입자 상태를 복사해야 한다. 한 페이지에 들지 않는 풀은 제 크기의 페이지를 받는다.
     *          돌려받은 구간은 곧바로 다시 내준다: CPU 가 쓰지 않는 버퍼이고, 새 재생은 시작 디스패치(SW_VFX_FLAG_RESET)가 자기 단어를 모두 지운 뒤 큐 차례로 쓴다.
     */
    class SW_API VFXEmitterBufferPool
    {
    public:
        /// @brief 보통 페이지의 입자 수입니다. 방출기 풀은 대개 수백이라 수십 개가 한 페이지에 들고, 버퍼 셋의 합은 약 3 MB 다.
        static constexpr uint32 kPageParticleCount = 16384;
        /// @brief 보통 페이지가 입자마다 두는 인자 단어 수입니다. 방출기는 입자마다 두 단어(빈 칸 스택 · 살아 있는 칸)에 고정 단어와 그룹 · 격자 칸이 더 든다.
        static constexpr uint32 kPageArgsWordsPerParticle = 4;

        VFXEmitterBufferPool();
        ~VFXEmitterBufferPool();

        VFXEmitterBufferPool( const VFXEmitterBufferPool& )            = delete;
        VFXEmitterBufferPool& operator=( const VFXEmitterBufferPool& ) = delete;

        /** @brief 입자 @p particleCount 개와 인자 단어 @p argsWordCount 개의 구간을 @p outSpan 에 냅니다. 새 페이지의 버퍼를 만들지 못하면 false 입니다(이유는 `ensureCapacity` 가 남긴다). */
        [[nodiscard]] bool tryAllocate( IRHIDevice& device, uint32 particleCount, uint32 argsWordCount, VFXEmitterSpan& outSpan );
        /** @brief 구간을 돌려받고 @p inoutSpan 을 비웁니다. 받지 않은 구간이면 아무것도 하지 않습니다. */
        void free( VFXEmitterSpan& inoutSpan );
        /** @brief 구간이 하나도 남지 않은 페이지를 놓습니다. 보통 크기 하나는 남긴다 — 짧은 효과 하나가 뜨고 질 때마다 버퍼를 다시 만들지 않는다. */
        void releaseEmptyPages( IRHIDevice& device );
        /** @brief 모든 페이지를 놓습니다(디바이스가 없으면 핸들만 잊습니다). 내준 구간은 무효가 된다. */
        void release( IRHIDevice* pDevice );

        /** @brief 페이지의 이번 프레임 쓰임(시뮬레이션 · 읽기 · 표 칸)을 지웁니다. */
        void resetFrameUse();
        /** @brief 쓰임이 정해진 뒤 페이지마다 표 칸을 줍니다 — 시뮬레이션하는 페이지끼리, 읽기만 하는 페이지끼리 0 부터 센다(두 쪽은 이름이 다르다). */
        void assignFrameSlots();

        const vector<unique_ptr<VFXEmitterPage>>& getPages() const { return _listPage; }

    private:
        /** @brief 이 페이지에 두 구간이 모두 들면 @p outSpan 을 채우고 true 입니다. */
        [[nodiscard]] static bool tryAllocateFrom( VFXEmitterPage& page, uint32 particleCount, uint32 argsWordCount, VFXEmitterSpan& outSpan );
        static void               releasePage( VFXEmitterPage& page, IRHIDevice* pDevice );

    private:
        vector<unique_ptr<VFXEmitterPage>> _listPage; ///< 구간이 페이지 주소를 들어 자리가 바뀌지 않게 따로 할당한다
    };
} // namespace sw
