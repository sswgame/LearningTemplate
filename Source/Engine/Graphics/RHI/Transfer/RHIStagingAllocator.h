/**
 * @file RHIStagingAllocator.h
 * @brief 고정 용량 스테이징 버퍼(업로드 링 · 되읽기 링)의 구간 할당기입니다(구간 할당과 구간마다의 회수). GPU 메모리는 백엔드가 쥐고, 이 할당기는 오프셋만 다룹니다.
 * @details 백엔드마다 다른 것은 링 메모리(GL 영속 매핑 PBO, DX12 업로드 힙, Vulkan 호스트 가시 버퍼)뿐이고, 구간을 어디에 잡고 언제 돌려받는지는 여기 한 곳이 정한다.
 *          그래서 GPU 없이 단위 테스트로 할당기의 규칙(가득 참, 구간마다의 회수, 빈 자리 재사용)을 확인할 수 있다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/SpanAllocator.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Graphics/RHI/Transfer/RHIStagingReservation.h"
#include "Engine/GraphicsCore/RHIFormat.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class RHIStagingAllocator;
    class RHITransferSerials;

    /**
     * @class RHIStagingSpan
     * @brief 링에서 잡은 구간 하나를 소유합니다. `RHIStagingAllocator::allocate` 가 채우고, `markSubmitted` 나 `free` 에 이동으로 한 번 돌려줍니다.
     * @details 이동 전용이다 — 복사하면 두 값이 같은 구간을 두 번 돌려준다. 돌려주지 않고 사라지면 소멸자가 `free` 한다(예전에는 평범한 구조체라
     *          실패 갈래 하나가 반납을 빠뜨리면 산 구간 수가 줄지 않아 단독 전송이 영원히 `Full` 이었다). 언리얼 `FRHILockTracker` 의 짝 맞추기를 소유 형식으로 둔 자리다.
     *          할당기를 `shutdown` · 다시 `initialize` 한 뒤에 남은 구간은 돌려줄 곳이 없어 조용히 버린다(세대가 다르다 — 링 메모리가 이미 사라졌다).
     */
    class SW_API RHIStagingSpan
    {
    public:
        RHIStagingSpan() = default;
        ~RHIStagingSpan();
        RHIStagingSpan( const RHIStagingSpan& )            = delete;
        RHIStagingSpan& operator=( const RHIStagingSpan& ) = delete;
        RHIStagingSpan( RHIStagingSpan&& other ) noexcept;
        RHIStagingSpan& operator=( RHIStagingSpan&& other ) noexcept;

        /** @brief 구간을 쥐고 있는지 묻습니다(잡지 못했거나 돌려준 뒤면 false). */
        [[nodiscard]] bool isValid() const { return _pAllocator != nullptr; }
        /** @brief 링 시작에서의 오프셋입니다. 링의 정렬 단위의 배수다. 단독 구간은 0 이다. */
        [[nodiscard]] uint64 getOffsetBytes() const { return _offsetBytes; }
        /** @brief 요청한 크기입니다. 0 이면 잡지 못한 구간이다. */
        [[nodiscard]] uint64 getSizeBytes() const { return _sizeBytes; }
        /** @brief 링보다 큰 요청이 링 밖에 받은 단독 구간인지 묻습니다 — 백엔드는 이 구간만을 위해 만든 버퍼(크기 `getSizeBytes`)를 쓴다. */
        [[nodiscard]] bool isSolo() const { return _bSolo != SW_FALSE; }

    private:
        friend class RHIStagingAllocator;
        RHIStagingSpan( RHIStagingAllocator& allocator, uint32 generation, uint64 offsetBytes, uint64 sizeBytes, bool bSolo );
        /** @brief 쥔 것을 놓습니다(돌려주지 않는다 — `unique_ptr::release` 와 같은 뜻). 할당기가 돌려받은 뒤 부른다. */
        void release();

    private:
        RHIStagingAllocator* _pAllocator{ nullptr }; ///< 돌려줄 할당기. null 이면 쥔 것이 없다
        uint64               _offsetBytes{ 0 };
        uint64               _sizeBytes{ 0 };
        uint32               _generation{ 0 }; ///< 잡을 때 할당기의 세대(`shutdown` · `initialize` 가 올린다)
        uint8                _bSolo{ SW_FALSE };
    };
} // namespace sw

namespace sw
{
    /** @brief `RHIStagingAllocator::allocate` 의 결과입니다. `RHITransferSerials::classifyStagingAllocation` 한 곳이 `RHISubmitResult` 로 옮깁니다(계약 2, 장치를 잃었으면 모두 `Rejected`). */
    enum class RHIStagingAllocateResult : uint8
    {
        Allocated, ///< 구간을 잡았다(`RHIStagingSpan::isSolo` 면 링 밖의 단독 구간)
        Full,      ///< 지금은 자리가 없지만 앞선 전송이 끝나면 생긴다(단독 구간이 있거나, 단독 요청이 링이 비기를 기다린다) → `Busy`
        TooLarge,  ///< 링 용량과 단독 상한을 모두 넘어 기다려도 못 받는다(또는 0 바이트) → `Rejected`
    };
} // namespace sw

