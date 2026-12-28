/**
 * @file TextMeasureCache.h
 * @brief 텍스트 측정 결과(키 → 크기)를 상한이 있는 LRU 로 보관하는 캐시입니다. 상한을 넘으면 가장 오래 안 쓴 항목 하나만 버립니다.
 * @details 저장은 Core `LRUCache` 다. 상한에서 전부 비우면 화면의 글 수가 상한 근처일 때 모든 글이 같은 프레임에 다시 측정돼 그 프레임이 튀므로
 *          하나씩 버린다(유니티 TextCore · 언리얼 `FSlateFontMeasure` 의 글 캐시도 상한이 있는 LRU 류).
 *
 *          무효화 사유. 키가 결과를 정하는 모든 입력(글 · 스타일 · 너비 · 지금 면 연쇄 · 리치 구간)을 해시로 담으므로 입력이 바뀌면 키가 바뀌어 낡은 항목은 조회되지 않고
 *          LRU 끝에서 사라집니다. 그래서 문화권 · 폰트 교체 알림에 연결하지 않습니다(`TextLayoutEngine::measure` 의 주석). 직접 비우는 것은 `clear` 뿐입니다.
 *
 *          키는 해시 후 원문 확인입니다. 표 키는 64 비트 해시지만 항목이 글 사본과 문맥 해시를 함께 들고, 조회가 해시로 칸을 찾은 뒤 둘이 같은지 확인한다(`TextMeasureKey`).
 *          해시가 부딪혀도 다른 글의 크기를 돌려주지 않고 실패로 센다(그 칸은 다음 `insert` 가 덮어쓴다). 값 비교의 비용은 넣을 때 글 복사 한 번(넣는 자리는 실패 경로라 방금 글을
 *          통째로 배치했으니 복사는 잡음 수준)과 적중할 때 `memcmp` 한 번(해시가 이미 글을 한 번 훑었다)이다. 메모리는 항목마다 글 길이만큼 늘고 상한 안이라 글이 길어도
 *          수 MB 이내다. 문맥(스타일 · 너비 · 면 연쇄 · 리치 구간)은 사본 대신 64 비트 해시로 확인한다 — 글이 같고 문맥 해시만 부딪혀야 틀리고(2^-64), 사본을 들면
 *          `TextLayoutStyle` 전체와 구간 목록을 복사해야 한다.
 *
 *          스레드: `TextLayoutEngine` 과 같다(게임 스레드 또는 합류까지 독점하는 UI 그리기 태스크).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/LRUCache.h"
#include "Core/Container/string.h"
#include "Core/Diagnostics/CacheStats.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/VectorMath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class TextMeasureKey
     * @brief 측정 캐시의 조회 키입니다. 글과 문맥 해시로만 만들 수 있어, 해시만 들고 조회하는 길이 없습니다.
     * @details 표 키(`getHash`)는 글을 문맥 해시로 시드해 훑은 64 비트 값이고, 칸을 찾은 뒤 글 · 문맥 해시가 같은지 `TextMeasureCache` 가 확인합니다.
     *          글은 보기만 들므로 키보다 글이 오래 살아야 합니다(조회 · 넣기 호출 동안만).
     */
    REFLECT( DevOnly )
    class TextMeasureKey
    {
    public:
        REFLECT_BODY( DevOnly );
        /**
         * @param text       측정하는 글입니다(키가 쓰이는 동안 살아 있어야 합니다).
         * @param contextHash 글 밖에서 결과를 정하는 입력(스타일 · 너비 · 면 연쇄 · 리치 구간)을 섞은 해시입니다.
         */
        TextMeasureKey( string_view text, uint64 contextHash )
            : _hash{ Hasher{}.add( contextHash ).add( text, TextCase::Exact ).finish() }
            , _text{ text }
            , _contextHash{ contextHash }
        {
        }

        uint64      getHash() const { return _hash; }
        string_view getText() const { return _text; }
        uint64      getContextHash() const { return _contextHash; }

    private:
        /// 해시 부딪힘(64 비트라 실제 글로는 만들 수 없다)을 일부러 만드는 테스트가 개발 구성 칸으로 `_hash` 를 덮어쓴다(`ReflectedFieldRead::write`, 배포에는 칸이 없다).
        PROPERTY( Transient )
        uint64      _hash;
        string_view _text;
        uint64      _contextHash;
    };

    /**
     * @class TextMeasureCache
     * @brief 해시 키 → 측정 크기 LRU 표입니다(파일 머리말). 적중 · 실패 · 비우기 · 항목 수를 `CacheStats` 의 칸에 셉니다.
     */
    class TextMeasureCache
    {
    public:
        /** @brief 칸(글 사본 · 크기)을 세는 용도입니다. 넣기가 이 태그 구간에서 돈다 — 같은 글을 처음 잰 쪽(게임 HUD · 에디터 미리보기)의 용도로 잡히지 않는다. */
        static constexpr MemoryTag kMemoryTag = MemoryTag::UI;

        /**
         * @param capacity  담는 항목 수의 상한입니다(0 은 1 로 올립니다 — 0 이면 넣자마자 버린다).
         * @param statsName 계측 칸의 이름입니다. 같은 이름의 캐시 객체가 여럿(UI 시스템마다 하나)이어도 한 칸에 합쳐집니다.
         */
        TextMeasureCache( size_t capacity, string_view statsName )
            : _map{}
            , _capacity{ capacity == 0 ? 1 : capacity }
            , _stats{ CacheStats::getOrCreate( statsName ) }
        {
        }

        ~TextMeasureCache() { _stats.addItemCount( -static_cast<int64>( getCount() ) ); }

        TextMeasureCache( const TextMeasureCache& )            = delete;
        TextMeasureCache& operator=( const TextMeasureCache& ) = delete;

        /**
         * @brief 키의 크기를 찾아 가장 최근에 쓴 것으로 옮깁니다. 없으면 nullptr 입니다.
         * @details 해시가 같아도 글 · 문맥 해시가 다르면(해시 부딪힘) 없는 것으로 칩니다 — 실패로 센다.
         *          돌려준 포인터는 다음 `insert` · `clear` 까지만 유효합니다(넣기 · 버리기가 표를 옮긴다).
         */
        const float2* find( const TextMeasureKey& key ) const
        {
            const Entry* pEntry = _map.touch( key.getHash() );
            if ( pEntry == nullptr || isSameKey( *pEntry, key ) == false )
            {
                _stats.recordMiss();
                return nullptr;
            }
            _stats.recordHit();
            return &pEntry->_size;
        }

        /**
         * @brief 키의 크기를 넣습니다. 상한이 차 있으면 가장 오래 안 쓴 항목 하나를 먼저 버립니다. 같은 해시의 칸이 있으면(같은 키든 부딪힌 다른 키든) 새 키와 값으로 덮어씁니다.
         */
        void insert( const TextMeasureKey& key, const float2& size )
        {
            const ScopedMemoryTag memoryScope{ kMemoryTag };
            const uint64          hash = key.getHash();
            if ( _map.find( hash ) == nullptr )
            {
                // 상한이 차 있으면 하나를 버리고 넣으므로 항목 수는 그대로다.
                if ( _capacity <= _map.size() )
                    _map.erase( _map.begin() );
                else
                    _stats.addItemCount( 1 );
            }
            (void)_map.insertOrAssign( hash, Entry{ string( key.getText() ), key.getContextHash(), size } );
        }

        /** @brief 모두 비우고 메모리를 놓습니다. 비우기 횟수를 하나 셉니다. */
        void clear()
        {
            _stats.addItemCount( -static_cast<int64>( getCount() ) );
            _map = LRUCache<uint64, Entry>{};
            _stats.recordClear();
        }

        /** @brief 든 항목 수입니다. 언제나 `getCapacity` 이하입니다. */
        size_t getCount() const { return _map.size(); }
        size_t getCapacity() const { return _capacity; }

    private:
        /** @brief 칸 하나입니다. 해시로 찾은 뒤 글 · 문맥 해시가 같을 때만 `_size` 가 답입니다. */
        struct Entry
        {
            string _text{};
            uint64 _contextHash{ 0 };
            float2 _size{};
        };

        static bool isSameKey( const Entry& entry, const TextMeasureKey& key ) { return entry._contextHash == key.getContextHash() && string_view{ entry._text } == key.getText(); }

    private:
        mutable LRUCache<uint64, Entry> _map;
        size_t                          _capacity;
        CacheStatsHandle                _stats;
    };
} // namespace sw
