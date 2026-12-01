/**
 * @file GPUSpanPool.h
 * @brief 여러 메시의 데이터를 GPU 버퍼 하나에 구간으로 나눠 담는 풀의 공통 몸통입니다. 언리얼 GPUScene 의 `FSpanAllocator` 구간 관리와 같은 자리입니다.
 *
 * [무엇을 모으는가]
 * 구간 풀은 프레임마다 같은 일을 한다. 이번 프레임 목록을 키(내용 토큰)로 표시하고, 못 본 항목은 쓸어 구간을 펜스 값과 함께 미뤄 돌려주고(`RHIFence`),
 * 새 항목에 구간을 주고, 자리가 없으면 살아 있는 양의 1.5 배로 다시 꾸린다. 그 집합 비교 · 구간 할당기 · 펜스 지연 반납 · 늘림 규칙을 여기 하나에 둔다.
 * 쓰는 곳은 정점 풀(`GPUMeshVertexPool`), 모프 풀의 모프 구간 · 스킨 원본(`GPUMeshMorphPool`), 정점 애니메이션 풀(`GPUVertexAnimationPool`)이다.
 *
 * [정책 인자]
 * `TPolicy` 가 키 형식(`Key`), 항목마다 풀이 따로 드는 값(`Payload`), 항목 하나가 받는 구간 수(`kSpanCount`)와 할당기 수(`kAllocatorCount`),
 * 구간이 어느 할당기에서 나오는지(`getAllocatorOf`)를 정한다. 올리기는 풀마다 버퍼 · 스테이징 길이 달라 `placeAdded` · `repack` 의 함수 인자로 받는다.
 *
 * @note 잠금은 없다. 풀을 소유한 렌더 스레드만 부른다.
 */
#pragma once
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Graphics/RHI/SpanAllocator.h"

namespace sw
{
    class IRHIDevice;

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
        /** @brief 구간을 받지 못한 항목의 시작 값입니다. */
        static constexpr uint32 kInvalidBase = constant::invalid_index::kUint32;

        /** @brief 풀에 든 키 하나의 기록입니다. 첫 구간의 시작이 `kInvalidBase` 면 자리를 받지 못했다(예산 · 상한). */
        struct Entry
        {
            Payload _payload{};
            uint64  _seenUpdate{ 0 };        ///< 이 키를 마지막으로 본 `beginUpdate` 의 번호
            uint32  _markCount{ 0 };         ///< 이번 갱신에서 이 키를 표시한 수(같은 스킨 원본 · 정점 애니메이션 테이블을 나눠 쓰는 메시 수)
            uint32  _arrBase[kSpanCount]{};  ///< 구간 시작. 크기 0 인 구간은 할당하지 않고 0 이다
            uint32  _arrCount[kSpanCount]{}; ///< 구간 크기(그 할당기의 단위)
            bool    isPlaced() const { return _arrBase[0] != kInvalidBase; }
        };

        /**
         * @brief 이번 프레임 갱신을 엽니다. 펜스 값을 내고(이번에 나간 구간의 대기 키), GPU 가 끝낸 값까지의 대기 구간을 돌려받습니다.
         * @return 이번 갱신의 반납 키입니다. 이 호출 앞에 GPU 에 낸 작업이 읽던 구간은 이 값이 끝나면 다시 나간다.
         */
        uint64 beginUpdate( IRHIDevice& device )
        {
            ++_updateCount;
            const uint64 retireFenceValue = _gpuFence.signal( device );
            const uint64 completedValue   = _gpuFence.getCompletedValue();
            for ( SpanAllocator& allocator : _arrAllocator )
            {
                allocator.retireDeferred( completedValue );
            }
            _listAdded.clear();
            _listRetry.clear();
            return retireFenceValue;
        }

        /**
         * @brief 이번 목록의 키 하나를 표시합니다. 처음 보는 키는 구간 크기 @p arrCount 로 항목을 만들어 들어올 목록에 넣고 @p inoutChanged 를 세웁니다.
         *        이번 갱신에서 처음 본 기존 항목이 자리를 받지 못한 채면 다시 시도할 목록(`queueRetries`)에 넣습니다.
         * @return 그 항목입니다. 부르는 쪽이 `_payload` 의 메시 포인터처럼 프레임마다 바뀌는 값을 채운다.
         */
        Entry& mark( const Key& key, const uint32 ( &arrCount )[kSpanCount], bool& inoutChanged )
        {
            const auto it = _mapEntry.find( key );
            if ( it == _mapEntry.end() )
            {
                Entry entry{};
                entry._seenUpdate = _updateCount;
                entry._markCount  = 1;
                for ( uint32 span = 0; span < kSpanCount; ++span )
                {
                    entry._arrBase[span]  = kInvalidBase;
                    entry._arrCount[span] = arrCount[span];
                }
                _listAdded.push_back( key );
                inoutChanged = true;
                return _mapEntry.emplace( key, entry ).first->second;
            }
            Entry& entry = it->second;
            if ( entry._seenUpdate != _updateCount )
            {
                entry._seenUpdate = _updateCount;
                entry._markCount  = 0;
                if ( entry.isPlaced() == false )
                    _listRetry.push_back( key ); // 예산 때문에 못 들어간 항목
            }
            ++entry._markCount;
            return entry;
        }

