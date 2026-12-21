#include "pch.h"

#include "Core/String/Name/hashed_string.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/FatalFormat.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Memory/MemoryBlock.h"
#include "Core/String/Name/HashedStringPoolStorage.h"

namespace sw
{
    HashedStringPoolStorage* HashedStringPool::s_pInstance = nullptr;

    HashedStringPoolStorage& HashedStringPool::getPoolStorage() noexcept
    {
        // 이름 풀은 이름 풀 서브시스템이 세운다(`initialize` → `shutdown` 이 표를 비운다) — 그 앞에 만든 이름은 풀이 없다. 정적 초기화 중의 이름
        // (클래스 · 이름공간 범위 hashed_string 상수)이 그 모양이다: 모듈을 나중에 올리는 개발 빌드에서는 숨고, 한 실행 파일로 정적 링크한 배포본(Client)
        // 에서만 main 전에 널을 짚어 메시지 없이 죽었다. 모든 구성에서 까닭을 말하고 멈춘다 — 상수는 주인 객체의 멤버나 `constexpr` 글로 둔다.
        if ( s_pInstance == nullptr )
            reportFatalError( "hashed_string was built before the name pool started (a class- or namespace-scope hashed_string constant runs at static init) - keep the text as constexpr and build the name in the owner" );
        return *s_pInstance;
    }

    // ------------------------------------------------------------------------------
    // HashedStringPoolStorage
    // ------------------------------------------------------------------------------
    HashedStringPoolStorage::HashedStringPoolStorage()
    {
        initializeStorage();
    }

    void HashedStringPoolStorage::initializeStorage()
    {
        const ScopedMemoryTag poolMemoryTag{ HashedStringPool::kPoolMemoryTag };

        // 0번 청크를 미리 할당해 미리 정의된 이름을 적재한다.
        _entryTable.getOrCreate( 0 );

        createPredefinedNameTypes();

        // 두 이름이 대소문자만 다르면 둘째는 첫째의 표시 엔트리가 되어(같음은 대소문자를 무시한다) 비교 인덱스가 열거값과
        // 어긋난다. 번호가 줄 순서와 맞는지는 static_assert 가 확인하지만, 합쳐진 것은 여기서만 보인다.
        SW_ASSERT( _entryCount.load( std::memory_order_relaxed ) == static_cast<uint32>( PredefinedNameType::Count ) );
    }

    void HashedStringPoolStorage::clear() noexcept
    {
        for ( uint32 shardIndex = 0; shardIndex < hashed_string::kNumShards; ++shardIndex )
        {
            _arrShard[shardIndex]._mutex.lock();
            // `clear()` 는 버킷과 밀집 배열을 남긴다. 빈 맵을 대입해야 종료 뒤 남는 블록이 없다. `= {}` 는 쓰지 않는다(STL 구성에서 initializer_list 대입이 선택되어 버킷이 남는다).
            _arrShard[shardIndex]._mapKeyToIndex      = Shard::NameIndexMap{};
            _arrShard[shardIndex]._mapExactKeyToIndex = Shard::SpellingIndexMap{};
        }

        {
            ScopedLock<mutex> globalLock{ _globalAppendMutex };

            _entryTable.releaseChunks();

            // 블록은 목록이 소유한다. 빈 목록을 대입하면 블록과 목록 저장소가 함께 풀린다.
            _listArenaBlock     = vector<MemoryBlock>{};
            _pCurrentArenaBlock = nullptr;
            _arenaOffset        = 0;

            _listLargeAllocation = vector<MemoryBlock>{};

            _entryCount.store( 0, std::memory_order_release );
            _numberedNameCount.store( 0, std::memory_order_release );
        }
        for ( HashedStringPool::DeclaredNameTable& table : _arrDeclaredNameTable )
        {
            UniqueLock<shared_mutex> tableLock{ table._mutex };
            table._mapEntry = unordered_map<uint64, HashedStringPool::DeclaredNameEntry>{};
        }
        for ( auto& arrCell : _arrNativeName )
        {
            for ( NativeNameCell& cell : arrCell )
            {
                cell.reset();
            }
        }
        for ( uint32 shardIndex = hashed_string::kNumShards; shardIndex > 0; --shardIndex )
        {
            _arrShard[shardIndex - 1]._mutex.unlock();
        }
    }

