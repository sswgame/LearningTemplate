/**
 * @file PassConstantRing.h
 * @brief 프레임마다 되감는 패스 상수버퍼 슬롯 링입니다. 드로우마다 하나씩 나눠 줍니다.
 * @details `updateConstantBuffer` 는 버퍼의 프레임 슬롯 하나에 쓰고 GPU 는 제출 뒤에 읽습니다. 그래서 여러 드로우가
 *          같은 버퍼를 쓰면 모두 마지막에 쓴 값을 봅니다. 한 패스의 드로우들이 서로를 덮어쓰는 문제이며,
 *          RenderPassGPUTest.MultiBatchPassKeepsPerBatchConstants 가 검증합니다. 언리얼도 드로우별 느슨한 파라미터는 드로우마다
 *          유니폼 버퍼를 따로 잡습니다. 여기서는 슬롯을 미리 만들어 두고 원자 커서로 나눠 줍니다. 패스가 병렬로
 *          기록되므로 락 없이 분배해야 합니다.
 *
 *          0 번 슬롯은 프레임 시드 전용입니다(직렬 경로의 `FramePassContext` 가 듭니다). 패스와 드로우는 1 번부터 받습니다.
 *
 *          뷰 · 프레임마다 한 번 올리는 엔진 상수 버퍼(ViewCB · FrameCB)도 이 링의 슬롯을 쓴다. 첫 패스가 슬롯을 잡아 올리고 표(`SharedConstantBufferTable`)에
 *          남기면 그 뷰 · 프레임의 뒤 패스는 표에서 찾아 같은 슬롯을 건다(언리얼 View 유니폼 버퍼 · 유니티 UnityPerCamera 를 뷰마다 한 번 만드는 자리).
 */
#pragma once
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"

#include "Engine/EngineMinimal.h"
#include "Engine/Graphics/RHI/RHIConstantBuffer.h"
#include "Engine/Graphics/RHI/RHIHandle.h"

namespace sw
{
    class IRHIDevice;

    /**
     * @class SharedConstantBufferTable
     * @brief 뷰 · 프레임마다 한 번 올린 엔진 상수 버퍼의 슬롯 표입니다(배치 해시 → 링 슬롯). 패스는 병렬로 기록되므로 잠근다.
     * @details 배치 해시마다 칸 하나다. 같은 버퍼라도 셰이더마다 배치가 다르면(컴파일러가 버린 칸) 바이트가 달라서다. 보통은 한 칸이다.
     *          뷰 · 프레임이 시작할 때 `reset` 하고(렌더 스레드, 기록 밖), 패스 기록 중에는 `findOrMake` 만 부른다.
     */
    class SharedConstantBufferTable
    {
    public:
        /// @brief 한 뷰 · 프레임에서 서로 다른 배치 수의 상한입니다. 넘으면 표에 남기지 않고 부른 패스가 제 슬롯을 쓴다(그림은 맞고 슬롯만 더 든다).
        static constexpr uint32 kMaxEntryCount = 8;

        /** @brief 표의 칸 하나입니다. */
        struct Entry
        {
            uint64            _layoutHash{ 0 };
            uint64            _bytesHash{ 0 }; ///< 올린 바이트의 해시. 뒤 패스가 같은 배치로 다른 바이트를 만들면 그 패스가 뷰 · 프레임 칸을 고쳐 쓴 것이다
            RHIBufferSRVIndex _index{ kInvalidDescriptorIndex };
        };

        SharedConstantBufferTable()                                              = default;
        SharedConstantBufferTable( const SharedConstantBufferTable& )            = delete;
        SharedConstantBufferTable& operator=( const SharedConstantBufferTable& ) = delete;

        /** @brief 뷰 · 프레임이 바뀌었습니다. 칸을 비우고 세대를 올립니다(패스 문맥이 기억한 칸이 무효가 된다). */
        void reset()
        {
            ScopedLock<mutex> lock{ _mutex };
            _entryCount = 0;
            ++_generation;
        }
        /** @brief 지금 세대입니다. 패스 문맥이 마지막으로 찾은 칸을 다시 써도 되는지 가른다. 기록 중에는 바뀌지 않는다. */
        uint32 getGeneration() const { return _generation; }

        /**
         * @brief 배치 @p layoutHash 의 칸을 찾고, 없으면 @p make() 로 만들어 남깁니다. @p make 는 잠근 채 불린다(같은 칸을 두 패스가 함께 올리지 않는다).
         * @param make `Entry()` — 링 슬롯을 잡고 바이트를 올린 칸. 슬롯을 못 잡았으면 `_index` 가 무효이고 표에 남기지 않는다.
         */
        template <typename TMake>
        Entry findOrMake( uint64 layoutHash, TMake&& make )
        {
            ScopedLock<mutex> lock{ _mutex };
            for ( uint32 index = 0; index < _entryCount; ++index )
            {
                if ( _arrEntry[index]._layoutHash == layoutHash )
                    return _arrEntry[index];
            }
            Entry made       = make();
            made._layoutHash = layoutHash;
            if ( made._index != kInvalidDescriptorIndex && _entryCount < kMaxEntryCount )
                _arrEntry[_entryCount++] = made;
            return made;
        }

    private:
        mutex  _mutex;
        Entry  _arrEntry[kMaxEntryCount]{};
        uint32 _entryCount{ 0 };
        uint32 _generation{ 1 }; ///< 0 은 "찾은 적 없음" 이라 1 부터다
    };