namespace sw
{
    /**
     * @class RHIStagingAllocator
     * @brief 고정 용량 버퍼에서 구간을 잡고, 구간마다 따로 돌려받습니다. 돌려받은 자리는 버퍼 어디에 있든 다음 할당이 다시 씁니다.
     * @details 회수는 구간 단위다. 시리얼을 붙인 구간(`markSubmitted`)은 그 시리얼이 완료 워터마크 이하가 되면 돌아온다. 워터마크는 연속으로 끝난 시리얼의 끝이므로
     *          할당 순서와 시리얼 순서가 달라도(스레드 A 가 먼저 잡고 B 가 먼저 제출) 그 구간을 GPU 가 다 쓴 것이 보장된다. 시리얼 없이 놓은 구간(`free`)은 바로 돌아온다.
     *          아직 제출하지 않았거나 가져가지 않은 구간은 자기 바이트만 쥐고 다른 구간의 회수를 막지 않는다 — 가져가지 않은 되읽기 하나가 버퍼 전체를 막으면
     *          그 티켓을 쥔 스레드의 다음 읽기(`readbackTexture2DAndWait`)가 영원히 `Busy` 다. 그래도 쥔 구간들이 남은 자리를 다 차지하면 `Full`(`Busy`)이다.
     *          빈 자리는 정렬 단위를 한 칸으로 하는 `SpanAllocator`(가장 잘 맞는 빈 구간, 이웃 합치기, 시리얼을 번호로 쓰는 미뤄 돌려받기)가 쥔다.
     *          자기 뮤텍스는 잎(leaf)이라 백엔드의 어느 락 안에서나 부른다. 할당과 복사는 GPU 컨텍스트 밖에서 하고, 시리얼은 제출 뒤에 `markSubmitted` 로 붙인다.
     *
     *          링보다 큰 요청 한 장(단독 구간). `initialize` 의 단독 상한이 0 보다 크면, 링 용량보다 크고 상한 이하인 요청은 링에 산 구간이 하나도 없을 때만
     *          링 밖의 단독 구간(`_bSolo`)으로 받는다. 백엔드는 그 크기의 일회성 버퍼를 만들어 쓰고, 할당기가 구간을 돌려받은 뒤 지운다. 단독 구간이 살아 있는 동안
     *          다른 요청은 모두 `Full` 이다 — 그래서 스테이징 메모리 최고점은 max(링 용량, 가장 큰 한 장)이다. 상한을 넘으면 `TooLarge` 다.
     *          링이 비지 않아 `Full` 을 받은 단독 요청은 예약을 남겨, 예약 시간(`soloReservation`) 동안 새 링 요청도 `Full` 로 돌려 링이 비게 한다
     *          (작은 업로드가 끊이지 않아 큰 한 장이 굶는 것을 막는다). 단독 요청이 다시 올 때마다 예약이 연장되고, 다시 오지 않으면(호출자가 포기) 예약이 끝나 링 요청을 다시 받는다.
     */
    REFLECT( DevOnly )
    class SW_API RHIStagingAllocator
    {
    public:
        REFLECT_DEV_BODY();

        /// @brief 단독 요청의 예약 시간 기본값입니다. 예산판(`RHIStagingBudget`)과 같은 예약 형식(`RHIStagingReservation`)이라 값도 그쪽 하나를 쓴다.
        static constexpr Duration kSoloReservation = RHIStagingReservation::kDefaultDuration;

        RHIStagingAllocator();

        RHIStagingAllocator( const RHIStagingAllocator& )            = delete;
        RHIStagingAllocator& operator=( const RHIStagingAllocator& ) = delete;

        /**
         * @brief 용량과 정렬 단위, 단독 구간 규칙을 정하고 할당기를 비웁니다.
         * @param capacityBytes 링 전체 크기입니다. 정렬 단위의 배수로 내려 씁니다. 0 이면 모든 할당이 `TooLarge` 입니다.
         * @param alignmentBytes 구간 시작 오프셋의 정렬 단위이자 할당기의 한 칸입니다. 2 의 거듭제곱이어야 하고, 칸 수(`capacityBytes / alignmentBytes`)는 uint32 에 담겨야 합니다.
         * @param soloMaxBytes 링보다 큰 요청 한 장을 단독 구간으로 받을 상한입니다. 0 이면 단독 구간을 받지 않는다(백엔드가 일회성 버퍼를 만들 수 없을 때).
         * @param soloReservation `Full` 을 받은 단독 요청이 링 요청을 막는 시간입니다. 0 이면 예약하지 않는다.
         */
        void initialize( uint64 capacityBytes, uint64 alignmentBytes, uint64 soloMaxBytes, Duration soloReservation = kSoloReservation );
        /** @brief 할당기를 비우고 용량을 0 으로 되돌립니다. 링 메모리를 놓기 전에 부릅니다. */
        void shutdown();

