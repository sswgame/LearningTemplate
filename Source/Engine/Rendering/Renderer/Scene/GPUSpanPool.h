/**
 * @file GPUSpanPool.h
 * @brief 여러 메시의 데이터를 GPU 버퍼 하나에 구간으로 나눠 담는 풀의 공통 몸통입니다. 언리얼 GPUScene 의 `FSpanAllocator` 구간 관리와 같은 자리입니다.
 *
 * [무엇을 모으는가]
 * 구간 풀은 프레임마다 같은 일을 한다. 이번 프레임 목록을 키(내용 토큰)로 표시하고, 못 본 항목은 쓸어 구간을 펜스 값과 함께 미뤄 돌려주고(`GPUFrameFence`),
 * 새 항목에 구간을 주고, 자리가 없으면 살아 있는 양의 1.5 배로 다시 꾸린다. 그 집합 비교 · 구간 할당기 · 펜스 지연 반납 · 늘림 규칙을 여기 하나에 둔다.
 * 쓰는 곳은 정점 풀(`GPUMeshVertexPool`), 모프 풀의 모프 구간 · 스킨 원본(`GPUDeformPool`), 정점 애니메이션 풀(`GPUVertexAnimationPool`)이다.
 *
 * [정책 인자]
 * `TPolicy` 가 키 형식(`Key`), 항목마다 풀이 따로 드는 값(`Payload`), 항목 하나가 받는 구간 수(`kSpanCount`)와 할당기 수(`kAllocatorCount`),
 * 구간이 어느 할당기에서 나오는지(`getAllocatorOf`)를 정한다. 올리기 · 버퍼 만들기는 풀마다 버퍼 · 스테이징 길이 달라 `placeAdded` · `repack` 의 함수 인자로 받는다.
 *
 * [프레임 흐름]
 * `beginUpdate` → 목록마다 `mark` → `sweep`(바뀌었는가) → `placeAdded`(다시 시도까지) → 모자라면 `repack`(용량 × 1.5, 못 만들면 자리를 지운다).
 * 쓰는 풀은 이 차례만 부르고, 바뀜 판정 · 다시 시도 · 늘림 · 실패 처리는 여기서 정한다.
 *
 * [세 풀을 한 형식으로 접지 않는 까닭]
 * 정점 풀은 다중 그리기용 정점 · 인덱스 버퍼와 옛 풀 → 새 풀 GPU 복사를, 모프 풀은 구간 풀 둘(모프 · 스킨 원본)에 스킨 인스턴스 표 · 팔레트 · 결과 두 벌 · 변형 프로그램을,
 * 정점 애니메이션 풀은 테이블 버퍼 하나를 가진다. 공개 계약이 서로 달라 접으면 각 풀의 버퍼 · API 가 정책으로 옮겨 갈 뿐이다.
 * 언리얼도 `FSpanAllocator` 하나를 GPUScene · 스킨 캐시 같은 주인이 저마다 쥔다.
 *
 * @note 잠금은 없다. 풀을 소유한 렌더 스레드만 부른다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/Core/RHIFormat.h"
#include "Engine/Rendering/Graphics/Core/SpanAllocator.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"

namespace sw
{
    class IRHICommandList;
    class IRHIDevice;

    /**
     * @class GPUFrameFence
     * @brief "이 자원은 펜스 값 N 이 끝나면 다시 쓴다" 를 형식으로 적는 렌더러 쪽 펜스입니다. `IRHIDevice::enqueueFrameCompletion`(GPU 완료 통지) 위에 섭니다.
     * @details 펜스 값(1 부터)을 내고 GPU 가 끝낸 값을 원자적으로 기억한다. 구간 풀(`GPUSpanPool`)은 돌려받은 구간을 GPU 가 그 구간을 읽던 프레임을 끝낸 뒤에만
     *          다시 내준다. `signal` 이 낸 값을 키로 두고(`SpanAllocator::freeDeferred`), 디바이스가 그 프레임의 GPU 작업을 끝냈다고 알려 준 값(`getCompletedValue`)까지만
     *          돌려받는다(`retireDeferred`). 프레임 수로 짐작하지 않는다(호출이 프레임마다 정확히 한 번이고 앞서가기 상한이 상수와 같아야만 맞는다).
     *          언리얼 RHI 의 지연 삭제(펜스가 지난 뒤 `FRHIResource` 를 놓는 줄)와 D3D12 의 펜스 값 링(`Signal` 값 ≤ `GetCompletedValue` 인 칸만 재사용)과
     *          같은 모양이다(기억에 의존한 비교). 백엔드의 프레임 시리얼을 바깥에 드러내지 않고 계약 함수 하나만 쓴다(다섯 백엔드가 같은 약속을 이미 테스트로 건다).
     *          완료 값은 공유 칸에 둔다. 디바이스 해제 큐에 맡긴 콜백이 풀보다 오래 살 수 있고(종료 · 장치 교체) 풀이 이동해도 콜백이 같은 칸을 가리킨다.
     *          `signal` 은 `enqueueFrameCompletion` 과 같이 렌더 스레드(프레임을 기록하는 스레드)에서만 부른다. 완료 값은 어느 스레드에서 읽어도 된다.
     *          펜스를 쓰는 곳은 구간 풀뿐이라 같은 헤더에 둔다(헤더를 따로 두면 `FrameGraphExecutor.h` 가 끌어오는 헤더가 하나 늘어 린트 `header-include-limits` 에 걸린다).
     * @code
     *     const uint64 fenceValue = _fence.signal( *pDevice ); // 렌더 스레드, 프레임 기록 중
     *     _allocator.retireDeferred( _fence.getCompletedValue() );
     *     _allocator.freeDeferred( offset, count, fenceValue );
     * @endcode
     */
    class SW_API GPUFrameFence
    {
    public:
        GPUFrameFence();
        ~GPUFrameFence() = default;
        // 복사하면 두 펜스가 완료 칸 하나를 나누면서 낸 값은 따로 세어, 한쪽의 완료가 다른 쪽의 값을 끝냈다고 잘못 알린다 — 이동만 둔다(풀이 이동한다).
        GPUFrameFence( const GPUFrameFence& )                = delete;
        GPUFrameFence& operator=( const GPUFrameFence& )     = delete;
        GPUFrameFence( GPUFrameFence&& ) noexcept            = default;
        GPUFrameFence& operator=( GPUFrameFence&& ) noexcept = default;

        /**
         * @brief 새 펜스 값을 내고, 지금 기록 중인(프레임 밖이면 다음에 낼) 프레임의 GPU 작업이 끝나면 완료 값을 그 값으로 올리게 디바이스에 맡깁니다.
         * @return 낸 펜스 값입니다. 이 호출 앞에 GPU 에 낸 작업이 읽던 자원은 이 값이 끝나면 다시 써도 된다.
         */
        [[nodiscard]] uint64 signal( IRHIDevice& device );
        /** @brief GPU 가 끝낸 가장 큰 펜스 값입니다(아직 없으면 0). 뒤로 가지 않습니다. */
        uint64 getCompletedValue() const { return _pCompletedValue->load( std::memory_order_acquire ); }
        /** @brief 마지막으로 낸 펜스 값입니다(아직 없으면 0). */
        uint64 getLastSignalValue() const { return _lastSignalValue; }

    private:
        shared_ptr<atomic<uint64>> _pCompletedValue; ///< 완료 통지(`Completed`)가 올린다(fetch_max) — 콜백은 백엔드가 완료를 확인하는 스레드에서 불린다
        uint64                     _lastSignalValue{ 0 };
    };

    /** @brief 구간 풀(정점 · 모프 · 스킨 · VAT)에서 자리를 받지 못한 항목의 시작 값입니다. 셰이더의 kInvalidIndex 와 같아 그 배치는 변형 · 풀 없이 다룬다. */
    inline constexpr uint32 kInvalidPoolBase = constant::InvalidIndex::kUint32;

    /** @brief 구간 풀이 정점을 워커에 나눠 채우는 단위(정점 수)입니다. 정점 하나를 옮겨 쓰는 데 10 ~ 수십 ns 라 이 크기면 구간 하나가 디스패치(7~34 us)보다 크다. */
    inline constexpr uint32 kPoolFillChunkVertices = 4096u;

    /**
     * @struct GPUPendingCopy
     * @brief 풀이 쌓아 두고 프레임 업로드 단계에서 기록하는 GPU 복사 하나입니다(렌더 프록시 → 풀, 다시 꾸릴 때 옛 풀 → 새 풀). 정점 풀과 스킨 원본 풀이 함께 씁니다.
     * @details 쌓인 순서대로 기록해야 한다. 기록하지 못한 프레임 사이에 두 번 다시 꾸리면 A → B 다음에 B → C 가 쌓인다.
     */
    struct SW_API GPUPendingCopy
    {
        RHIBufferHandle _destination{ 0 }; ///< 쌓을 때의 풀 버퍼(다시 꾸리면 바뀐다)
        uint64          _destinationOffset{ 0 };
        RHIBufferHandle _source{ 0 };
        uint64          _sourceOffset{ 0 };
        uint64          _sizeBytes{ 0 };
        uint32          _base{ kInvalidPoolBase }; ///< 도착 구간의 시작 — 구간을 돌려줄 때 `drop` 이 이 값으로 찾는다

        /** @brief @p inoutListCopy 를 순서대로 @p cmd 에 기록하고 비웁니다. 두 버퍼는 복사 뒤 @p stateAfter 로 돌리고, 원본 · 도착이 같은 잇따른 복사는 전이 한 쌍을 나눠 씁니다. */
        static void record( vector<GPUPendingCopy>& inoutListCopy, IRHICommandList& cmd, RHIBufferState stateAfter );
        /**
         * @brief @p destination 의 @p base 구간을 채우려던 복사를 버립니다. 그 구간을 돌려줄 때 부른다 — 남기면 구간을 새로 받은 내용을 뒤늦게 덮는다.
         * @details 살아 있는 구간은 겹치지 않아 시작 하나가 구간 하나다. 옛 풀을 채우는 복사는 새 풀 복사의 원본이라 도착이 달라 남는다.
         */
        static void drop( vector<GPUPendingCopy>& inoutListCopy, RHIBufferHandle destination, uint32 base );
    };

    /**
     * @class GPUSpanPool
     * @brief 키마다 구간 `TPolicy::kSpanCount` 개를 할당기 `TPolicy::kAllocatorCount` 개에서 내주고, 프레임 집합에 맞춰 들이고 내보냅니다.
     */
    template <class TPolicy>
    class GPUSpanPool
    {
    public:
        using Key     = typename TPolicy::Key;
        using Payload = typename TPolicy::Payload;

        static constexpr uint32 kSpanCount      = TPolicy::kSpanCount;
        static constexpr uint32 kAllocatorCount = TPolicy::kAllocatorCount;
        /** @brief 풀에 든 키 하나의 기록입니다. 첫 구간의 시작이 `kInvalidPoolBase` 면 자리를 받지 못했다(예산 · 상한). */
        struct Entry
        {
            Payload _payload{};
            uint64  _seenUpdate{ 0 };        ///< 이 키를 마지막으로 본 `beginUpdate` 의 번호
            uint32  _markCount{ 0 };         ///< 이번 갱신에서 이 키를 표시한 수(같은 스킨 원본 · 정점 애니메이션 테이블을 나눠 쓰는 메시 수)
            uint32  _arrBase[kSpanCount]{};  ///< 구간 시작. 크기 0 인 구간은 할당하지 않고 0 이다
            uint32  _arrCount[kSpanCount]{}; ///< 구간 크기(그 할당기의 단위)
            bool    isPlaced() const { return _arrBase[0] != kInvalidPoolBase; }
        };

        /**
         * @brief 이번 프레임 갱신을 엽니다. 펜스 값을 내고(이번에 나갈 구간의 반납 키, `sweep` 이 쓴다), GPU 가 끝낸 값까지의 대기 구간을 돌려받습니다.
         * @details 이 호출 앞에 GPU 에 낸 작업이 읽던 구간은 이번 펜스 값이 끝나야 다시 나간다.
         */
        void beginUpdate( IRHIDevice& device )
        {
            ++_updateCount;
            (void)_gpuFence.signal( device ); // 반납 키는 getRetireFenceValue 로 다시 읽는다
            const uint64 completedValue = _gpuFence.getCompletedValue();
            for ( SpanAllocator& allocator : _arrAllocator )
            {
                allocator.retireDeferred( completedValue );
            }
            _listAdded.clear();
            _listRetry.clear();
            _bMarkedChange = SW_FALSE;
            _seenCount     = 0;
        }

        /**
         * @brief 이번 목록의 키 하나를 표시합니다. 처음 보는 키는 구간 크기 @p arrCount 로 항목을 만들어 들어올 목록에 넣습니다(이번 갱신은 바뀐 것으로 친다).
         *        이번 갱신에서 처음 본 기존 항목이 자리를 받지 못한 채면 다시 시도할 목록(`placeAdded` 가 붙인다)에 넣습니다.
         * @return 그 항목입니다. 부르는 쪽이 `_payload` 의 메시 포인터처럼 프레임마다 바뀌는 값을 채운다.
         */
        Entry& mark( const Key& key, const uint32 ( &arrCount )[kSpanCount] )
        {
            const auto it = _mapEntry.find( key );
            if ( it == _mapEntry.end() )
            {
                Entry entry{};
                entry._seenUpdate = _updateCount;
                entry._markCount  = 1;
                for ( uint32 span = 0; span < kSpanCount; ++span )
                {
                    entry._arrBase[span]  = kInvalidPoolBase;
                    entry._arrCount[span] = arrCount[span];
                }
                _listAdded.push_back( key );
                _bMarkedChange = SW_TRUE;
                ++_seenCount;
                return _mapEntry.emplace( key, entry ).first->second;
            }
            Entry& entry = it->second;
            if ( entry._seenUpdate != _updateCount )
            {
                entry._seenUpdate = _updateCount;
                entry._markCount  = 0;
                ++_seenCount;
                if ( entry.isPlaced() == false )
                    _listRetry.push_back( key ); // 예산 때문에 못 들어간 항목
            }
            ++entry._markCount;
            return entry;
        }

        /**
         * @brief 이번 갱신에서 표시하지 않은 항목을 지웁니다. 지우기 전에 @p onRemove( 항목 ) 을 부르고, 받은 구간은 이번 반납 키(`beginUpdate` 의 펜스 값) 뒤에 돌려받게 둡니다.
         * @return 집합이 바뀌었으면(새 키를 표시했거나 지운 것이 있으면) true 입니다. 항목의 메시 포인터는 따라가지 않는다(이미 지워졌을 수 있다).
         */
        template <class TOnRemove>
        [[nodiscard]] bool sweep( TOnRemove&& onRemove )
        {
            const uint64 retireFenceValue = getRetireFenceValue();
            _listRemoved.clear();
            // 이번 갱신에서 본 항목 수가 맵 크기와 같으면 안 본 항목이 없다 — 변하지 않는 씬에서 맵 전체를 매 프레임 훑지 않는다.
            if ( _seenCount != _mapEntry.size() )
            {
                for ( const auto& [key, entry] : _mapEntry )
                {
                    if ( entry._seenUpdate != _updateCount )
                        _listRemoved.push_back( key );
                }
            }
            for ( const Key& key : _listRemoved )
            {
                const auto it    = _mapEntry.find( key );
                Entry&     entry = it->second;
                onRemove( entry );
                freeDeferred( entry, retireFenceValue );
                _mapEntry.erase( it );
            }
            return _listRemoved.empty() == false || _bMarkedChange != SW_FALSE;
        }

        /**
         * @brief 자리를 받지 못한 채 남은 항목을 들어올 목록 뒤에 붙이고, 들어올 목록의 항목에 구간을 주며 하나씩 @p onPlaced( 키, 항목 ) 을 부릅니다.
         * @details 집합이 바뀐 프레임에만 부른다. 매 프레임 다시 시도하면 넘친 씬이 매 프레임 다시 꾸린다.
         * @return 자리가 없는 항목이 있으면 false 입니다. 그때 이번에 받은 자리는 모두 지우고(할당기에는 남는다) 부르는 쪽이 `repack` 한다.
         */
        template <class TOnPlaced>
        [[nodiscard]] bool placeAdded( TOnPlaced&& onPlaced )
        {
            _listAdded.insert( _listAdded.end(), _listRetry.begin(), _listRetry.end() );
            _listRetry.clear();
            for ( const Key& key : _listAdded )
            {
                Entry& entry = _mapEntry.find( key )->second;
                if ( allocate( entry ) == false )
                {
                    for ( const Key& addedKey : _listAdded )
                    {
                        invalidate( _mapEntry.find( addedKey )->second );
                    }
                    return false;
                }
                onPlaced( key, entry );
            }
            return true;
        }

        /**
         * @brief 새 버퍼로 다시 꾸립니다. 할당기마다 용량 = 살아 있는 양 × 1.5 를 @p arrMinimum 이상 · @p arrMaximum 이하로 자른 값이다(상한이 앞선다 — 다음 몇 번의 들어옴이 구간 갱신으로 끝나게).
         * @details @p create( 용량 배열 ) 이 새 버퍼를 만든다. 못 만들면 false 를 돌려주고(오류는 그쪽이 남긴다) 항목은 남긴 채 자리를 모두 지운다 — 집합이 바뀐 프레임에 다시 시도한다.
         *          만들었으면 할당기를 그 용량으로 다시 만들고(대기 중인 반납도 버린다 — 새 버퍼는 아무 프레임도 읽지 않는다) 모든 항목에 앞에서부터 구간을 다시 주며
         *          항목마다 @p onEntry( 키, 항목, 자리를 받았는가 ) 를 부른다. 순서는 맵의 밀집 순서다(구간 위치는 그림에 드러나지 않는다).
         * @return 상한 때문에 자리를 받지 못한 항목 수입니다(버퍼를 못 만들었으면 0). 부르는 쪽이 0 이 아니면 한 줄 남긴다.
         */
        template <class TCreate, class TOnEntry>
        uint32 repack( const uint32 ( &arrMinimum )[kAllocatorCount], const uint32 ( &arrMaximum )[kAllocatorCount], TCreate&& create, TOnEntry&& onEntry )
        {
            uint32 arrCapacity[kAllocatorCount]{};
            sumCounts( arrCapacity );
            for ( uint32 index = 0; index < kAllocatorCount; ++index )
            {
                const uint32 grown = arrCapacity[index] + arrCapacity[index] / 2u;
                const uint32 lower = grown < arrMinimum[index] ? arrMinimum[index] : grown;
                arrCapacity[index] = lower > arrMaximum[index] ? arrMaximum[index] : lower;
            }
            if ( create( arrCapacity ) == false )
            {
                clearPlacements();
                return 0;
            }
            for ( uint32 index = 0; index < kAllocatorCount; ++index )
            {
                _arrAllocator[index].reset( arrCapacity[index] );
            }
            uint32 unplacedCount = 0;
            for ( auto& [key, entry] : _mapEntry )
            {
                const bool bPlaced = allocate( entry );
                unplacedCount += bPlaced ? 0u : 1u;
                onEntry( key, entry, bPlaced );
            }
            return unplacedCount;
        }

        /** @brief 이번 갱신에서 받은 자리를 곧바로 돌려줍니다(아무 프레임도 읽지 않았다 — 갱신이 `Busy` 였다). */
        void freeNow( Entry& inoutEntry )
        {
            if ( inoutEntry.isPlaced() == false )
                return;
            for ( uint32 span = 0; span < kSpanCount; ++span )
            {
                if ( inoutEntry._arrCount[span] > 0 )
                    _arrAllocator[TPolicy::getAllocatorOf( span )].free( inoutEntry._arrBase[span], inoutEntry._arrCount[span] );
            }
            invalidate( inoutEntry );
        }

        /** @brief 항목은 남기고 모든 자리를 지웁니다(할당기 용량 0). 버퍼를 못 만들었을 때 — 집합이 바뀐 프레임에 다시 시도한다. */
        void clearPlacements()
        {
            for ( SpanAllocator& allocator : _arrAllocator )
            {
                allocator.reset( 0 );
            }
            for ( auto& [key, entry] : _mapEntry )
            {
                invalidate( entry );
            }
        }

        /** @brief 항목 · 할당기를 비웁니다(대기 중인 반납도 버린다). 버퍼를 놓을 때 부른다. */
        void clear()
        {
            _mapEntry.clear();
            _seenCount = 0;
            for ( SpanAllocator& allocator : _arrAllocator )
            {
                allocator.reset( 0 );
            }
        }

        const Entry* find( const Key& key ) const
        {
            const auto it = _mapEntry.find( key );
            return it != _mapEntry.end() ? &it->second : nullptr;
        }
        Entry&                           get( const Key& key ) { return _mapEntry.find( key )->second; }
        unordered_map<Key, Entry>&       getEntries() { return _mapEntry; }
        const unordered_map<Key, Entry>& getEntries() const { return _mapEntry; }
        bool                             isEmpty() const { return _mapEntry.empty(); }
        /** @brief 이번 갱신에 구간이 필요한 키(새로 들어옴, `placeAdded` 뒤에는 다시 시도도)입니다. */
        const vector<Key>&   getAddedKeys() const { return _listAdded; }
        const SpanAllocator& getAllocator( uint32 index ) const { return _arrAllocator[index]; }

    private:
        /** @brief 항목마다의 구간 크기를 할당기별로 더합니다(자리를 받지 못한 항목도 센다 — 다시 꾸릴 용량의 근거). */
        void sumCounts( uint32 ( &outArrCount )[kAllocatorCount] ) const
        {
            for ( uint32& count : outArrCount )
            {
                count = 0;
            }
            for ( const auto& [key, entry] : _mapEntry )
            {
                for ( uint32 span = 0; span < kSpanCount; ++span )
                {
                    outArrCount[TPolicy::getAllocatorOf( span )] += entry._arrCount[span];
                }
            }
        }

        [[nodiscard]] bool allocate( Entry& inoutEntry )
        {
            for ( uint32 span = 0; span < kSpanCount; ++span )
            {
                const uint32 count = inoutEntry._arrCount[span];
                const uint32 base  = count == 0 ? 0u : _arrAllocator[TPolicy::getAllocatorOf( span )].allocate( count );
                if ( base == SpanAllocator::kInvalidOffset )
                {
                    // 앞 구간은 이 할당기가 아직 아무에게도 알리지 않은 자리라 곧바로 돌려준다.
                    for ( uint32 given = 0; given < span; ++given )
                    {
                        if ( inoutEntry._arrCount[given] > 0 )
                            _arrAllocator[TPolicy::getAllocatorOf( given )].free( inoutEntry._arrBase[given], inoutEntry._arrCount[given] );
                    }
                    invalidate( inoutEntry );
                    return false;
                }
                inoutEntry._arrBase[span] = base;
            }
            return true;
        }

        void freeDeferred( Entry& inoutEntry, uint64 retireFenceValue )
        {
            if ( inoutEntry.isPlaced() == false )
                return;
            for ( uint32 span = 0; span < kSpanCount; ++span )
            {
                if ( inoutEntry._arrCount[span] > 0 )
                    _arrAllocator[TPolicy::getAllocatorOf( span )].freeDeferred( inoutEntry._arrBase[span], inoutEntry._arrCount[span], retireFenceValue );
            }
            invalidate( inoutEntry );
        }

        static void invalidate( Entry& inoutEntry )
        {
            for ( uint32& base : inoutEntry._arrBase )
            {
                base = kInvalidPoolBase;
            }
        }

        /** @brief 마지막 `beginUpdate` 가 낸 반납 키입니다. */
        uint64 getRetireFenceValue() const { return _gpuFence.getLastSignalValue(); }

    private:
        /// @brief 키 → 기록입니다. 키는 내용 토큰이라 지운 메시의 주소가 새 메시의 키로 다시 쓰이지 않는다(언리얼 `FObjectKey`, Godot `RID` 의 세대와 같은 자리).
        unordered_map<Key, Entry> _mapEntry;
        SpanAllocator             _arrAllocator[kAllocatorCount];
        /// @brief 이번 갱신에 구간이 필요한 키 · 예산 때문에 못 들어간 채 남은 키 · 나간 키입니다. 프레임마다 할당하지 않는다.
        vector<Key>   _listAdded;
        vector<Key>   _listRetry;
        vector<Key>   _listRemoved;
        GPUFrameFence _gpuFence;                  ///< 돌려받은 구간의 대기 키(펜스 값)를 내고 GPU 가 끝낸 값을 안다
        uint64        _updateCount{ 0 };          ///< `beginUpdate` 를 부른 수 — 이번 목록에서 본 항목의 표시(`Entry::_seenUpdate`)다
        size_t        _seenCount{ 0 };            ///< 이번 갱신에서 표시한 항목 수(`mark` 가 센다, `beginUpdate` 가 0 으로)
        uint8         _bMarkedChange{ SW_FALSE }; ///< 이번 갱신에서 새 키를 표시했다(`sweep` 의 바뀜 판정)
    };
} // namespace sw