    const utf8* HashedStringPoolStorage::allocateString( const utf8* pStr, const uint32 length )
    {
        const size_t requiredChars = static_cast<size_t>( length ) + 1;
        const size_t requiredBytes = requiredChars * sizeof( utf8 );

        // 64KB 를 넘는 큰 문자열은 따로 할당한다.
        if ( requiredBytes > hashed_string::kArenaBlockSize )
        {
            MemoryBlock largeBlock   = MemoryBlock::allocate( requiredBytes );
            utf8*       pLargeBuffer = largeBlock.getAs<utf8>();
            std::char_traits<utf8>::copy( pLargeBuffer, pStr, length );
            pLargeBuffer[length] = static_cast<utf8>( 0 );
            _listLargeAllocation.push_back( std::move( largeBlock ) );
            return pLargeBuffer;
        }

        // 현재 블록의 공간이 모자라면 새 64KB 블록을 할당한다.
        if ( _pCurrentArenaBlock == nullptr || ( _arenaOffset + requiredChars ) * sizeof( utf8 ) > hashed_string::kArenaBlockSize )
        {
            MemoryBlock arenaBlock = MemoryBlock::allocate( hashed_string::kArenaBlockSize );
            _pCurrentArenaBlock    = arenaBlock.getAs<utf8>();
            _listArenaBlock.push_back( std::move( arenaBlock ) );
            _arenaOffset = 0;
        }

        utf8* pDestination = _pCurrentArenaBlock + _arenaOffset;
        std::char_traits<utf8>::copy( pDestination, pStr, length );
        pDestination[length] = static_cast<utf8>( 0 );
        _arenaOffset += requiredChars;
        return pDestination;
    }

    const HashedStringPoolStorage::Entry* HashedStringPoolStorage::findEntry( const uint32 entryIndex ) const noexcept
    {
        return _entryTable.find( entryIndex );
    }

    void HashedStringPoolStorage::createPredefinedNameTypes()
    {
#define REGISTER_NAME( name ) hashed_string predefined_##name{ *this, #name };
#include "Core/Predefined/PredefinedNameType.xxx"
#undef REGISTER_NAME

        // 빈 이름(0번)의 글은 빈 글이다. 맵 키는 "None" 철자로 남아 읽기가 "None" 을 빈 이름으로 되돌리고, `c_str()` · `view()` 는
        // 분기 없이 빈 글을 낸다("None" 표시는 `toString` 이 맡는다).
        static constexpr utf8 kEmptyText[1] = {};
        Entry&                noneEntry     = *_entryTable.find( static_cast<uint32>( PredefinedNameType::NameType_None ) );
        noneEntry._pStr                     = kEmptyText;
        noneEntry._stringLength             = 0;
    }

    // ------------------------------------------------------------------------------
    // hashed_string
    // ------------------------------------------------------------------------------
    hashed_string::size_type hashed_string::size() const noexcept
    {
        const HashedStringPoolStorage::Entry* pEntry = HashedStringPool::getPoolStorage().findEntry( _displayIndex );
        return ( pEntry != nullptr ) ? pEntry->_stringLength : 0;
    }

    const hashed_string::value_type* hashed_string::c_str() const noexcept
    {
        const HashedStringPoolStorage::Entry* pEntry = HashedStringPool::getPoolStorage().findEntry( _displayIndex );
        return ( pEntry != nullptr ) ? pEntry->_pStr : nullptr;
    }

    std::basic_string_view<hashed_string::value_type> hashed_string::view() const noexcept
    {
        // `c_str()` · `size()` 를 따로 부르면 엔트리를 두 번 찾는다.
        const HashedStringPoolStorage::Entry* pEntry = HashedStringPool::getPoolStorage().findEntry( _displayIndex );
        return ( pEntry != nullptr ) ? std::basic_string_view<value_type>{ pEntry->_pStr, pEntry->_stringLength } : std::basic_string_view<value_type>{};
    }

