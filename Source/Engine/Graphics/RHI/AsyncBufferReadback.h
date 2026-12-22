/**
 * @file AsyncBufferReadback.h
 * @brief GPU 버퍼의 앞쪽을 기다리지 않고 몇 프레임 늦게 CPU 로 되읽는 고리입니다.
 * @details RHI 의 비동기 되읽기 세 조각(`IRHIDevice::createBuffer(Readback)` · `IRHICommandList::copyBufferToReadback` · `IRHIDevice::notifyFrameCompletion`)을 묶는다.
 *          흐름: 렌더 스레드가 프레임을 기록하며 `request` 로 복사를 넣는다 → 그 프레임의 GPU 작업이 끝나면(완료 통지 `Completed`) 읽기 버퍼를 비워 가장 최근 값으로 쥔다
 *          → 소비자가 `takeLatest` 로 가져간다. 소비자는 어느 스레드여도 된다.
 *          읽기 버퍼를 `kSlotCount` 개 돌려 쓰고, 모두 GPU 가 쓰는 중이면 `request` 가 false 를 돌려 그 프레임은 건너뛴다(기다리지 않는다).
 *          `shutdown` 뒤에 늦게 오는 통지는 아무것도 읽지 않고 슬롯만 비운다. `Abandoned` 통지를 받은 칸은 뒤 요청이 `Completed` 될 때까지 쓰지 않는다.
 *          칸이 모두 격리되면 `request` 가 복사 없는 완료 통지를 하나 걸어, 그 프레임이 끝나면 칸을 푼다.
 *          요청 때의 값(뷰-투영 · 배치 목록)을 사본과 함께 받아야 하면 `AsyncBufferReadbackWithMeta` 를 쓴다(메타 칸을 손으로 두지 않는다).
 * @note 이 타입은 RHI ABI 가 아니라 그 위의 편의 계층입니다. 백엔드 모듈이 아니라 엔진이 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Graphics/RHI/RHIHandle.h"
#include "Engine/GraphicsCore/RHIFormat.h"

namespace sw
{
    class IRHICommandList;
    class IRHIDevice;

    /**
     * @class AsyncBufferReadback
     * @brief 같은 크기의 버퍼를 프레임마다 되읽는 고리 하나입니다. 파일 머리말 참고.
     */
    class SW_API AsyncBufferReadback
    {
    public:
        /** @brief 동시에 GPU 가 쓰는 읽기 버퍼의 수입니다. 프레임 지연(2 ~ 3 프레임)을 덮는다. */
        static constexpr uint32 kSlotCount = 4;

        AsyncBufferReadback();
        ~AsyncBufferReadback();
        AsyncBufferReadback( const AsyncBufferReadback& )            = delete;
        AsyncBufferReadback& operator=( const AsyncBufferReadback& ) = delete;

        /**
         * @brief 읽기 버퍼를 만듭니다(@p elementSize x @p elementCount 바이트 — 원본이 구조화 버퍼면 같은 원소 크기). 이미 초기화돼 있으면 먼저 `shutdown` 한다.
         * @return 읽기 버퍼를 하나라도 만들지 못하면 false 이며 초기화되지 않은 채로 남습니다(이유는 로그).
         */
        [[nodiscard]] bool initialize( IRHIDevice* pDevice, uint32 elementSize, uint32 elementCount );
        /** @brief 읽기 버퍼를 지우고 대기 중인 콜백이 더는 읽지 않게 합니다. 여러 번 불러도 안전합니다. 렌더 스레드에서 부릅니다. */
        void shutdown();
        bool isInitialized() const { return _pState != nullptr; }
        /** @brief 만들 때 받은 크기입니다. 원본 크기가 바뀌었는지 비교해 다시 만드는 데 씁니다. */
        uint32 getElementSize() const { return _elementSize; }
        uint32 getElementCount() const { return _elementCount; }

        /**
         * @brief @p source 의 전체를 읽기 버퍼에 복사하는 명령을 @p commands 에 넣고, 끝나면 내용을 가져오도록 완료 통지에 등록합니다. 렌더 스레드에서 부릅니다.
         * @param stateAfter 복사를 마친 뒤 @p source 를 되돌려 놓을 상태(복사 전 상태)입니다.
         * @param tag        이 요청을 가리키는 값입니다. `takeLatest` 가 그대로 돌려줍니다(요청 때의 메타데이터를 찾는 열쇠). 증가하는 값이어야 합니다.
         * @return 비어 있는 읽기 버퍼가 없거나 초기화되지 않았으면 false 이며 아무것도 기록하지 않습니다.
         */
        [[nodiscard]] bool request( IRHICommandList& commands, RHIBufferHandle source, RHIBufferState stateAfter, uint64 tag );

        /**
         * @brief 마지막으로 가져간 뒤 새로 도착한 가장 최근 내용을 @p outBytes 에 줍니다. 새 것이 없으면 false 입니다. 어느 스레드에서 불러도 됩니다.
         * @details 복사 없이 @p outBytes 와 맞바꾼다(성공하면 @p outBytes 의 옛 내용은 고리가 가져가고, false 면 그대로). 프레임마다 부르는 쪽은 같은 그릇을 계속 넘긴다.
         * @param outTag 그 내용을 요청한 `request` 의 tag 입니다.
         */
        [[nodiscard]] bool takeLatest( vector<uint8>& outBytes, uint64& outTag );

    private:
        struct State;
        shared_ptr<State> _pState;
        uint32            _elementSize{ 0 };
        uint32            _elementCount{ 0 };
    };

    /**
     * @class AsyncBufferReadbackWithMeta
     * @brief `AsyncBufferReadback` 에 요청마다의 메타(@p TMeta, 요청 때의 뷰-투영 · 배치 목록 같은 값)를 붙인 고리입니다. 요청 번호(tag)는 이 형식이 매긴다.
     * @details 메타는 요청 번호 % `kMetaCount` 칸에 두고 칸을 채운 요청 번호를 함께 적는다. 가져올 때 번호가 다르면 뒤 요청이 그 칸을 덮은 것이라 버린다
     *          (못 기다린 비우기가 이어져 가장 최근 값이 오래 남으면 생긴다). 칸 수가 읽기 버퍼 수보다 많아 날아가는 중인 요청끼리는 칸을 나누지 않는다.
     *          요청과 가져오기는 한 스레드(렌더 스레드)에서 부른다. 메타 칸은 잠그지 않는다.
     */
    template <typename TMeta>
    class AsyncBufferReadbackWithMeta
    {
    public:
        static constexpr uint32 kMetaCount = AsyncBufferReadback::kSlotCount * 2;
        static_assert( kMetaCount > AsyncBufferReadback::kSlotCount, "날아가는 요청보다 메타 칸이 많아야 앞 요청의 메타를 덮지 않는다" );

        /** @brief `AsyncBufferReadback::initialize` 와 같다. 요청 번호는 이어 간다(앞 고리의 늦은 값은 새 고리로 오지 않는다). */
        [[nodiscard]] bool initialize( IRHIDevice* pDevice, uint32 elementSize, uint32 elementCount ) { return _readback.initialize( pDevice, elementSize, elementCount ); }
        void               shutdown() { _readback.shutdown(); }
        bool               isInitialized() const { return _readback.isInitialized(); }
        uint32             getElementCount() const { return _readback.getElementCount(); }

        /** @brief `AsyncBufferReadback::request` 로 복사를 넣고, 성공하면 @p meta 를 이 요청의 칸에 둡니다. 읽기 버퍼가 모두 쓰이는 중이면 false 이고 메타 칸과 요청 번호는 그대로다. */
        [[nodiscard]] bool request( IRHICommandList& commands, RHIBufferHandle source, RHIBufferState stateAfter, TMeta meta )
        {
            const uint64 next = _serial + 1;
            if ( _readback.request( commands, source, stateAfter, next ) == false )
                return false;
            const uint32 index    = static_cast<uint32>( next % kMetaCount );
            _arrMeta[index]       = std::move( meta );
            _arrMetaSerial[index] = next;
            _serial               = next;
            return true;
        }

        /**
         * @brief 새로 도착한 가장 최근 내용과 그 요청의 메타를 줍니다. 새 것이 없거나 그 요청의 메타 칸을 뒤 요청이 덮었으면 nullptr 입니다.
         * @param outSerial 그 내용을 요청한 번호입니다.
         * @return 다음 `request` 전까지 유효한 메타입니다.
         */
        [[nodiscard]] const TMeta* takeLatest( vector<uint8>& outBytes, uint64& outSerial )
        {
            uint64 serial = 0;
            if ( _readback.takeLatest( outBytes, serial ) == false )
                return nullptr;
            const uint32 index = static_cast<uint32>( serial % kMetaCount );
            if ( _arrMetaSerial[index] != serial )
                return nullptr;
            outSerial = serial;
            return &_arrMeta[index];
        }

        /** @brief 지금까지 한 요청의 내용은 도착해도 받지 않습니다(그 뒤의 값을 이미 다른 길로 냈을 때). */
        void discardPending()
        {
            for ( uint64& rSerial : _arrMetaSerial )
            {
                rSerial = 0;
            }
        }

    private:
        AsyncBufferReadback _readback{};
        TMeta               _arrMeta[kMetaCount]{};
        uint64              _arrMetaSerial[kMetaCount]{}; ///< 칸을 채운 요청 번호(번호는 1 부터라 0 은 빈 칸)
        uint64              _serial{ 0 };                 ///< 마지막으로 성공한 요청 번호
    };
} // namespace sw
