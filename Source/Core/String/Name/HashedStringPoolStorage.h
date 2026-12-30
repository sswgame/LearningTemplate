/**
 * @file HashedStringPoolStorage.h
 * @brief hashed_string 의 intern 표(언리얼 FNamePool 자리)와 표 키 · 엔트리 형식입니다.
 * @details 이름을 쓰는 곳은 hashed_string.h 만 include 한다. 이 헤더는 표를 직접 세우거나 읽는 곳(hashed_string.cpp · 표 재생성 테스트 · `HashedStringTestAccess`)만 쓴다.
 */
#pragma once
#include "Core/Base/atomic.h"
#include "Core/Concurrency/SeqlockCell.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Container/PagedArray.h"
#include "Core/Container/vector.h"
#include "Core/Memory/MemoryBlock.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    /**
     * @class HashedStringPoolStorage
     * @brief 문자열 intern 풀의 저장소이자 검색 엔진입니다.
     * @details
     * - 엔트리 표(`_entryTable`):
     *   1024개 단위의 Entry 청크 표(`PagedArray`)입니다. 뮤텍스 없이 O(1) 로 문자열 포인터, 길이, 해시를
     *   바로 반환합니다.
     * - 문자열 아레나(`_listArenaBlock`):
     *   짧은 문자열마다 `new[]` 를 따로 부르면 힙 단편화가 생기므로, 64KB 연속 메모리 블록을 미리 할당하고 차례로 채워 넣어
     *   힙 할당 횟수를 99% 이상 줄입니다.
     * - 32개 샤드 뮤텍스(`_arrShard`):
     *   여러 스레드에서 intern 요청이 몰릴 때 락 하나에 경합이 생기지 않도록, 해시 상위 비트로 32개의 독립된
     *   `spin_lock` 과 `unordered_map` 에 나눠 처리합니다.
     */
    class SW_API HashedStringPoolStorage
    {
    public:
        /** @brief 샤드 맵 검색용 키입니다(비소유 포인터). */
        struct StringKey final
        {
            const utf8* _pStr{ nullptr };
            uint32      _hash{ 0 };
            uint32      _stringLength{ 0 };

            /** @brief FNV 해시를 그대로 맵 해시로 씁니다(`DefaultHash` 가 부른다). */
            size_t computeHash() const noexcept { return static_cast<size_t>( _hash ); }

            /** @brief 대소문자를 무시하고 같은지 비교합니다(해시, 길이, 문자열 순서로 빠르게 검사합니다). 비교 엔트리 테이블의 같음입니다. */
            struct EqualIgnoreCase
            {
                bool operator()( const StringKey& lhs, const StringKey& rhs ) const noexcept
                {
                    if ( lhs._hash != rhs._hash || lhs._stringLength != rhs._stringLength )
                        return false;
                    return StringUtil::equals( string_view( lhs._pStr, lhs._stringLength ),
                                               string_view( rhs._pStr, rhs._stringLength ), TextCase::IgnoreCase );
                }
            };

            /** @brief 철자까지 같은지 비교합니다. 표시 엔트리 테이블의 같음이며, 해시는 대소문자를 무시하므로 철자만 다른 것은 같은 버킷에 들어갑니다. */
            struct EqualExact
            {
                bool operator()( const StringKey& lhs, const StringKey& rhs ) const noexcept
                {
                    if ( lhs._hash != rhs._hash || lhs._stringLength != rhs._stringLength )
                        return false;
                    return std::char_traits<utf8>::compare( lhs._pStr, rhs._pStr, lhs._stringLength ) == 0;
                }
            };
        };

        /** @brief 청크 엔트리입니다. 락 없이 읽을 수 있도록 바뀌지 않는 데이터 슬롯입니다. */
        struct Entry
        {
            const utf8* _pStr{ nullptr };      ///< 아레나에 적재된 불변 C 문자열 포인터
            uint32      _stringLength{ 0 };    ///< 문자열 길이(널 제외)
            uint32      _hash{ 0 };            ///< 미리 계산한 FNV 해시 값(대소문자 무시, 철자가 달라도 같다).
            uint32      _comparisonIndex{ 0 }; ///< 이 철자가 속한 이름의 비교 엔트리(처음 intern 된 철자면 자기 자신).
        };

        /** @brief 32개로 나눈 맵 샤드입니다(각자 spin_lock 으로 보호합니다). */
        struct Shard
        {
            using NameIndexMap     = unordered_map<StringKey, uint32, DefaultHash<StringKey>, StringKey::EqualIgnoreCase>;
            using SpellingIndexMap = unordered_map<StringKey, uint32, DefaultHash<StringKey>, StringKey::EqualExact>;

            mutable spin_lock _mutex;              ///< 이 샤드 전용 읽기/쓰기 락
            NameIndexMap      _mapKeyToIndex;      ///< 이름(대소문자 무시)에서 비교 엔트리 인덱스로 가는 맵
            SpellingIndexMap  _mapExactKeyToIndex; ///< 철자에서 표시 엔트리 인덱스로 가는 맵
        };

        PagedArray<Entry, PagedArrayIndexed<hashed_string::kChunkSize, hashed_string::kMaxChunks>> _entryTable;        /**< 1024 단위 엔트리 청크 표(락 없는 O(1) 조회, 청크는 `_globalAppendMutex` 아래서 만든다) */
        mutex                                                                                      _globalAppendMutex; /**< 새 청크를 만들거나 64KB 아레나 블록을 더할 때 쓰는 뮤텍스 */

        vector<MemoryBlock> _listArenaBlock;                /**< 64KB 단위 연속 문자열 아레나 블록 목록(목록이 소유한다) */
        utf8*               _pCurrentArenaBlock{ nullptr }; ///< 지금 문자열을 채우고 있는 활성 아레나 블록(`_listArenaBlock` 의 마지막 블록을 빌려 본다)
        size_t              _arenaOffset{ 0 };              ///< 활성 아레나 블록 안에서 다음에 쓸 위치
        vector<MemoryBlock> _listLargeAllocation;           /**< 64KB 를 넘는 큰 문자열 전용 개별 힙 블록 목록(목록이 소유한다) */

        Shard _arrShard[hashed_string::kShardCount]; /**< 32개 샤드 해시맵 배열 */

        HashedStringPool::DeclaredNameTable _arrDeclaredNameTable[HashedStringPool::kMaxDeclaredNameTableCount];       ///< `HashedStringPool::findDeclaredNameTable`
        atomic<uint32>                      _entryCount{ 0 };                                                          /**< 지금까지 등록된 문자열 수(단조 증가하는 인덱스) */
        atomic<uint32>                      _arrDeclaredNameDomainKey[HashedStringPool::kMaxDeclaredNameTableCount]{}; ///< 자리마다 잡은 종류 키(0 은 빈 자리). 풀을 비워도 남아 다시 세운 풀에서 같은 자리다
        atomic<uint32>                      _numberedNameCount{ 0 };                                                   ///< `HashedStringPool::tryClaimNumberedName`

        /** @brief 코드가 아는 이름을 풀어 둔 칸의 값입니다(`HashedStringPool::cacheNativeName`). 칸 번호는 해시 % 칸 수라 칸이 어느 이름의 것인지는 읽는 쪽이 글자로 대조한다. */
        struct NativeNameSlot
        {
            uint64      _id{ 0 };
            const utf8* _pName{ nullptr };
        };
        using NativeNameCell = SeqlockCell<NativeNameSlot, SeqlockWriters::Multiple>;

        NativeNameCell _arrNativeName[HashedStringPool::kMaxDeclaredNameTableCount][HashedStringPool::kNativeNameSlotCount]; ///< 선언 표 자리마다 칸 배열(`_arrDeclaredNameTable` 와 같은 자리)

        /** @brief intern 테이블 생성자입니다(0번 청크와 미리 정의된 이름을 미리 적재합니다). */
        HashedStringPoolStorage();

        /**
         * @brief 0번 청크를 잡고 미리 정의된 이름을 적재합니다. 빈 테이블에서만 부릅니다.
         * @details 생성자와 `HashedStringPool::initialize` 가 함께 쓴다. 후자가 필요한 이유는 그 인스턴스가 함수 지역 static 이라
         *          두 번째 initialize 에서는 생성자가 돌지 않기 때문이다. `clear()` 가 0번 청크까지 돌려준 뒤라 그대로 두면
         *          빈 테이블을 가리키게 된다.
         */
        void initializeStorage();

        /** @brief 모든 메모리 블록, 청크, 맵을 한꺼번에 해제합니다. 맵과 목록은 저장소(버킷, 밀집 배열, 용량)까지 돌려줍니다. */
        void clear() noexcept SW_NO_THREAD_SAFETY_ANALYSIS; // 샤드 잠금을 모두 잡고 끝에 함께 놓는다. 분석은 배열 원소의 잠금을 따라가지 못한다

        /** @brief 문자열 아레나에서 연속 공간을 받아 문자열을 복사합니다. */
        const utf8* allocateString( const utf8* pStr, uint32 length );

        /** @brief 엔트리를 락 없이 O(1) 로 찾습니다. 없는 인덱스면 nullptr 입니다. */
        const Entry* findEntry( uint32 entryIndex ) const noexcept;

        /** @brief 이름 해시 @p hash 가 드는 샤드입니다. 넣는 쪽과 찾는 쪽이 같은 규칙으로 고른다. */
        Shard& getShard( uint32 hash ) noexcept { return _arrShard[( hash ^ ( hash >> 16 ) ) % hashed_string::kShardCount]; }

    private:
        /** @brief PredefinedNameType.xxx 의 이름들을 intern 합니다. */
        void createPredefinedNameTypes();
    };
} // namespace sw
