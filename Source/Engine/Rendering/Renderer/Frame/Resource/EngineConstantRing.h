/**
 * @file EngineConstantRing.h
 * @brief 프레임마다 되감는 엔진 상수 버퍼(FrameCB · ViewCB · PassCB) 슬롯 링입니다. 드로우마다 하나씩 나눠 줍니다.
 * @details 상수 버퍼 쓰기는 버퍼의 프레임 칸에 가고 GPU 는 제출 뒤에 읽습니다. 그래서 여러 드로우가
 *          같은 자리를 쓰면 모두 마지막에 쓴 값을 봅니다. 한 패스의 드로우들이 서로를 덮어쓰는 문제이며,
 *          검증하던 GPU 테스트(옛 RenderPassGPUTest.MultiBatchPassKeepsPerBatchConstants)는 3f70e665f3 에서 지워져 지금은 없습니다. 언리얼도 드로우별 느슨한 파라미터는 드로우마다
 *          유니폼 버퍼를 따로 잡습니다. 여기서는 슬롯을 미리 만들어 두고 원자 커서로 나눠 줍니다. 패스가 병렬로
 *          기록되므로 락 없이 분배해야 합니다.
 *
 *          슬롯은 덩어리(상수 버퍼 페이지 하나, `kChunkBytes`)를 `kSlotBytes` 로 자른 구간이고 구간마다 디스크립터가 하나다. 버퍼는 덩어리마다 하나라
 *          칸 수만큼 버퍼를 만들던 때보다 객체가 `kSlotsPerChunk` 배 적다. 언리얼 프레임 단위 유니폼 버퍼 할당 · D3D12 선형 할당기와 같은 자리다.
 *          칸 수 상한은 없고 `allocate` 는 늘 칸을 준다. 직렬 기록에서 모자라면 그 자리에서 덩어리를 붙인다. 병렬 기록 중에는 버퍼 생성 · 디스크립터 등록이 금지라
 *          기록 전에 `reserveForRecording` 이 지금까지 한 프레임 최고 수위의 두 배를 붙여 두고(std::vector 의 배로 늘리기와 같은 여유), 그래도 넘치면 멈춘다.
 *          드로우를 건너뛰는 길은 없다(틀린 그림을 내지 않는다).
 *
 *          받은 슬롯은 받은 쪽이 한 번만 쓴다. 바이트가 바뀌면 새 슬롯을 받는다 — DX11 은 구간 쓰기가 그 자리에 가서(`RHICapabilities::_bConstantPageWritesInPlace`)
 *          같은 슬롯을 다시 쓰면 앞서 기록한 그리기가 뒤 값을 본다.
 *
 *          뷰 · 프레임마다 한 번 올리는 엔진 상수 버퍼(ViewCB · FrameCB)도 이 링의 슬롯을 쓴다. 첫 패스가 슬롯을 잡아 올리고 표(`SharedConstantBufferTable`)에
 *          남기면 그 뷰 · 프레임의 뒤 패스는 표에서 찾아 같은 슬롯을 건다(언리얼 View 유니폼 버퍼 · 유니티 UnityPerCamera 를 뷰마다 한 번 만드는 자리).
 */