    /**
     * @class PassConstantRing
     * @brief 패스와 드로우 상수 버퍼 슬롯의 소유자입니다. 만들고(initialize, ensureCapacity), 나눠 주고(acquire), 놓습니다(release).
     */
    class SW_API PassConstantRing
    {
    public:
        /// @brief 처음 만들어 두는 슬롯 수입니다. 배치 수에 따라 `ensureCapacity` 가 더 키웁니다.
        static constexpr uint32 kInitialSlotCount = 64;
        /// @brief 슬롯 상한입니다. 모자라면 슬롯을 빌려주지 않고(그 패스는 그리지 않는다) 오류를 남깁니다 — 마지막 슬롯을 공유하지 않습니다.
        static constexpr uint32 kMaxSlotCount = 4096;
        /// @brief 슬롯 하나의 바이트 수입니다. 엔진 PassCB 레이아웃(리플렉션 — 하늘 대기 · 안개 행으로 768 을, 2026-11-09 머지들로 1520 을 넘었다)이 이 안에 들어야 합니다.
        ///        DX12 상수 버퍼 뷰는 256 바이트 배수여야 합니다. 넘는 레이아웃은 `ShaderParameterBinder` 가 올리지 않고 오류로 알린다(작은 슬롯 뒤를 쓰지 않는다 — 시나리오 로그가 잡는다).
        static constexpr uint32 kSlotBytes = 2048;

        PassConstantRing();
        ~PassConstantRing() = default;

        PassConstantRing( const PassConstantRing& )            = delete;
        PassConstantRing& operator=( const PassConstantRing& ) = delete;

        /** @brief 초기 슬롯(kInitialSlotCount)을 만듭니다. 이미 있으면 그대로 true 입니다. */
        [[nodiscard]] bool initialize( IRHIDevice* pDevice );
        /** @brief 슬롯을 디바이스에 돌려주고 비웁니다. 디바이스가 살아 있을 때 부릅니다. */
        void release( IRHIDevice* pDevice );
        /** @brief 디바이스가 이미 사라졌을 때 부릅니다. 핸들만 잊습니다(destroy 를 부르면 해제 후 사용입니다). */
        void clear();

        /** @brief 프레임 시작: 커서를 1번 슬롯으로 되돌리고 고갈 경고 래치를 해제합니다. 뷰 · 프레임 표도 비운다(슬롯이 되감겼다). */
        void beginFrame();
        /** @brief 뷰 하나의 기록을 시작합니다. 뷰 표를 비워 이 뷰의 첫 패스가 제 ViewCB 를 올리게 한다(렌더 스레드, 기록 밖). */
        void beginView() { _viewTable.reset(); }
        /** @brief 뷰마다 한 번 올린 ViewCB 슬롯 표입니다. */
        SharedConstantBufferTable& getViewTable() { return _viewTable; }
        /** @brief 프레임마다 한 번 올린 FrameCB 슬롯 표입니다. */
        SharedConstantBufferTable& getFrameTable() { return _frameTable; }
        /**
         * @brief 슬롯을 하나 빌립니다. 드로우마다 하나씩입니다. 슬롯이 없거나 이번 프레임 몫이 다 나갔으면 false 입니다.
         * @details 커서는 원자적이라 병렬 기록에서도 안전합니다. 슬롯 배열은 기록 시작 전에 잡아 두고 병렬 구간에서
         *          크기가 변하지 않습니다. 모자라면 앞 슬롯을 공유하지 않고 false 를 돌려주며 프레임당 한 번 오류를 남깁니다(다음 프레임이 키운다).
         */
        [[nodiscard]] bool acquire( RHIBufferHandle& outBuffer, RHIBufferSRVIndex& outIndex );
        /**
         * @brief 슬롯 수를 `needed` 이상으로 늘립니다. 기록 시작 전에만 부릅니다.
         * @details 버퍼 생성과 bindless 등록은 레지스트리를 바꾸므로 병렬 기록 중에는 할 수 없습니다
         *          (IRHIDevice::setParallelRecording). 배치 수를 아는 프레임 시작 지점에서 미리 키웁니다.
         */
        void ensureCapacity( IRHIDevice* pDevice, uint32 needed );

        /** @brief 0 번 슬롯입니다. 프레임 시드 전용이고, 없으면 false 입니다. */
        bool getSeedSlot( RHIBufferHandle& outBuffer, RHIBufferSRVIndex& outIndex ) const;
        /** @brief 지금 만들어 둔 슬롯 수입니다. */
        uint32 getSlotCount() const { return static_cast<uint32>( _listSlot.size() ); }
        /** @brief 지금까지 한 프레임에서 쓴 슬롯 수의 최댓값입니다. 다음 프레임 용량 산정의 바닥값입니다(단조 증가). */
        uint32 getHighWater() const { return _highWater.load( std::memory_order_relaxed ); }

    private:
        /** @brief 슬롯을 하나 더 만듭니다. 못 만들면 false 입니다. */
        bool appendSlot( IRHIDevice* pDevice );

    private:
        vector<RHIConstantBuffer> _listSlot;
        atomic<uint32>            _cursor;
        atomic<uint32>            _highWater;
        /// @brief 슬롯 고갈 경고를 프레임당 한 번만 남기기 위한 래치입니다.
        atomic<uint8>             _bExhaustedLogged;
        SharedConstantBufferTable _viewTable;
        SharedConstantBufferTable _frameTable;
    };
} // namespace sw