    hashed_string::hash_type hashed_string::getHash() const noexcept
    {
        const HashedStringPoolStorage::Entry* pEntry = HashedStringPool::getPoolStorage().findEntry( _displayIndex );
        return ( pEntry != nullptr ) ? pEntry->_hash : 0;
    }

    hashed_string hashed_string::findInterned( std::basic_string_view<value_type> text ) noexcept
    {
        hashed_string result;
        if ( text.empty() )
            return result;

        HashedStringPoolStorage&                 storage    = HashedStringPool::getPoolStorage();
        const hash_type                          hash       = computeHash( text );
        const uint32                             shardIndex = ( hash ^ ( hash >> 16 ) ) % kNumShards;
        HashedStringPoolStorage::Shard&          shard      = storage._arrShard[shardIndex];
        const HashedStringPoolStorage::StringKey lookupKey{ hash, text.data(), static_cast<size_type>( text.size() ) };

        ScopedSharedLock<shared_mutex> readLock{ shard._mutex };
        // 그 철자가 있으면 그것을, 없고 이름만 있으면 이름의 첫 철자를 반환한다(철자를 새로 넣지 않고 찾기만 한다).
        const auto exactIter = shard._mapExactKeyToIndex.find( lookupKey );
        if ( exactIter != shard._mapExactKeyToIndex.end() )
        {
            const HashedStringPoolStorage::Entry* pEntry = storage.findEntry( exactIter->second );
            result._comparisonIndex                      = ( pEntry != nullptr ) ? pEntry->_comparisonIndex : exactIter->second;
            result._displayIndex                         = exactIter->second;
            return result;
        }
        const auto iter = shard._mapKeyToIndex.find( lookupKey );
        if ( iter != shard._mapKeyToIndex.end() )
        {
            result._comparisonIndex = iter->second;
            result._displayIndex    = iter->second;
        }
        return result;
    }

    hashed_string::InternedIndex hashed_string::intern( const value_type* str, const size_type length ) noexcept
    {
        if ( str == nullptr || length == 0 )
            return {};
        return intern( str, length, computeHash( { str, length } ) );
    }

    hashed_string::InternedIndex hashed_string::intern( const value_type* str, const size_type length, const hash_type hash ) noexcept
    {
        return internInStorage( HashedStringPool::getPoolStorage(), str, length, hash );
    }