        /**
         * @brief @p sizeBytes 를 담을 구간을 잡습니다. 먼저 @p completedSerial 이하로 끝난 구간을 모두 돌려받습니다.
         * @param completedSerial 전송 완료 워터마크입니다(`RHITransferSerials::getWatermark`).
         * @return `Allocated` 면 @p outSpan 이 유효합니다(링보다 크면 단독 구간). `Full` 과 `TooLarge` 면 @p outSpan 은 빈 구간입니다.
         *         단독 구간도 링 구간과 같이 `markSubmitted` 나 `free` 로 한 번 돌려줍니다(돌려주지 않으면 구간의 소멸자가 `free` 한다).
         */
        [[nodiscard]] RHIStagingAllocateResult allocate( uint64 sizeBytes, uint64 completedSerial, RHIStagingSpan& outSpan );

        /**
         * @brief 구간을 실은 전송의 시리얼을 붙입니다. 워터마크가 이 시리얼을 지나면 구간이 돌아옵니다.
         * @details 되읽기 링은 제출 때 붙이지 않는다(GPU 가 끝나도 CPU 가 아직 읽지 않았다). 결과를 버릴 때(`discardTextureReadback`)만 붙여 GPU 가 그 구간에 다 쓴 뒤 돌려받는다.
         */
        void markSubmitted( RHIStagingSpan&& span, uint64 serial );

        /** @brief 더 쓰지 않는 구간을 곧바로 돌려받습니다: 제출하지 못한 업로드 구간(컨텍스트를 얻지 못해 `Busy`), CPU 가 다 읽은 되읽기 구간(`takeTextureReadback`). */
        void free( RHIStagingSpan&& span );

        /** @brief @p completedSerial 이하로 끝난 구간을 모두 돌려받습니다. 기다리지 않습니다. */
        void freeCompleted( uint64 completedSerial );

        /** @brief 링에 쓸 수 있는 용량입니다(정렬 단위의 배수로 내린 값). 이보다 큰 할당은 단독 구간이거나 `TooLarge` 입니다. */
        [[nodiscard]] uint64 getCapacityBytes() const;
        /** @brief 단독 구간 한 장의 상한입니다. 0 이면 단독 구간을 받지 않습니다. */
        [[nodiscard]] uint64 getSoloMaxBytes() const;
        /** @brief 단독 구간을 아직 돌려받지 않았는지 묻습니다. 거짓이면 백엔드가 단독 구간의 버퍼를 지워도 됩니다(먼저 `freeCompleted` 로 끝난 구간을 돌려받는다). */
        [[nodiscard]] bool hasLiveSolo() const;

        /**
         * @brief 할당 결과 @p result 를 제출 결과로 옮기고, 받지 못했으면 잡은 구간을 놓고 이유를 로그로 남깁니다. DX12 · Vulkan · GL 의 `allocateStagingSpan` 이 같이 쓰는 뒷마무리다.
         * @details 세 백엔드는 할당기에 구간을 달라고 하고, 차 있으면 끝난 전송을 걷어 한 번 더 부르는 데까지는 자기 몫(걷는 방법이 백엔드마다 다르다)이다. 결과를 옮기고 구간을 놓고 이유를 남기는 일은 어느 백엔드에서나 같아 여기 한 곳에 둬서 로그 문구와 놓는 규칙이 어긋나지 않게 한다.
         *          옮기는 규칙은 `RHITransferSerials::classifyStagingAllocation` 하나다(잃은 장치면 무엇이든 `Rejected`).
         *          `Accepted` 면 @p span 이 유효하다 — 단독 구간(`isSolo`)이면 부르는 쪽이 그 크기의 일회성 버퍼를 만들어 붙이고, 못 만들면 `rejectSoloBufferFailure` 로 마무리한다.
         *          `Busy` 면 구간도 로그도 없다(앞선 전송이 끝나면 비므로 호출자가 다시 제출한다). `Rejected` 면 `Allocated` 였던 구간은 이미 놓았고 이유는 로그에 있다.
         *          단독 구간의 일회성 버퍼를 만드는 일(`vkCreateBuffer`, D3D12 업로드 힙, GL 영속 매핑 PBO)은 백엔드 고유라 여기 없다.
         * @param pBackend 로그에 넣는 백엔드 이름입니다("D3D12", "Vulkan", "GL").
         * @param pCaller 로그에 넣는 제출 함수 이름입니다.
         */
        [[nodiscard]] static RHISubmitResult completeAllocation( RHIStagingAllocator& tracker, const RHITransferSerials& serials, RHIStagingAllocateResult result, uint64 sizeBytes,
                                                                 const utf8* pBackend, const utf8* pCaller, RHIStagingSpan& span );

