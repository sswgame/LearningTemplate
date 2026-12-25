/**
 * @file RHIUploadLog.h
 * @brief 버퍼 갱신 · 텍스처 전송이 지금 기록하는 프레임이 쓰는 자원에 가는지 봅니다(개발 구성).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_map.h"

#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"

namespace sw
{
    /**
     * @class RHIUsedHandleSet
     * @brief 이번 프레임이 쓴 자원 핸들(packed 값)의 잠금 없는 집합입니다. 기록 워커가 명령마다 넣고, 되읽기 · 전송 판정이 아무 스레드에서 묻는다.
     * @details 크기가 고정된 열린 주소 해시 표다. 칸 하나를 0 에서 값으로 CAS 하는 것이 넣기의 전부라 명령마다 잠금도 노드 할당도 없다(배포 구성도 명령마다 부른다).
     *          표가 차서(`kMaxProbe` 칸 안에 자리가 없을 때) 못 넣으면 넘침 표지를 세우고, `contains` 는 그 프레임 끝까지 늘 true 로 답한다 — 놓친 쓰임이 되읽기를 통과시키는 것보다
     *          되읽기를 거절하는 쪽이 안전하다. `clear` 는 프레임을 여는 쪽(기록이 시작되기 전)만 부른다.
     */
    class RHIUsedHandleSet
    {
    public:
        /** @brief 표를 비웁니다. 기록하는 스레드가 없을 때만 부른다. */
        void clear()
        {
            for ( atomic<uint64>& slot : _arrSlot )
            {
                slot.store( kEmpty, std::memory_order_relaxed );
            }
            _bOverflow.store( false, std::memory_order_relaxed );
        }
        /** @brief @p packed 를 넣습니다. 자리가 없으면 false 이고 넘침 표지를 세운다. */
        bool insert( uint64 packed )
        {
            size_t index = getHomeIndex( packed );
            for ( uint32 probe = 0; probe < kMaxProbe; ++probe )
            {
                uint64 current = _arrSlot[index].load( std::memory_order_relaxed );
                if ( current == packed )
                    return true;
                // 실패한 CAS 는 current 를 이긴 쪽의 값으로 채운다 — 같은 핸들이면 끝, 다른 핸들이면 다음 칸이다.
                const bool bClaimed = current == kEmpty && _arrSlot[index].compare_exchange_strong( current, packed, std::memory_order_release, std::memory_order_relaxed );
                if ( bClaimed || current == packed )
                    return true;
                index = ( index + 1 ) & kMask;
            }
            _bOverflow.store( true, std::memory_order_relaxed );
            return false;
        }
        /** @brief @p packed 를 뺍니다(놓은 자원). 칸은 묘비로 남아 뒤의 탐색을 끊지 않는다. */
        void erase( uint64 packed )
        {
            size_t index = getHomeIndex( packed );
            for ( uint32 probe = 0; probe < kMaxProbe; ++probe )
            {
                const uint64 current = _arrSlot[index].load( std::memory_order_acquire );
                if ( current == packed )
                {
                    _arrSlot[index].store( kTombstone, std::memory_order_relaxed );
                    return;
                }
                if ( current == kEmpty )
                    return;
                index = ( index + 1 ) & kMask;
            }
        }
        /** @brief @p packed 가 들어 있거나 표가 넘쳤으면 true 입니다. */
        [[nodiscard]] bool contains( uint64 packed ) const
        {
            size_t index = getHomeIndex( packed );
            for ( uint32 probe = 0; probe < kMaxProbe; ++probe )
            {
                const uint64 current = _arrSlot[index].load( std::memory_order_acquire );
                if ( current == packed )
                    return true;
                if ( current == kEmpty )
                    break;
                index = ( index + 1 ) & kMask;
            }
            return _bOverflow.load( std::memory_order_relaxed );
        }

    private:
        static constexpr size_t kCapacity       = size_t{ 1 } << 14; ///< 한 프레임이 쓰는 자원 수(수백)보다 훨씬 크다. 128 KiB
        static constexpr size_t kMask           = kCapacity - 1;
        static constexpr uint32 kMaxProbe       = 64;
        static constexpr uint64 kEmpty          = 0;                     ///< 무효 핸들 값이라 넣지 않는다
        static constexpr uint64 kTombstone      = ~uint64{ 0 } - 1;      ///< 칸 번호 · 세대가 모두 최댓값 근처라 어느 핸들 표도 내지 않는다(백버퍼는 ~0)
        static constexpr uint64 kHashMultiplier = 0x9E3779B97F4A7C15ull; ///< 황금비 곱셈 해시(Fibonacci hashing) — 칸 번호 · 세대가 섞이게
        static constexpr uint32 kHashShift      = 40;                    ///< 곱한 값의 윗 24 비트에서 칸을 고른다

        [[nodiscard]] static size_t getHomeIndex( uint64 packed ) { return static_cast<size_t>( ( packed * kHashMultiplier ) >> kHashShift ) & kMask; }

        atomic<uint64> _arrSlot[kCapacity]{};
        atomic<bool>   _bOverflow{ false }; // NOLINT(sw-bool-flag): atomic
    };

    /**
     * @class RHIUploadLog
     * @brief 자원마다 첫 내용을 올린 프레임과, 이번 프레임이 전이 · 복사 · 렌더 타깃으로 기록한 자원입니다. 디바이스가 버퍼 · 텍스처 하나씩 든다.
     * @details 프레임을 기록하지 않는 스레드의 버퍼 갱신과 모든 텍스처 전송은 아직 내지 않은 기록보다 먼저 실행된다(DX12 · Vulkan 은 앞서 내는 리스트, WebGPU 는 큐 쓰기, DX11 · GL 은
     *          즉시 컨텍스트). 이번 프레임이 이미 기록한 자원이면 추적 상태는 기록한 값인데 실제 상태는 프레임 앞의 것이라 배리어가 어긋나고, 먼저 기록한 드로우가 새 내용을 본다.
     *          판정은 백엔드 상태가 아니라 다섯 백엔드에 공통인 사실이다:
     *          - 이번 프레임이 그 자원의 전이 · 복사 · 렌더 타깃을 기록했거나(`hasRecordedUse`),
     *          - 첫 내용이 이번 프레임을 열기 전에 올라갔다(`hasEarlierContent`). 바인딩은 세지 않는다 — bindless 번호는 루트 상수 · 구조 버퍼 안의 값으로도 건너가 기록 자리에서 다 볼 수
     *            없다. 앞 프레임에 내용이 올라간 자원은 이번 프레임이 읽을 수 있는 자원이다.
     *          새 자원의 첫 내용(이번 프레임 안에 만들어 나눠 올리는 것도)은 지나간다. 언리얼은 다른 스레드의 갱신을 RHI 명령 리스트로만 받아 이 모양이 없다.
     */
    template <typename THandle>
    class RHIUploadLog
    {
    public:
        /** @brief 이 스레드가 기록할 새 프레임을 엽니다. 지난 프레임의 쓰임을 잊습니다. */
        void beginFrame();
        /** @brief 프레임을 닫습니다. 다음 `beginFrame` 까지 어느 갱신도 잘못이 아니다. */
        void endFrame();

        /** @brief @p handle 에 내용이 올라갔다고 적습니다(처음 한 번만 남는다). */
        void recordContent( THandle handle );
        /** @brief 이번 프레임이 @p handle 의 전이 · 복사 · 렌더 타깃을 기록했다고 적습니다. 잠금이 없다(기록 워커가 명령마다 부른다). */
        void recordUse( THandle handle );
        /** @brief 놓은 자원을 잊습니다. */
        void remove( THandle handle );

        /** @brief 열린 프레임이 @p handle 의 쓰임을 기록했으면 true 입니다(어느 스레드가 묻든). */
        [[nodiscard]] bool hasRecordedUse( THandle handle ) const;
        /** @brief 프레임이 열려 있고 @p handle 의 첫 내용이 그 프레임보다 먼저 올라갔으면 true 입니다 — 그 프레임이 읽을 수 있다. */
        [[nodiscard]] bool hasEarlierContent( THandle handle ) const;
        /** @brief 다른 스레드가 지금 기록하는 프레임이 @p handle 을 쓰면 true 입니다(위 두 사실). 프레임을 기록하는 스레드 자신이면 false 입니다. */
        [[nodiscard]] bool isUsedByFrameOnOtherThread( THandle handle ) const;

    private:
        [[nodiscard]] bool hasRecordedUseLocked( THandle handle ) const SW_REQUIRES_LOCK( _mutex );
        [[nodiscard]] bool hasEarlierContentLocked( THandle handle ) const SW_REQUIRES_LOCK( _mutex );

    private:
        unordered_map<THandle, uint64> _mapContentFrame SW_GUARDED_BY( _mutex ); ///< 자원 → 첫 내용을 올린 프레임 번호
        RHIUsedHandleSet                                _usedThisFrame;          ///< 잠금 없음(`clear` 는 `beginFrame` 만 부른다)
        thread::id _frameThreadID                       SW_GUARDED_BY( _mutex ); ///< 프레임을 기록하는 스레드(프레임 밖이면 빈 값)
        uint64 _frameNumber                             SW_GUARDED_BY( _mutex ){ 0 };
        mutable mutex                                   _mutex;
    };

    extern template class SW_API_EXTERN_TEMPLATE RHIUploadLog<RHIBufferHandle>;
    extern template class SW_API_EXTERN_TEMPLATE RHIUploadLog<RHITextureHandle>;
} // namespace sw