    /**
     * @brief 32개 샤드의 공유 락으로 빠르게 조회하고, 새 철자만 아레나에 적재해 청크에 등록합니다.
     * @details 철자 테이블에 있으면 그 철자의 엔트리와 그것이 속한 이름의 비교 엔트리를 반환한다. 없으면 엔트리를 하나 더한다.
     *          이름이 처음이면 그 엔트리가 비교 엔트리도 된다. 이름은 있고 철자만 새로우면 표시 엔트리만 더해 기존 비교 엔트리를 가리킨다
     *          (FName 에서 DisplayIndex 가 다른 철자를, ComparisonIndex 가 같은 이름을 가리키는 것과 같다).
     *          미리 정의된 이름을 적재하는 동안에는 @p storage 가 아직 전역 풀이 아니라서 엔트리를 @p storage 에서 찾는다.
     */
    hashed_string::InternedIndex hashed_string::internInStorage( HashedStringPoolStorage& storage, const value_type* str, size_type length, const hash_type hash ) noexcept
    {
        if ( str == nullptr || length == 0 )
            return {};

        const uint32                             shardIndex = ( hash ^ ( hash >> 16 ) ) % kNumShards;
        HashedStringPoolStorage::Shard&          shard      = storage._arrShard[shardIndex];
        const HashedStringPoolStorage::StringKey lookupKey{ hash, str, length };
        const auto                               makeFound = [&storage]( const uint32 displayIndex )
        {
            const HashedStringPoolStorage::Entry* pEntry = storage.findEntry( displayIndex );
            return InternedIndex{ ( pEntry != nullptr ) ? pEntry->_comparisonIndex : displayIndex, displayIndex };
        };

        // 1단계: 샤드 공유 락으로 빠르게 조회한다(이미 등록된 철자는 대부분 여기서 끝난다).
        {
            ScopedSharedLock<shared_mutex> readLock{ shard._mutex };
            const auto                     iter = shard._mapExactKeyToIndex.find( lookupKey );
            if ( iter != shard._mapExactKeyToIndex.end() )
                return makeFound( iter->second );
        }

        // 2단계: 새 철자를 등록한다. 샤드 배타 락과 전역 할당 락을 잡는다.
        UniqueLock<shared_mutex> writeLock{ shard._mutex };
        const ScopedMemoryTag    poolMemoryTag{ HashedStringPool::kPoolMemoryTag };

        // 다시 확인한다(double-check).
        const auto exactIter = shard._mapExactKeyToIndex.find( lookupKey );
        if ( exactIter != shard._mapExactKeyToIndex.end() )
            return makeFound( exactIter->second );

        // 같은 이름(대소문자 무시)이 이미 있으면 이 철자는 그 이름의 표시 엔트리다.
        const auto   nameIter       = shard._mapKeyToIndex.find( lookupKey );
        const bool   bKnownName     = nameIter != shard._mapKeyToIndex.end();
        const uint32 knownNameIndex = bKnownName ? nameIter->second : 0;
        // "none" · "NONE" 도 빈 이름이다. 표시 엔트리를 더하면 그 철자가 `view()` 로 새어 경로 자리에 간다.
        if ( bKnownName && knownNameIndex == static_cast<uint32>( PredefinedNameType::NameType_None ) )
            return {};

        ScopedLock<mutex> allocLock{ storage._globalAppendMutex };

        const uint32 newIndex = storage._entryCount.load( std::memory_order_relaxed );
        if ( newIndex >= kMaxChunks * kChunkSize )
        {
            // 멈춘다 — None 을 돌려주면 그 뒤 모든 새 이름이 서로 같아져 조용히 틀린다(감사 C-17, 언리얼 FName 도 넘치면 치명 오류)
            reportFatalError( "hashed_string pool capacity (%# entries) exceeded - every new name would collapse to None", kMaxChunks * kChunkSize );
        }

        HashedStringPoolStorage::Entry* const pEntry = storage._entryTable.getOrCreate( newIndex ); // 청크가 없으면 풀 메모리 태그로 만든다

        const value_type* internedString = storage.allocateString( str, length );
        const uint32      nameIndex      = bKnownName ? knownNameIndex : newIndex;
        pEntry->_pStr                    = internedString;
        pEntry->_stringLength            = length;
        pEntry->_hash                    = hash;
        pEntry->_comparisonIndex         = nameIndex;

        storage._entryCount.store( newIndex + 1, std::memory_order_release );

        const HashedStringPoolStorage::StringKey internedKey{ hash, internedString, length };
        shard._mapExactKeyToIndex.emplace( internedKey, newIndex );
        if ( bKnownName == false )
            shard._mapKeyToIndex.emplace( internedKey, newIndex );

        return InternedIndex{ nameIndex, newIndex };
    }

    bool hashed_string::matchesWrittenName( std::basic_string_view<utf8> written, std::basic_string_view<utf8> canonical )
    {
        if ( isSameNameText( written, canonical ) == false )
            return false;
        // 언리얼 FName 처럼 같은 이름으로 받는다(유니티 직렬화는 철자가 다른 칸을 버린다). 값은 맞게 읽히니 오류가 아니라 경고이고, 철자 쌍마다 한 번이다.
        const uint64 key = Hash::compute<HashAlgorithm::Local>( Hash::compute( written.data(), written.size(), TextCase::Exact ), Hash::compute( canonical.data(), canonical.size(), TextCase::Exact ) );
        if ( written != canonical && LogOnce::tryClaim( LogOnceKind::NameCaseMismatch, key ) )
            SW_LOG_WARNING_ID( "Serialization.NameCaseMismatch", "the name '%#' is written as '%#' - names ignore case, but write the code spelling", canonical, written );
        return true;
    }