        /**
         * @brief 단독 구간의 일회성 버퍼를 만들지 못했을 때의 마무리입니다. 잡은 구간을 놓고 이유를 로그로 남기고 `Rejected` 를 돌려줍니다.
         * @details 다시 시도해도 같은 자리에서 실패할 수 있어 `Busy` 가 아니라 `Rejected` 다.
         */
        [[nodiscard]] static RHISubmitResult rejectSoloBufferFailure( RHIStagingAllocator& tracker, RHIStagingSpan& span, const utf8* pBackend, const utf8* pCaller );

        /**
         * @brief 구간을 잡고, 차 있으면 @p fnRetire() 로 끝난 전송을 걷어 한 번 더 본 뒤 `completeAllocation` 으로 마무리합니다. 링 템플릿(DX12 · Vulkan)과 GL 이 같이 쓰는 순서다.
         * @param fnRetire `bool()` 입니다. 걷지 못했으면(GL 이 컨텍스트를 빌리지 못했다) false 를 돌려주고 그때는 다시 보지 않는다.
         * @tparam TSerials `RHITransferSerials` 입니다. 이 헤더가 그 정의를 끌어오지 않으려고 형식 인자로 받는다.
         */
        template <typename TSerials, typename FnRetire>
        [[nodiscard]] static RHISubmitResult allocateAndComplete( RHIStagingAllocator& tracker, const TSerials& serials, uint64 sizeBytes, const utf8* pBackend, const utf8* pCaller, FnRetire&& fnRetire,
                                                                  RHIStagingSpan& outSpan )
        {
            RHIStagingAllocateResult result = tracker.allocate( sizeBytes, serials.getWatermark(), outSpan );
            if ( result == RHIStagingAllocateResult::Full && fnRetire() )
                result = tracker.allocate( sizeBytes, serials.getWatermark(), outSpan );
            return completeAllocation( tracker, serials, result, sizeBytes, pBackend, pCaller, outSpan );
        }

    private:
        /** @brief 바이트 크기를 할당기의 칸 수로 올림합니다. */
        [[nodiscard]] uint32 toSlotCount( uint64 sizeBytes ) const SW_REQUIRES_LOCK( _mutex );
        /** @brief `_mutex` 를 쥔 채 부릅니다. */
        void freeCompletedLocked( uint64 completedSerial ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 단독 구간을 돌려받습니다. `_mutex` 를 쥔 채 부릅니다. */
        void releaseSoloLocked() SW_REQUIRES_LOCK( _mutex );
        /** @brief @p span 이 이 할당기의 지금 세대 구간인지 봅니다(아니면 돌려줄 곳이 없다). `_mutex` 를 쥔 채 부릅니다. */
        [[nodiscard]] bool isCurrentLocked( const RHIStagingSpan& span ) const SW_REQUIRES_LOCK( _mutex );

    private:
        mutable mutex                      _mutex;
        SpanAllocator _slots               SW_GUARDED_BY( _mutex ); ///< 한 칸 = `_alignmentBytes`. 시리얼을 붙인 구간은 시리얼을 번호로 미뤄 돌려받는다
        uint64 _capacityBytes              SW_GUARDED_BY( _mutex );
        uint64 _alignmentBytes             SW_GUARDED_BY( _mutex );
        uint64 _soloMaxBytes               SW_GUARDED_BY( _mutex ); ///< 단독 구간 한 장의 상한. 0 이면 단독 구간을 받지 않는다
        uint64 _soloSizeBytes              SW_GUARDED_BY( _mutex ); ///< 살아 있는 단독 구간의 크기. 0 이면 없다
        uint64 _soloSerial                 SW_GUARDED_BY( _mutex ); ///< 단독 구간에 붙인 시리얼. 0 이면 아직 붙이지 않았다
        RHIStagingReservation _reservation SW_GUARDED_BY( _mutex ); ///< `Full` 을 받은 단독 요청이 링 요청을 막는 예약
        /// 아직 돌려받지 않은 구간 수다(시리얼을 붙였지만 워터마크가 아직 지나지 않은 구간과 단독 구간 포함). 테스트가 읽는다.
        PROPERTY( Transient )
        uint32 _liveCount  SW_GUARDED_BY( _mutex );
        uint32 _generation SW_GUARDED_BY( _mutex ); ///< `initialize` · `shutdown` 마다 오른다 — 그 앞에 잡은 구간은 돌려받지 않는다
    };
} // namespace sw