        /**
         * @brief 이번 갱신에서 표시하지 않은 항목을 지웁니다. 지우기 전에 @p onRemove( 항목 ) 을 부르고, 받은 구간은 @p retireFenceValue 뒤에 돌려받게 둡니다.
         * @return 지운 것이 있으면 true 입니다. 항목의 메시 포인터는 따라가지 않는다(이미 지워졌을 수 있다).
         */
        template <class TOnRemove>
        bool sweep( uint64 retireFenceValue, TOnRemove&& onRemove )
        {
            _listRemoved.clear();
            for ( const auto& [key, entry] : _mapEntry )
            {
                if ( entry._seenUpdate != _updateCount )
                    _listRemoved.push_back( key );
            }
            for ( const Key& key : _listRemoved )
            {
                Entry& entry = _mapEntry.find( key )->second;
                onRemove( entry );
                freeDeferred( entry, retireFenceValue );
                _mapEntry.erase( key );
            }
            return _listRemoved.empty() == false;
        }

        /** @brief 자리를 받지 못한 채 남은 항목을 들어올 목록 뒤에 붙입니다. 집합이 바뀐 프레임에만 부른다(매 프레임 다시 시도하면 넘친 씬이 매 프레임 다시 꾸린다). */
        void queueRetries() { _listAdded.insert( _listAdded.end(), _listRetry.begin(), _listRetry.end() ); }

        /**
         * @brief 들어올 목록의 항목에 구간을 주고 하나씩 @p onPlaced( 키, 항목 ) 을 부릅니다.
         * @return 자리가 없는 항목이 있으면 false 입니다. 그때 이번에 받은 자리는 모두 지우고(할당기에는 남는다) 부르는 쪽이 `repack` 한다.
         */
        template <class TOnPlaced>
        [[nodiscard]] bool placeAdded( TOnPlaced&& onPlaced )
        {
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
         * @brief 할당기를 @p arrCapacity 로 다시 만들고(대기 중인 반납도 버린다 — 새 버퍼는 아무 프레임도 읽지 않는다) 모든 항목에 앞에서부터 구간을 다시 줍니다.
         * @details 항목마다 @p onEntry( 키, 항목, 자리를 받았는가 ) 를 부른다. 순서는 맵의 밀집 순서다(구간 위치는 그림에 드러나지 않는다).
         */
        template <class TOnEntry>
        void repack( const uint32 ( &arrCapacity )[kAllocatorCount], TOnEntry&& onEntry )
        {
            for ( uint32 index = 0; index < kAllocatorCount; ++index )
            {
                _arrAllocator[index].reset( arrCapacity[index] );
            }
            for ( auto& [key, entry] : _mapEntry )
            {
                const bool bPlaced = allocate( entry );
                onEntry( key, entry, bPlaced );
            }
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

        /** @brief 다시 꾸릴 용량입니다. 살아 있는 양 × 1.5(다음 몇 번의 들어옴이 구간 갱신으로 끝나게)를 @p minimum 이상 · @p maximum 이하로 자릅니다. 상한이 앞선다. */
        static uint32 growCapacity( uint32 live, uint32 minimum, uint32 maximum )
        {
            const uint32 grown = live + live / 2u;
            const uint32 lower = grown < minimum ? minimum : grown;
            return lower > maximum ? maximum : lower;
        }

        /** @brief 항목은 남기고 모든 자리를 지웁니다(할당기 용량 0). 버퍼를 못 만들었을 때 — 집합이 바뀐 프레임에 다시 시도한다. */
        void dropPlacements()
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
        /** @brief 이번 갱신에 구간이 필요한 키(새로 들어옴, `queueRetries` 뒤에는 다시 시도도)입니다. */
        const vector<Key>&   getAddedKeys() const { return _listAdded; }
        const SpanAllocator& getAllocator( uint32 index ) const { return _arrAllocator[index]; }
        /** @brief 마지막 `beginUpdate` 가 낸 반납 키입니다. */
        uint64 getRetireFenceValue() const { return _gpuFence.getLastSignalValue(); }

    private:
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
                base = kInvalidBase;
            }
        }

    private:
        /// @brief 키 → 기록입니다. 키는 내용 토큰이라 지운 메시의 주소가 새 메시의 키로 다시 쓰이지 않는다(언리얼 `FObjectKey`, Godot `RID` 의 세대와 같은 자리).
        unordered_map<Key, Entry> _mapEntry;
        SpanAllocator             _arrAllocator[kAllocatorCount];
        /// @brief 이번 갱신에 구간이 필요한 키 · 예산 때문에 못 들어간 채 남은 키 · 나간 키입니다. 프레임마다 할당하지 않는다.
        vector<Key> _listAdded;
        vector<Key> _listRetry;
        vector<Key> _listRemoved;
        RHIFence    _gpuFence;         ///< 돌려받은 구간의 대기 키(펜스 값)를 내고 GPU 가 끝낸 값을 안다
        uint64      _updateCount{ 0 }; ///< `beginUpdate` 를 부른 수 — 이번 목록에서 본 항목의 표시(`Entry::_seenUpdate`)다
    };
} // namespace sw