    bool hashed_string::findCaseVariantPair( std::basic_string_view<utf8>* pName, size_t count, std::basic_string_view<utf8>& outFirst, std::basic_string_view<utf8>& outSecond )
    {
        // 대소문자를 무시한 사전순, 같으면 철자순으로 늘어놓으면 같은 이름끼리 붙고 그 안에서 철자가 바뀌는 자리가 대소문자만 다른 짝이다.
        VectorUtil::sortRange( pName, pName + count, []( std::basic_string_view<utf8> lhs, std::basic_string_view<utf8> rhs )
        {
            const int32 order = StringUtil::compare( lhs, rhs, TextCase::IgnoreCase );
            return order != 0 ? order < 0 : lhs < rhs;
        } );
        for ( size_t index = 1; index < count; ++index )
        {
            if ( pName[index - 1] != pName[index] && isSameNameText( pName[index - 1], pName[index] ) )
            {
                outFirst  = pName[index - 1];
                outSecond = pName[index];
                return true;
            }
        }
        return false;
    }

    void HashedStringPool::initialize() noexcept
    {
        SW_ASSERT( s_pInstance == nullptr );

        // 테이블의 수명은 `initialize` · `shutdown`(이름 풀 서브시스템)이 정하고 프로세스 종료의 정적 소멸에 맡기지 않는다. 함수 지역 static 객체로 두면
        // `exit()` 중 정적 소멸이 그것을 먼저 지우고, 뒤이어 도는 엔진 정리(`shutdown`)가 지워진 테이블을 읽는다. 그래서 정적 저장소에 한 번 세우고 소멸자는 부르지
        // 않는다(블록은 `shutdown` 의 `clear` 가 모두 돌려준다).
        alignas( HashedStringPoolStorage ) static uint8 s_arrStorage[sizeof( HashedStringPoolStorage )];
        static HashedStringPoolStorage&                 s_instance = *sw_placement_new( s_arrStorage ) HashedStringPoolStorage();

        // 함수 지역 static 은 한 번만 생성된다. shutdown 이 `clear()` 로 0번 청크와 미리 정의된 이름까지 돌려주므로, 두 번째
        // initialize 에서는 생성자가 돌지 않아 빈 테이블을 가리키게 된다. 그러면 `hashed_string( NameType_float3 )` 의
        // `c_str()` 이 nullptr 이 되고, 새로 intern 되는 첫 문자열이 0번(`NameType_None`)을 받아 기본 생성자와 같아진다. 둘 다
        // 조용히 틀린 답이다. 위의 단언은 검사 구성 전용이라 Shipping 에서는 막아 주지도 못한다. 그래서 저장소를 다시 생성한다.
        if ( s_instance._entryTable.find( 0 ) == nullptr )
            s_instance.initializeStorage();

        s_pInstance = &s_instance;
    }

    void HashedStringPool::shutdown() noexcept
    {
        // 단언만으로는 부족하다. Shipping 에서는 SW_ASSERT 가 사라지므로, initialize 전에 불리거나 두 번 불리면 nullptr 을
        // 역참조한다. shutdown 은 여러 번 불려도 안전해야 한다.
        if ( s_pInstance == nullptr )
            return;

        s_pInstance->clear();
        s_pInstance = nullptr;
    }