#pragma once
#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Container/vector.h"
#include "Core/Log/ScopedDeferredLog.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/Rendering/Graphics/RHI/Resource/ConstantBufferSlotAllocator.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferSlice.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IRHIDevice;

    /**
     * @class SharedConstantBufferTable
     * @brief 뷰 · 프레임마다 한 번 올린 엔진 상수 버퍼의 슬롯 표입니다(배치 해시 → 링 슬롯). 패스는 병렬로 기록되므로 잠근다.
     * @details 배치 해시마다 칸 하나다. 같은 버퍼라도 셰이더마다 배치가 다르면(컴파일러가 버린 칸) 바이트가 달라서다. 보통은 한 칸이다.
     *          뷰 · 프레임이 시작할 때 `reset` 하고(렌더 스레드, 기록 밖), 패스 기록 중에는 `find` · `getOrCreate` 만 부른다.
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
            /// @brief 올린 패스의 값 저장소가 이 버퍼에 든 번호입니다(`EngineConstantValues::getVersion( buffer )`). 번호가 같은 패스는 바이트를 다시 만들지 않고 이 칸을 건다
            uint32 _valuesVersion{ 0 };
        };

        SharedConstantBufferTable()                                              = default;
        SharedConstantBufferTable( const SharedConstantBufferTable& )            = delete;
        SharedConstantBufferTable& operator=( const SharedConstantBufferTable& ) = delete;

        /** @brief 뷰 · 프레임이 바뀌었습니다. 칸을 비우고 세대를 올립니다(패스 문맥이 기억한 칸이 무효가 된다). */
        void reset()
        {
            scoped_lock<mutex> lock{ _mutex };
            _entryCount = 0;
            ++_generation;
        }
        /** @brief 지금 세대입니다. 패스 문맥이 마지막으로 찾은 칸을 다시 써도 되는지 가른다. 기록 중에는 바뀌지 않는다. */
        uint32 getGeneration() const { return _generation; }

        /** @brief 배치 @p layoutHash 의 칸입니다. 이 뷰 · 프레임에 아직 올린 패스가 없으면 없음입니다. */
        [[nodiscard]] optional<Entry> find( uint64 layoutHash ) const
        {
            scoped_lock<mutex> lock{ _mutex };
            for ( uint32 index = 0; index < _entryCount; ++index )
            {
                if ( _arrEntry[index]._layoutHash == layoutHash )
                    return _arrEntry[index];
            }
            return nullopt;
        }

        /**
         * @brief 배치 @p layoutHash 의 칸을 찾고, 없으면 @p make() 로 만들어 남깁니다. @p make 는 잠근 채 불린다(같은 칸을 두 패스가 함께 올리지 않는다).
         * @param make `Entry()` — 링 슬롯을 잡고 바이트를 올린 칸. 슬롯을 못 잡았으면 `_index` 가 무효이고 표에 남기지 않는다.
         */
        template <typename TMake>
        Entry getOrCreate( uint64 layoutHash, TMake&& make )
        {
            const ScopedDeferredLog deferredLog; // @p make 의 GL 쓰기가 드라이버 디버그 콜백으로 로그를 남긴다 — 잠금을 놓은 뒤에 쓴다
            scoped_lock<mutex>      lock{ _mutex };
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
        mutable mutex _mutex;
        Entry         _arrEntry[kMaxEntryCount]{};
        uint32        _entryCount{ 0 };
        uint32        _generation{ 1 }; ///< 0 은 "찾은 적 없음" 이라 1 부터다
    };

    /**
     * @class EngineConstantRing
     * @brief 패스와 드로우 상수 버퍼 슬롯의 소유자입니다. 만들고(initialize, ensureCapacity), 나눠 주고(allocate), 놓습니다(release).
     */
    REFLECT( DevReflect )
    class SW_API EngineConstantRing
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 슬롯 하나입니다. 덩어리 버퍼의 구간(쓰기 · `IRHIPassCommandList::updateConstantBufferSlice`)과 그 구간 디스크립터(바인딩 · 칸 가르기)다. */
        struct Slot
        {
            RHIBufferSlice    _range{};
            RHIBufferSRVIndex _index{ kInvalidDescriptorIndex };
        };

        /// @brief 처음 만들어 두는 슬롯 수입니다. 배치 수에 따라 `ensureCapacity` 가 더 키웁니다.
        static constexpr uint32 kInitialSlotCount = 64;
        /// @brief 슬롯 하나의 바이트 수입니다. 엔진 PassCB 레이아웃(리플렉션 — 하늘 대기 · 안개 행으로 768 을, 2026-11-09 머지들로 1520 을 넘었다)이 이 안에 들어야 합니다.
        ///        넘는 레이아웃은 `ShaderParameterBinder` 가 올리지 않고 오류로 알린다(작은 슬롯 뒤를 쓰지 않는다 — 시나리오 로그가 잡는다).
        static constexpr uint32 kSlotBytes = 2048;
        /// @brief 슬롯 바이트를 CPU 에서 조립할 때의 정렬(float4)입니다.
        static constexpr uint32 kSlotByteAlignment = 16;
        /**
         * @brief 슬롯 하나에 올릴 바이트를 조립하는 스택 배열입니다 — 드로우마다 힙을 잡지 않고, 병렬 패스 기록의 스레드마다 따로다. 채우지 않았으면 `_size` 가 0 입니다.
         */
        struct SlotBytes
        {
            alignas( kSlotByteAlignment ) uint8 _arrByte[kSlotBytes]{};
            uint32 _size{};
        };
        /// @brief 덩어리 하나의 바이트 수입니다. 머티리얼 페이지와 같은 크기라 다섯 백엔드가 이미 받는 버퍼 크기다(DX11 상수 버퍼 · WebGPU 균일 버퍼 묶음 한도 64 KiB).
        static constexpr uint32 kChunkBytes = ConstantBufferSlotAllocator::kPageBytes;
        /// @brief 덩어리 하나에 드는 슬롯 수입니다.
        static constexpr uint32 kSlotsPerChunk = kChunkBytes / kSlotBytes;
        // 구간 오프셋은 256 B 배수여야 한다. 장치가 알리는 최소 UBO 오프셋 정렬(Vulkan minUniformBufferOffsetAlignment · WebGPU minUniformBufferOffsetAlignment)은 명세상 256 이하의 2 의 거듭제곱이라 이 배수면 늘 맞는다.
        // DX11 `VSSetConstantBuffers1` 의 FirstConstant · NumConstants 는 16 상수(256 B) 배수다(https://learn.microsoft.com/en-us/windows/win32/api/d3d11_1/nf-d3d11_1-id3d11devicecontext1-vssetconstantbuffers1).
        static_assert( kSlotBytes % constant::render::kConstantBufferAlignment == 0, "EngineConstantRing slots must start on a 256-byte boundary" );
        static_assert( kChunkBytes % kSlotBytes == 0 && kSlotsPerChunk > 0, "EngineConstantRing chunk must hold whole slots" );

        EngineConstantRing();
        ~EngineConstantRing() = default;

        EngineConstantRing( const EngineConstantRing& )            = delete;
        EngineConstantRing& operator=( const EngineConstantRing& ) = delete;

        /**
         * @brief 초기 슬롯(kInitialSlotCount)을 만듭니다. 이미 있으면 그대로 true 입니다.
         * @details 페이지 구간 쓰기가 프레임 칸 없이 그 자리에 가는 백엔드(`RHICapabilities::_bConstantPageWritesInPlace` — DX11)는 비행 중 프레임 수만큼 덩어리 묶음을 두고
         *          프레임마다 돌려 쓴다. 앞 프레임의 GPU 가 읽는 구간을 다시 쓰지 않기 위해서다.
         */
        [[nodiscard]] bool initialize( IRHIDevice* pDevice );
        /** @brief 슬롯을 디바이스에 돌려주고 비웁니다. 디바이스가 살아 있을 때 부릅니다. */
        void release( IRHIDevice* pDevice );

        /** @brief 프레임 시작: 다음 덩어리 묶음으로 넘어가고 커서를 0 번 슬롯으로 되돌립니다. 뷰 · 프레임 표도 비운다(슬롯이 되감겼다). */
        void beginFrame();
        /** @brief 뷰 하나의 기록을 시작합니다. 뷰 표를 비워 이 뷰의 첫 패스가 제 ViewCB 를 올리게 한다(렌더 스레드, 기록 밖). */
        void beginView() { _viewTable.reset(); }
        /** @brief 뷰마다 한 번 올린 ViewCB 슬롯 표입니다. */
        SharedConstantBufferTable& getViewTable() { return _viewTable; }
        /** @brief 프레임마다 한 번 올린 FrameCB 슬롯 표입니다. */
        SharedConstantBufferTable& getFrameTable() { return _frameTable; }
        /**
         * @brief 슬롯을 하나 빌립니다. 드로우마다 하나씩이고 늘 성공합니다(앞 슬롯을 나눠 주지 않는다).
         * @details 커서는 원자적이라 병렬 기록에서도 안전합니다. 이번 프레임 몫이 다 나갔으면 직렬 기록은 덩어리를 붙여 주고,
         *          병렬 기록(레지스트리 불변 구간 — `IRHIDevice::isParallelRecording`)은 늘릴 수 없어 멈춘다. `reserveForRecording` 이 그 구간 몫을 미리 붙인다.
         */
        [[nodiscard]] Slot allocate();
        /**
         * @brief 기록 앞에서 부릅니다. 지금까지 한 프레임에서 쓴 최고 수위의 두 배까지 덩어리를 붙여 병렬 기록이 늘리지 않게 한다.
         * @details 장면 내용으로 칸 수를 어림하지 않는다. 직렬로 기록한 첫 프레임이 실제 수를 재고(그래프가 컴파일되기 전 첫 프레임은 직렬이다), 이후 프레임은 그 두 배를 쥔다.
         */
        void reserveForRecording() { ensureCapacity( _pDevice, _highWater.load( std::memory_order_relaxed ) * 2u ); }
        /** @brief 앞 프레임이 슬롯 수를 쟀는지입니다. 재기 전의 프레임은 병렬로 기록하지 않는다(예약할 바닥값이 없다 — 직렬 기록이 늘리며 잰다). */
        bool hasMeasuredFrame() const { return _bMeasuredFrame != 0; }

    public:
        /** @brief 한 프레임이 쓰는 덩어리 묶음입니다. 덩어리 버퍼와, 그것을 자른 슬롯(구간 · 디스크립터)이다. */
        struct FrameSlots
        {
            vector<RHIBufferHandle> _listChunk;
            vector<Slot>            _listSlot;
        };

    private:
        /** @brief @p frameSlots 에 덩어리를 하나 더 붙입니다. 버퍼나 디스크립터를 못 만들면 만든 것을 되돌리고 false 입니다. */
        static bool appendChunk( IRHIDevice* pDevice, FrameSlots& frameSlots );
        /** @brief 이번 묶음이 @p ticket 번 슬롯을 갖도록 덩어리를 붙입니다. 병렬 기록 중이거나 덩어리를 못 만들면 멈춥니다(건너뛸 길이 없다). */
        void growForTicket( uint32 ticket );
        /** @brief 디바이스가 이미 사라졌을 때 부릅니다. 핸들만 잊습니다(destroy 를 부르면 해제 후 사용입니다). */
        void clear();
        /**
         * @brief 슬롯 수를 `needed` 이상으로 늘립니다(덩어리 단위). 기록 시작 전에만 부릅니다.
         * @details 버퍼 생성과 bindless 등록은 레지스트리를 바꾸므로 병렬 기록 중에는 할 수 없습니다
         *          (IRHIDevice::setParallelRecording). 묶음이 여럿이면 모두 같은 수로 키운다.
         */
        FUNCTION( TestCallable )
        void ensureCapacity( IRHIDevice* pDevice, uint32 needed );

    private:
        PROPERTY( NoSave )
        array<FrameSlots, constant::render::kMaxFrameCountInFlight> _arrFrameSlots;
        IRHIDevice*                                                 _pDevice;         ///< `initialize` 의 장치. 기록 중 늘리기 · `reserveForRecording` 이 쓴다
        uint32                                                      _frameSlotsCount; ///< 돌려 쓰는 묶음 수(구간 쓰기가 그 자리에 가는 백엔드만 비행 중 프레임 수)
        PROPERTY( NoSave )
        uint32         _currentFrameSlots;  ///< 이번 프레임의 묶음
        uint8          _bMeasuredFrame : 1; ///< 앞 프레임이 슬롯을 받았다(`beginFrame` 이 최고 수위로 정한다)
        atomic<uint32> _cursor;
        PROPERTY( NoSave )
        atomic<uint32>            _highWater; ///< 지금까지 한 프레임에서 쓴 슬롯 수의 최댓값. 다음 프레임 용량 산정의 바닥값이다(단조 증가. 테스트가 개발 구성 칸으로 읽는다)
        SharedConstantBufferTable _viewTable;
        SharedConstantBufferTable _frameTable;
    };
} // namespace sw
