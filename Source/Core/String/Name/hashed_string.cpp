#include "pch.h"

#include "Core/String/Name/hashed_string.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    namespace
    {
        hashed_string::AllocationInfo* s_pInstance = nullptr;
    } // namespace

    template <>
    hashed_string::AllocationInfo& hashed_string::getAllocationInfo() noexcept
    {
        // 이름 풀은 이름 풀 서브시스템이 세운다(`initialize` → `shutdown` 이 표를 비운다) — 그 앞에 만든 이름은 풀이 없다. 정적 초기화 중의 이름
        // (클래스 · 이름공간 범위 hashed_string 상수)이 그 모양이다: 모듈을 나중에 올리는 개발 빌드에서는 숨고, 한 실행 파일로 정적 링크한 배포본(Client)
        // 에서만 main 전에 널을 짚어 메시지 없이 죽었다. 모든 구성에서 까닭을 말하고 멈춘다 — 상수는 주인 객체의 멤버나 `constexpr` 글로 둔다.
        if ( s_pInstance == nullptr )
            reportFatalError( "hashed_string was built before the name pool started (a class- or namespace-scope hashed_string constant runs at static init) - keep the text as constexpr and build the name in the owner" );
        return *s_pInstance;
    }

    template <>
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

    template <>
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
        alignas( hashed_string::AllocationInfo ) static uint8 s_arrStorage[sizeof( hashed_string::AllocationInfo )];
        static hashed_string::AllocationInfo&                 s_instance = *sw_placement_new( s_arrStorage ) hashed_string::AllocationInfo();

        // 함수 지역 static 은 한 번만 생성된다. shutdown 이 `clear()` 로 0번 청크와 미리 정의된 이름까지 돌려주므로, 두 번째
        // initialize 에서는 생성자가 돌지 않아 빈 테이블을 가리키게 된다. 그러면 `hashed_string( NameType_float3 )` 의
        // `c_str()` 이 nullptr 이 되고, 새로 intern 되는 첫 문자열이 0번(`NameType_None`)을 받아 기본 생성자와 같아진다. 둘 다
        // 조용히 틀린 답이다. 위의 단언은 검사 구성 전용이라 Shipping 에서는 막아 주지도 못한다. 그래서 저장소를 다시 생성한다.
        if ( s_instance._arrChunk[0].load( std::memory_order_acquire ) == nullptr )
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

    HashedStringPool::DeclaredNameTable* HashedStringPool::findDeclaredNameTable( const uint32 domainKey ) noexcept
    {
        SW_ASSERT( domainKey != 0 );
        if ( s_pInstance == nullptr )
            return nullptr;
        for ( size_t slot = 0; slot < kMaxDeclaredNameTableCount; ++slot )
        {
            // 빈 자리면 잡는다. 이미 잡힌 자리면 heldKey 에 그 키가 든다(같은 종류를 두 스레드가 함께 물어도 한 자리다).
            uint32 heldKey = 0;
            if ( s_pInstance->_arrDeclaredNameDomainKey[slot].compare_exchange_strong( heldKey, domainKey, std::memory_order_acq_rel ) || heldKey == domainKey )
                return &s_pInstance->_arrDeclaredNameTable[slot];
        }
        reportFatalError( "HashedStringPool: more declared-name table kinds than kMaxDeclaredNameTableCount (%#)", kMaxDeclaredNameTableCount );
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

    uint32 HashedStringPool::getNumberedNameCount() noexcept
    {
        return s_pInstance != nullptr ? s_pInstance->_numberedNameCount.load( std::memory_order_relaxed ) : 0u;
    }

    HashedStringPool::ScopedPoolMemoryTag::ScopedPoolMemoryTag() noexcept
        : _previousTag{ MemoryTag::Unknown }
    {
        if constexpr ( kMemoryTagScopesEnabled )
        {
            _previousTag = Memory::getCurrentMemoryTag();
            Memory::setCurrentMemoryTag( MemoryTag::EngineMisc );
        }
    }

    HashedStringPool::ScopedPoolMemoryTag::~ScopedPoolMemoryTag() noexcept
    {
        if constexpr ( kMemoryTagScopesEnabled )
            Memory::setCurrentMemoryTag( _previousTag );
    }
} // namespace sw