    namespace
    {
        /** @brief 종류 키 @p domainKey 의 자리 번호입니다. 빈 자리면 잡는다. 이미 잡힌 자리면 그 키가 든다(같은 종류를 두 스레드가 함께 물어도 한 자리다). */
        size_t claimDeclaredNameSlot( HashedStringPoolStorage& storage, const uint32 domainKey )
        {
            SW_ASSERT( domainKey != 0 );
            for ( size_t slot = 0; slot < HashedStringPool::kMaxDeclaredNameTableCount; ++slot )
            {
                // 먼저 읽는다: 잡힌 자리를 매번 CAS 로 두드리면 읽기마다 캐시 줄을 독점한다(잠금 없는 읽기 길도 이 함수를 지난다).
                uint32 heldKey = storage._arrDeclaredNameDomainKey[slot].load( std::memory_order_acquire );
                if ( heldKey == domainKey )
                    return slot;
                if ( heldKey != 0 )
                    continue;
                const bool bClaimed = storage._arrDeclaredNameDomainKey[slot].compare_exchange_strong( heldKey, domainKey, std::memory_order_acq_rel ); // 지면 heldKey 에 그 사이 잡은 키가 든다
                if ( bClaimed || heldKey == domainKey )
                    return slot;
            }
            reportFatalError( "HashedStringPool: more declared-name table kinds than kMaxDeclaredNameTableCount (%#)", HashedStringPool::kMaxDeclaredNameTableCount );
        }
    } // namespace

    HashedStringPool::DeclaredNameTable* HashedStringPool::findDeclaredNameTable( const uint32 domainKey ) noexcept
    {
        if ( s_pInstance == nullptr )
            return nullptr;
        return &s_pInstance->_arrDeclaredNameTable[claimDeclaredNameSlot( *s_pInstance, domainKey )];
    }

    bool HashedStringPool::tryReadNativeName( const uint32 domainKey, const uint32 hash, uint64& outID, const utf8*& outpName ) noexcept
    {
        if ( s_pInstance == nullptr )
            return false;
        const HashedStringPoolStorage::NativeNameCell& cell = s_pInstance->_arrNativeName[claimDeclaredNameSlot( *s_pInstance, domainKey )][hash % kNativeNameSlotCount];
        HashedStringPoolStorage::NativeNameSlot        slot;
        if ( cell.readRetrying( slot ) == false || slot._pName == nullptr ) // 빈 글자는 비운 칸(`clearNativeNames`)이다
            return false;
        outID    = slot._id;
        outpName = slot._pName;
        return true;
    }

    void HashedStringPool::cacheNativeName( const uint32 domainKey, const uint32 hash, const uint64 id, const utf8* pName ) noexcept
    {
        if ( s_pInstance == nullptr )
            return;
        HashedStringPoolStorage::NativeNameCell& cell = s_pInstance->_arrNativeName[claimDeclaredNameSlot( *s_pInstance, domainKey )][hash % kNativeNameSlotCount];
        (void)cell.tryWriteWithoutWaiting( HashedStringPoolStorage::NativeNameSlot{ id, pName } ); // 캐시라 다른 스레드가 쓰는 중이면 버린다(다음 읽기가 다시 푼다)
    }

    void HashedStringPool::clearNativeNames( const uint32 domainKey ) noexcept
    {
        if ( s_pInstance == nullptr )
            return;
        for ( HashedStringPoolStorage::NativeNameCell& cell : s_pInstance->_arrNativeName[claimDeclaredNameSlot( *s_pInstance, domainKey )] )
        {
            cell.writeRetrying( HashedStringPoolStorage::NativeNameSlot{} ); // reset 은 순번을 0 으로 되돌려 읽는 쪽이 옛 순번과 같은 순번을 다시 만날 수 있다. 빈 값을 쓰면 순번이 늘기만 한다
        }
    }

    bool HashedStringPool::tryClaimNumberedName() noexcept
    {
        if ( s_pInstance == nullptr )
            reportFatalError( "HashedStringPool: 이름 풀이 서기 전에 번호 이름 몫을 셌다" );
        atomic<uint32>& count   = s_pInstance->_numberedNameCount;
        uint32          current = count.load( std::memory_order_relaxed );
        while ( current < kNumberedNameBudget )
        {
            if ( count.compare_exchange_weak( current, current + 1, std::memory_order_relaxed ) )
                return true;
        }
        return false;
    }
} // namespace sw
