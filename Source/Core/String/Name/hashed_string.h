/**
 * @file hashed_string.h
 * @brief 해시 기반 intern 문자열(basic_hashed_string)과 미리 정의된 이름의 열거형입니다.
 *
 * 규칙은 언리얼 FName 과 같습니다.
 * - 같음은 대소문자를 무시합니다(`"Hero" == "hero"`). 비교 인덱스(FName 의 ComparisonIndex)를 정수로 비교합니다.
 * - 표시는 적은 철자 그대로입니다. "hero" 로 만든 이름의 `c_str()` 은 "hero" 입니다(FName 의 DisplayIndex).
 *   처음 intern 된 철자를 모두에게 보여 주면, 에디터에서 `hero` 를 `Hero` 로 고치는 이름 바꾸기가 아무 일도 하지 않습니다.
 *   철자까지 비교하려면 `isEqual( other, TextCase::Exact )` 를 씁니다(FName 의 `IsEqual( …, ENameCase::CaseSensitive )`).
 * - 순서는 용도에 맞게 고릅니다. `lexicalLess` 는 대소문자를 무시한 사전순(`FNameLexicalLess`)이고,
 *   `fastLess` 는 비교 인덱스 순(`FNameFastLess`)입니다. 후자는 intern 순서라 실행마다 달라질 수 있습니다.
 * - FName 과 다른 점이 둘 있습니다.
 *   첫째, 해시는 대소문자를 무시한 FNV 이며 실행이 바뀌어도 같습니다. 바이너리 필드 이름, 열거자, 지역화 테이블이 이 값을 저장하기 때문입니다.
 *   둘째, 철자 보존은 모든 빌드 구성에서 합니다(언리얼은 에디터에서만 합니다). 저장되는 철자가 빌드에 따라 달라지지 않게 하려는 것입니다.
 * - 빈 이름(None)의 `c_str()` · `view()` 는 빈 글입니다(Godot `StringName`). "None" 표시는 `toString()` 이 냅니다(FName 의 `ToString`).
 *   읽기는 "None" 철자를 빈 이름으로 되돌립니다(쌓인 데이터).
 * - FName 의 숫자 꼬리(`Actor_12` = "Actor" + 13)는 두지 않았습니다.
 *   `c_str()` 의 영구 포인터를 보관하는 곳이 많고, 같은 이름의 번호는 `GameObjectManager` 가 다시 쓰기 때문입니다.
 *
 * lock-free 청크 테이블과 문자열 아레나 위에 만든 intern 문자열입니다.
 * - c_str() · size() · getHash() 는 락 없이 O(1) 포인터 역참조로 바로 반환합니다.
 * - 문자열은 64KB 연속 아레나 블록에 모아 담아, 메모리 단편화와 문자열마다의 malloc 을 없앱니다.
 * - intern 생성 · 조회에는 32개로 나눈 샤드 뮤텍스를 써서 여러 스레드가 동시에 만들 수 있습니다.
 */
#pragma once
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/array.h"
#include "Core/Container/unordered_map.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/FatalFormat.h"
#include "Core/Memory/Memory.h"
#include "Core/Memory/MemoryBlock.h"
#include "Core/String/StringUtil.h"

namespace sw
{

    /**
     * @enum PredefinedNameType
     * @brief PredefinedNameType.xxx 의 REGISTER_NAME 으로 만들어지는 미리 정의된 이름의 열거형입니다.
     */
    enum class PredefinedNameType : uint8
    {
#define REGISTER_NAME( index, name ) NameType_##name = ( index ),
#include "Core/Predefined/PredefinedNameType.xxx"

#undef REGISTER_NAME
        Count
    };

    /** @brief REGISTER_NAME 번호를 줄 순서대로 늘어놓은 테이블입니다(아래 static_assert 전용). */
    inline constexpr uint32 kArrPredefinedNameIndex[] = {
#define REGISTER_NAME( index, name ) static_cast<uint32>( PredefinedNameType::NameType_##name ),
#include "Core/Predefined/PredefinedNameType.xxx"

#undef REGISTER_NAME
    };

    /** @brief 미리 정의된 이름 번호가 0 부터 빈틈없이 이어지는지 확인합니다. */
    constexpr bool isPredefinedNameIndexContiguous() noexcept
    {
        for ( uint32 nameIndex = 0; nameIndex < static_cast<uint32>( SW_COUNT_OF( kArrPredefinedNameIndex ) ); ++nameIndex )
        {
            if ( kArrPredefinedNameIndex[nameIndex] != nameIndex )
                return false;
        }
        return true;
    }

    // 번호가 곧 intern 인덱스다. 미리 정의된 이름은 빈 테이블에 줄 순서대로 적재되고, basic_hashed_string 은
    // PredefinedNameType 을 그대로 인덱스로 캐스팅한다. 중간에 줄 하나를 끼워 넣고 번호를 다시 매기지 않으면 그 뒤의
    // 이름이 모두 다른 문자열을 가리킨다.
    static_assert( isPredefinedNameIndexContiguous(),
                   "PredefinedNameType.xxx: REGISTER_NAME 번호는 줄 순서(0부터)와 같아야 합니다." );
} // namespace sw

namespace sw
{
    // 이름 비교의 대소문자는 `TextCase`(CharUtil.h)다. 기본 비교(`==`)는 `IgnoreCase` 이고 FName 의 ENameCase 자리다.
    // ------------------------------------------------------------------------------
    // 1) basic_hashed_string. 비교 인덱스와 표시 인덱스를 가지며, 같음은 비교 인덱스의 정수 비교다(FName).
    // ------------------------------------------------------------------------------
    template <typename T, typename N = uint32>
    /**
     * @class basic_hashed_string
     * @brief intern 테이블 인덱스로 O(1) 정수 비교를 하는 불변 문자열입니다. 같음은 대소문자를 무시하고, 표시는 적은 철자 그대로입니다.
     */
    class basic_hashed_string
    {
        using value_type = T;
        using size_type  = N;
        using hash_type  = N;

    public:
        static constexpr uint32 kChunkShift     = 10;                  /**< 청크 크기의 비트 시프트(1024 = 2^10) */
        static constexpr uint32 kChunkSize      = 1u << kChunkShift;   /**< 청크 하나의 엔트리 수(1024) */
        static constexpr uint32 kChunkMask      = kChunkSize - 1u;     /**< 청크 안 오프셋 마스크 */
        static constexpr uint32 kMaxChunks      = 1024;                /**< 최대 청크 수(총 1,048,576개). 65,536개 정도면 파일 하나가 채울 수 있다 */
        static constexpr uint32 kNumShards      = 32;                  /**< 해시로 나눈 락 샤드 수 */
        static constexpr size_t kArenaBlockSize = size_t{ 64 } * 1024; /**< 문자열 아레나 블록 크기(64KB) */

        /** @brief intern 해시를 unordered_map 키로 쓰기 위한 해시 함수 객체입니다. */
        struct HashFunc
        {
            /** @brief intern 해시 값을 size_t 로 반환합니다. */
            size_t operator()( const basic_hashed_string& key ) const noexcept { return key.getHash(); }
        };
        /** @brief intern 맵, 청크 테이블, 아레나 저장소입니다. */
        struct AllocationInfo;

        /** @brief NameType_None 인덱스인 빈 이름으로 둡니다. */
        basic_hashed_string() noexcept
            : _comparisonIndex{ static_cast<uint32>( PredefinedNameType::NameType_None ) }
            , _displayIndex{ static_cast<uint32>( PredefinedNameType::NameType_None ) } {}

        /** @brief 미리 정의된 이름 타입으로 바로 만듭니다(O(1)). */
        explicit basic_hashed_string( PredefinedNameType type ) noexcept
            : _comparisonIndex{ static_cast<uint32>( type ) }
            , _displayIndex{ static_cast<uint32>( type ) } {}

        /** @brief 문자열을 length 만큼 intern 하고 그 인덱스를 가집니다. */
        basic_hashed_string( const value_type* pStr, const size_type length ) noexcept
            : basic_hashed_string{ helper( pStr, length ) } {}

        /** @brief string_view 를 intern 하고 그 인덱스를 가집니다. */
        explicit basic_hashed_string( const std::basic_string_view<value_type> sv ) noexcept
            : basic_hashed_string{ helper( sv.data(), static_cast<size_type>( sv.size() ) ) } {}

        /** @brief 배열 버퍼를 intern 하고 그 인덱스를 가집니다. */
        template <size_t U>
        explicit basic_hashed_string( const array<value_type, U>& scopedString ) noexcept
            : basic_hashed_string{ helper( scopedString.data() ) } {}

        /**
         * @brief 리터럴 배열을 intern 하고 그 인덱스를 가집니다. 암시적 변환이라 `isActionDown( "Jump" )` 처럼 쓸 수 있습니다.
         * @details 리터럴은 컴파일 타임에 정해진 유한 집합이라 intern 이 계속 늘어날 수 없다. 포인터, `string_view`, `string` 에서의 변환은 그대로 explicit 이다.
         *          동적 텍스트를 이름으로 올리는 곳은 눈에 보여야 하기 때문이다(StringTable 처럼 조회만 하려는 텍스트를 intern 하면 그것이 곧 누수다).
         *          같은 이름의 함수에 `string_view` 오버로드와 `hashed_string` 오버로드를 둘 다 두면 리터럴 호출이 모호해지므로 그런 쌍은 두지 않는다
         *          (InputMap 의 쌍 37개를 이 규칙으로 제거했다).
         */
        template <size_type U>
        basic_hashed_string( const value_type ( &str )[U] ) noexcept
            : basic_hashed_string{ helper( str ) } {}

        /** @brief 널 종료 문자열을 intern 하고 그 인덱스를 가집니다. */
        explicit basic_hashed_string( const T* pStr ) noexcept
            : basic_hashed_string{ helper( pStr ) } {}

        /**
         * @brief intern 된 문자 수(널 제외)입니다. 락 없이 O(1) 로 조회합니다.
         */
        size_type size() const noexcept;

        /**
         * @brief intern 테이블에 있는 널 종료 C 문자열입니다. 락 없이 O(1) 로 조회합니다.
         */
        const value_type* c_str() const noexcept;

        /**
         * @brief intern 된 문자열의 뷰입니다. 락 없이 O(1) 로 조회합니다(엔트리를 한 번 찾는다).
         */
        std::basic_string_view<value_type> view() const noexcept;

        /**
         * @brief 사람이 읽는 글입니다. 빈 이름이면 "None" 입니다(언리얼 FName 의 `ToString`). 로그 · 에디터 표시 · 열거자 이름처럼 보이는 글은 이것으로 꺼냅니다.
         * @details `c_str()` · `view()` 는 빈 이름이면 빈 글이다(Godot `StringName` → `String`). 그래서 경로 · 에셋 id · 키 자리에 그대로 넘겨도
         *          'None' 파일을 찾지 않는다. 돌려주는 글의 `data()` 는 늘 널로 끝난다.
         *          열거자 `None` 의 이름도 빈 이름이므로(`hashed_string( "None" )` 이 빈 이름이다) 열거자 이름을 글로 꺼내는 곳은 이것을 쓴다.
         */
        std::basic_string_view<value_type> toString() const noexcept
        {
            if ( empty() )
                return { kNoneText, sizeof( kNoneText ) - 1 };
            return view();
        }

        /**
         * @brief intern 키의 FNV 해시입니다. 락 없이 O(1) 로 조회합니다.
         */
        hash_type getHash() const noexcept;

        /**
         * @brief 문자열을 intern 하지 않고 해시만 계산합니다.
         * @details `getHash()` 와 같은 값이 나온다. intern 여부와 상관없이 같은 해시 규칙을 쓴다. 해시로만 여는 테이블(`StringTable` 등)을 조회할 때 쓴다.
         *          조회하려고 intern 하면 그 문자열이 아레나에 영원히 남는다. 대사 원문처럼 키가 아닌 텍스트로 묻는 곳에서는 그것이 계속 늘어나는 누수가 된다.
         */
        static constexpr hash_type computeHash( std::basic_string_view<value_type> text ) noexcept
        {
            if ( text.empty() )
                return static_cast<hash_type>( 0 );
            return Hash::compute<std::is_same_v<hash_type, uint32> ? HashAlgorithm::FNV1a32 : HashAlgorithm::FNV1a64>( text.data(), text.size(), TextCase::IgnoreCase );
        }

        /**
         * @brief 이미 intern 된 문자열이면 그 이름을, 아니면 None 을 반환합니다. 테이블에 넣지 않습니다.
         * @details 파일에서 읽은 이름으로 무엇을 찾기만 할 때 쓴다(타입, 메서드). 등록된 것의 이름은 이미 테이블에 있으므로 없으면 찾는 대상도 없다.
         *          찾으려고 intern 하면 파일 하나가 서로 다른 이름 수만 개로 전역 테이블을 채울 수 있다. 테이블이 차면 그 뒤 엔진의 모든 새 이름이 None 이 된다.
         */
        static basic_hashed_string findInterned( std::basic_string_view<value_type> text ) noexcept;

        /** @brief 전역 테이블에 intern 된 문자열 수입니다(진단과 테스트용). 줄지 않습니다. */
        static uint32 getInternedCount() noexcept { return getAllocationInfo()._entryCount.load( std::memory_order_acquire ); }

        /**
         * @brief 비어 있는지 반환합니다. 비교 인덱스만 봅니다.
         * @details 길이 0 인 엔트리는 None 하나다 — 빈 글 · "none" 철자는 intern 이 None 을 돌려주고(`helper_internal`) 엔트리를 더하지 않는다. 그래서 표를 읽지 않는다.
         */
        bool empty() const noexcept { return _comparisonIndex == static_cast<uint32>( PredefinedNameType::NameType_None ); }

        /** @brief 비교 인덱스를 반환합니다. 대소문자를 무시한 이름의 번호이며(FName 의 ComparisonIndex), 같은 이름이면 철자가 달라도 같습니다. */
        uint32 getIndex() const noexcept { return _comparisonIndex; }

        /** @brief 표시 인덱스를 반환합니다. 적은 철자의 번호이며(FName 의 DisplayIndex), 철자까지 같아야 같습니다. */
        uint32 getDisplayIndex() const noexcept { return _displayIndex; }

        /** @brief 같은 이름인지 확인합니다(FName 의 `IsEqual`). 기본은 `==` 와 같이 대소문자를 무시하고, `Exact` 면 철자까지 봅니다. */
        bool isEqual( const basic_hashed_string& other, TextCase textCase = TextCase::IgnoreCase ) const noexcept
        {
            return textCase == TextCase::Exact ? _displayIndex == other._displayIndex : _comparisonIndex == other._comparisonIndex;
        }

        /**
         * @brief 글로 든 두 이름이 같은 이름인지입니다. `==` 와 같은 규칙(ASCII 대소문자 무시)을 intern 없이 봅니다.
         * @details XML · JSON 의 태그 · 속성 · 키 이름과 리플렉션의 글 이름 찾기가 모두 이 규칙 하나를 쓴다(이름 해시 `computeHash` 도 대소문자를 무시한다).
         *          데이터의 이름을 코드의 이름과 맞출 때는 철자가 갈린 것을 알리는 `matchesWrittenName` 을 쓴다.
         */
        static bool isSameNameText( std::basic_string_view<value_type> lhs, std::basic_string_view<value_type> rhs ) noexcept { return StringUtil::equals( lhs, rhs, TextCase::IgnoreCase ); }

        /**
         * @brief 데이터에 적힌 이름 @p written 이 코드의 정본 이름 @p canonical(PROPERTY 이름 · 원소 이름 상수)과 같은 이름(`isSameNameText`)이면 true 입니다.
         * @details 대소문자만 다르면 받고, 철자 쌍마다 한 번 경고 `Serialization.NameCaseMismatch` 를 남겨 데이터를 정본 철자로 고치게 한다.
         */
        static bool matchesWrittenName( std::basic_string_view<value_type> written, std::basic_string_view<value_type> canonical );

        /**
         * @brief 이름 @p pName[0, @p count) 가운데 대소문자만 다른 두 이름을 찾아 @p outFirst · @p outSecond 에 넣습니다. 있으면 true 이고, 배열 차례를 바꿉니다.
         * @details 두 이름은 `isSameNameText` 로 같은 칸이라, 한 원소 · 객체 안에 함께 있으면 어느 쪽을 읽을지 갈린다. 철자까지 같은 이름은 겹쳐도 된다(XML 의 되풀이 원소).
         */
        static bool findCaseVariantPair( std::basic_string_view<value_type>* pName, size_t count, std::basic_string_view<value_type>& outFirst, std::basic_string_view<value_type>& outSecond );

        /** @brief 대소문자를 무시한 사전순으로 앞인지 확인합니다(FName 의 `LexicalLess`). 정렬 결과를 사람이 보거나 파일에 쓸 때 씁니다. */
        bool lexicalLess( const basic_hashed_string& other ) const noexcept
        {
            return _comparisonIndex != other._comparisonIndex && StringUtil::compare( view(), other.view(), TextCase::IgnoreCase ) < 0;
        }

        /** @brief 비교 인덱스 순으로 앞인지 확인합니다(FName 의 `FastLess`). 빠르지만 순서에 의미가 없고 실행마다 다르므로 찾기용 정렬에만 씁니다. */
        bool fastLess( const basic_hashed_string& other ) const noexcept { return _comparisonIndex < other._comparisonIndex; }

        /** @brief 지정한 미리 정의된 이름 타입인지 확인합니다. */
        bool isPredefinedType( PredefinedNameType type ) const noexcept
        {
            return _comparisonIndex == static_cast<uint32>( type );
        }

        /** @brief 미리 정의된 이름 타입을 반환합니다. 미리 정의된 이름이 아니면 NameType_None 입니다. */
        PredefinedNameType getPredefinedType() const noexcept
        {
            if ( _comparisonIndex < static_cast<uint32>( PredefinedNameType::Count ) )
                return static_cast<PredefinedNameType>( _comparisonIndex );
            return PredefinedNameType::NameType_None;
        }

    private:
        static constexpr value_type kNoneText[] = "None"; ///< 빈 이름의 표시 글(`toString`)이자 빈 이름으로 읽히는 철자입니다

        /** @brief intern 한 이름의 두 인덱스입니다. */
        struct InternedIndex
        {
            uint32 _comparisonIndex{ static_cast<uint32>( PredefinedNameType::NameType_None ) };
            uint32 _displayIndex{ static_cast<uint32>( PredefinedNameType::NameType_None ) };
        };
        /** @brief 해시 맵 조회와 엔트리 키에 쓰는 구조체입니다. */
        struct StringKey;

        /** @brief 청크 엔트리입니다(정의는 아래에 있으므로 여기서는 불완전 타입이어도 됩니다). */
        struct Entry;

        /** @brief intern 결과로 만듭니다. */
        explicit basic_hashed_string( const InternedIndex& interned ) noexcept
            : _comparisonIndex{ interned._comparisonIndex }
            , _displayIndex{ interned._displayIndex } {}

        /**
         * @brief 널 종료 문자열의 intern 인덱스를 구합니다. 길이와 해시를 부르는 자리에서 구한다.
         * @details 리터럴 생성(`hashed_string( "Jump" )`)이 이 길을 탄다. 글이 보이는 인라인 문맥이라 컴파일러가 길이 · FNV 해시를 상수로 접을 수 있다.
         *          intern 몸통(`helper_internal`)은 커서 인라인되지 않으므로 해시를 그 안에서 구하면 접지 못한다.
         */
        SW_INLINE static InternedIndex helper( const T* pStr ) noexcept
        {
            if ( pStr == nullptr )
                return {};
            const size_type length = static_cast<size_type>( std::char_traits<T>::length( pStr ) );
            if ( length == 0 )
                return {};
            return helper( pStr, length, computeHash( { pStr, length } ) );
        }

        /** @brief 전역 intern 테이블에서 인덱스를 찾거나 넣습니다. */
        static InternedIndex helper( const T* pStr, size_type length ) noexcept;

        /** @brief 해시 @p hash(`computeHash` 의 값)를 이미 구한 글로 전역 intern 테이블에서 인덱스를 찾거나 넣습니다. */
        static InternedIndex helper( const T* pStr, size_type length, hash_type hash ) noexcept;

        /** @brief 지정한 intern 테이블에 넣고 그 인덱스를 가집니다(미리 정의된 이름용). */
        basic_hashed_string( AllocationInfo& info, const T* pStr ) noexcept
            : basic_hashed_string{ helper_internal( info, pStr, StringUtil::strlen( pStr ), computeHash( pStr ) ) } {}

        /**
         * @brief info 테이블에서 찾거나 사본을 넣어 인덱스를 반환합니다. 새 철자면 표시 엔트리를 더하고, 새 이름이면 그 엔트리가 비교 엔트리도 됩니다.
         * @param hash @p pStr 의 `computeHash` 값입니다(부르는 쪽이 구한다).
         */
        static InternedIndex helper_internal( AllocationInfo& info, const T* pStr, size_type length, hash_type hash ) noexcept;

        /** @brief 전역 intern 테이블입니다. */
        static AllocationInfo& getAllocationInfo() noexcept;

        /** @brief 엔트리를 락 없이 O(1) 로 찾습니다. 없는 인덱스면 nullptr 입니다. */
        static const Entry* findEntry( uint32 entryIndex ) noexcept;

        /** @brief 표시 엔트리 번호로 `InternedIndex` 를 만듭니다. 비교 엔트리는 엔트리가 가리키는 값이고, 엔트리가 없으면 표시 번호를 씁니다. */
        static InternedIndex makeInterned( uint32 displayIndex ) noexcept;

    private:
        uint32 _comparisonIndex; ///< 대소문자를 무시한 이름의 엔트리(같음 비교, 해시, 미리 정의된 이름에 쓴다).
        uint32 _displayIndex;    ///< 적은 철자의 엔트리(`c_str()` 과 `size()` 에 쓴다).
    };
} // namespace sw

namespace sw
{
    /** @brief 같은 이름인지 비교합니다. 비교 인덱스를 정수로 비교하므로 대소문자를 무시합니다. 철자까지 비교하려면 `isEqual( other, TextCase::Exact )` 를 씁니다. */
    template <typename T>
    bool operator==( const basic_hashed_string<T>& lhs, const basic_hashed_string<T>& rhs ) noexcept
    {
        return lhs.getIndex() == rhs.getIndex();
    }

    /** @brief 다른 이름인지 비교합니다. */
    template <typename T>
    bool operator!=( const basic_hashed_string<T>& lhs, const basic_hashed_string<T>& rhs ) noexcept
    {
        return lhs.getIndex() != rhs.getIndex();
    }

    // 순서 연산자(<, <=, >, >=)는 두지 않는다. FName 처럼 용도에 맞게 고른다. 사람이 보는 순서는 `HashedStringLexicalLess`, 찾기용은 `HashedStringFastLess` 를 쓴다.

    using hashed_string = basic_hashed_string<utf8>;

    // ------------------------------------------------------------------------------
    // 2) intern 테이블. Engine.dll(Core OBJECT)만 소유하고, 모든 모듈은 이 export 만 쓴다.
    // ------------------------------------------------------------------------------
    /** @brief hashed_string 의 intern 테이블입니다. */
    struct SW_API HashedStringPool
    {
        /** @brief intern 테이블을 초기화합니다. */
        static void initialize() noexcept;
        /** @brief intern 테이블을 비웁니다. 그 뒤 hashed_string 을 쓰면 UB 입니다. */
        static void shutdown() noexcept;

        /**
         * @brief 이름 풀이 드는 선언 표(`DeclaredNameRegistry`)의 자리 수입니다. 종류마다 표가 따로 있다.
         * @details 종류(태그 · 위 층의 플래그 …)는 Core 가 이름으로 알지 않는다. 표를 쓰는 쪽이 종류 이름의 해시로 빈 자리를 잡는다(`findDeclaredNameTable`).
         */
        static constexpr size_t kMaxDeclaredNameTableCount = 4;
        /** @brief 선언 표의 한 줄입니다. */
        struct DeclaredNameEntry
        {
            const utf8* _pName{ nullptr }; ///< 처음 선언한 철자(이 풀의 글자)
            uint64      _parentID{ 0 };    ///< 부모 줄의 id. 0 이면 뿌리다(계층 없는 표는 늘 0)
        };
        /** @brief 선언 표 하나입니다. 이름 해시(대소문자 무시) → 줄. 읽고 쓰는 쪽이 `_mutex` 를 잡는다. */
        struct DeclaredNameTable
        {
            mutable shared_mutex                               _mutex;
            unordered_map<uint64, DeclaredNameEntry> _mapEntry SW_GUARDED_BY( _mutex );
        };
        /**
         * @brief 종류 키 @p domainKey(종류 이름의 `hashed_string::computeHash`, 0 이 아니다)의 선언 표입니다. 처음 묻는 키는 빈 자리를 잡는다. 풀이 서지 않았으면 nullptr 입니다.
         * @details 표는 풀이 든다. 줄의 글자가 풀에 있어 수명이 같고, 기동 뒤 자란 표는 풀과 함께 이름 풀 서브시스템의 소멸에서 돌아간다(Godot `StringName` 풀 자리).
         *          조건식 컴파일 · 카탈로그 읽기 워커가 문맥 없이 찾으므로 서비스 범위의 서브시스템에 두지 않는다.
         *          자리가 모자라면 멈춘다. 코드가 표 종류를 더한 것이라 `kMaxDeclaredNameTableCount` 를 올린다.
         */
        [[nodiscard]] static DeclaredNameTable* findDeclaredNameTable( uint32 domainKey ) noexcept;

        /** @brief 풀의 이름 칸 수입니다. 다 차면 그 뒤의 새 이름이 모두 None 이 된다. */
        static constexpr uint32 kCapacity = hashed_string::kChunkSize * hashed_string::kMaxChunks;
        /** @brief 번호 이름(`Bullet_7`, 이름을 유일하게 만드는 쪽이 지은 것)이 풀에 새로 넣을 수 있는 수입니다. 나머지 1/4 은 에셋 경로 · 태그 · 프로퍼티 이름 몫이다. */
        static constexpr uint32 kNumberedNameBudget = kCapacity / 4 * 3;
        /**
         * @brief 번호 이름 하나를 풀에 새로 넣겠다고 몫에서 셉니다. 몫이 찼으면 세지 않고 false 이고, 부르는 쪽이 멈춘다(언리얼 FNamePool 도 차면 멈춘다).
         * @details 몫은 풀과 같이 프로세스에 하나이고 확인과 세기가 원자 연산 하나다. 오브젝트 id 공간(엔진 · 엔진 없는 매니저마다 하나)이 세면 공간마다 3/4 를 받아
         *          합이 풀을 넘는다. 풀을 비우면 0 으로 돌아간다.
         */
        [[nodiscard]] static bool tryClaimNumberedName() noexcept;
        /** @brief 번호 이름 몫에서 센 수입니다(진단 · 테스트). */
        static uint32 getNumberedNameCount() noexcept;

        /**
         * @struct ScopedPoolMemoryTag
         * @brief 스코프 동안 이 스레드의 할당을 이름 풀의 태그(`MemoryTag::EngineMisc`)로 셉니다.
         * @details 풀의 블록(청크, 문자열 아레나, 샤드 맵)은 이름을 처음 넣은 하위 시스템의 것이 아니다. 둘러싼 스코프의 태그로 세면 같은 메모리가
         *          "누가 먼저 넣었나"에 따라 태그를 옮겨 다닌다. 새 이름을 넣는 느린 경로와 저장소를 만드는 곳에서만 붙인다.
         *          배포본(`kMemoryTagScopesEnabled` 가 아닌 구성)에서는 아무것도 하지 않습니다.
         */
        struct SW_API ScopedPoolMemoryTag
        {
            /** @brief 지금 태그를 저장하고 `EngineMisc` 로 바꿉니다. */
            ScopedPoolMemoryTag() noexcept;
            /** @brief 들어오기 전의 태그로 되돌립니다. */
            ~ScopedPoolMemoryTag() noexcept;

            /** @brief 복사를 금지합니다. */
            ScopedPoolMemoryTag( const ScopedPoolMemoryTag& ) = delete;
            /** @brief 복사 대입을 금지합니다. */
            ScopedPoolMemoryTag& operator=( const ScopedPoolMemoryTag& ) = delete;

        private:
            MemoryTag _previousTag; ///< 들어오기 전의 스레드 태그
        };
    };

    template <>
    SW_API hashed_string::AllocationInfo& hashed_string::getAllocationInfo() noexcept;
    template <>
    SW_API bool hashed_string::matchesWrittenName( std::basic_string_view<utf8> written, std::basic_string_view<utf8> canonical );
    template <>
    SW_API bool hashed_string::findCaseVariantPair( std::basic_string_view<utf8>* pName, size_t count, std::basic_string_view<utf8>& outFirst, std::basic_string_view<utf8>& outSecond );
} // namespace sw

namespace sw
{
    // ------------------------------------------------------------------------------
    // 3) StringKey. 샤드 맵 검색용 키다(비소유 포인터).
    // ------------------------------------------------------------------------------
    template <typename T, typename N>
    struct basic_hashed_string<T, N>::StringKey final
    {
        hash_type         _hash{ 0 };
        const value_type* _pStr{ nullptr };
        size_type         _stringLength{ 0 };

        /** @brief FNV 해시를 size_t 로 반환하는 해시 함수 객체입니다. */
        struct HashFunc
        {
            size_t operator()( const StringKey& key ) const noexcept
            {
                return static_cast<size_t>( key._hash );
            }
        };

        /** @brief 대소문자를 무시하고 같은지 비교합니다(해시, 길이, 문자열 순서로 빠르게 검사합니다). 비교 엔트리 테이블의 같음입니다. */
        struct EqualIgnoreCase
        {
            bool operator()( const StringKey& lhs, const StringKey& rhs ) const noexcept
            {
                if ( lhs._hash != rhs._hash || lhs._stringLength != rhs._stringLength )
                    return false;
                return StringUtil::equals( std::basic_string_view<T>( lhs._pStr, lhs._stringLength ),
                                           std::basic_string_view<T>( rhs._pStr, rhs._stringLength ), TextCase::IgnoreCase );
            }
        };

        /** @brief 철자까지 같은지 비교합니다. 표시 엔트리 테이블의 같음이며, 해시는 대소문자를 무시하므로 철자만 다른 것은 같은 버킷에 들어갑니다. */
        struct EqualExact
        {
            bool operator()( const StringKey& lhs, const StringKey& rhs ) const noexcept
            {
                if ( lhs._hash != rhs._hash || lhs._stringLength != rhs._stringLength )
                    return false;
                return std::char_traits<T>::compare( lhs._pStr, rhs._pStr, lhs._stringLength ) == 0;
            }
        };
    };

    // ------------------------------------------------------------------------------
    // 4) AllocationInfo. 청크 테이블, 64KB 문자열 아레나, 32개 샤드 뮤텍스로 이루어진다.
    // ------------------------------------------------------------------------------
    /** @brief 청크 엔트리입니다. 락 없이 읽을 수 있도록 바뀌지 않는 데이터 슬롯입니다. */
    template <typename T, typename N>
    struct basic_hashed_string<T, N>::Entry
    {
        const value_type* _pStr{ nullptr };      ///< 아레나에 적재된 불변 C 문자열 포인터
        size_type         _stringLength{ 0 };    ///< 문자열 길이(널 제외)
        hash_type         _hash{ 0 };            ///< 미리 계산한 FNV 해시 값(대소문자 무시, 철자가 달라도 같다).
        uint32            _comparisonIndex{ 0 }; ///< 이 철자가 속한 이름의 비교 엔트리(처음 intern 된 철자면 자기 자신).
    };

    /**
     * @struct AllocationInfo
     * @brief 문자열 intern 풀의 저장소이자 검색 엔진입니다.
     * @details
     * - 청크 테이블(`_arrChunk`):
     *   1024개 단위의 Entry 청크 배열(`atomic<Entry*> _arrChunk[kMaxChunks]`)을 관리합니다. 인덱스를 `chunkIndex = id / 1024`,
     *   `offset = id % 1024` 로 나누기만 하면 되므로, 뮤텍스 없이 O(1) 포인터 역참조로 문자열 포인터, 길이, 해시를
     *   바로 반환합니다.
     * - 문자열 아레나(`_listArenaBlock`):
     *   짧은 문자열마다 `new[]` 를 따로 부르면 힙 단편화가 생기므로, 64KB 연속 메모리 블록을 미리 할당하고 차례로 채워 넣어
     *   힙 할당 횟수를 99% 이상 줄입니다.
     * - 32개 샤드 뮤텍스(`_arrShard`):
     *   여러 스레드에서 intern 요청이 몰릴 때 락 하나에 경합이 생기지 않도록, 해시 상위 비트로 32개의 독립된
     *   `shared_mutex` 와 `unordered_map` 에 나눠 처리합니다.
     */
    template <typename T, typename N>
    struct basic_hashed_string<T, N>::AllocationInfo
    {
        friend class basic_hashed_string<T, N>;

        using Entry = typename basic_hashed_string<T, N>::Entry;

        /** @brief 32개로 나눈 맵 샤드입니다(각자 shared_mutex 로 보호합니다). */
        struct Shard
        {
            using NameIndexMap     = unordered_map<StringKey, uint32, typename StringKey::HashFunc, typename StringKey::EqualIgnoreCase>;
            using SpellingIndexMap = unordered_map<StringKey, uint32, typename StringKey::HashFunc, typename StringKey::EqualExact>;

            mutable shared_mutex _mutex;              ///< 이 샤드 전용 읽기/쓰기 락
            NameIndexMap         _mapKeyToIndex;      ///< 이름(대소문자 무시)에서 비교 엔트리 인덱스로 가는 맵
            SpellingIndexMap     _mapExactKeyToIndex; ///< 철자에서 표시 엔트리 인덱스로 가는 맵
        };

        atomic<Entry*> _arrChunk[kMaxChunks]{}; /**< 1024 단위 엔트리 청크의 원자 포인터 배열(락 없는 O(1) 조회) */
        atomic<uint32> _entryCount{ 0 };        /**< 지금까지 등록된 문자열 수(단조 증가하는 인덱스) */
        mutex          _globalAppendMutex;      /**< 새 청크를 만들거나 64KB 아레나 블록을 더할 때 쓰는 뮤텍스 */

        vector<MemoryBlock> _listArenaBlock;                /**< 64KB 단위 연속 문자열 아레나 블록 목록(목록이 소유한다) */
        value_type*         _pCurrentArenaBlock{ nullptr }; ///< 지금 문자열을 채우고 있는 활성 아레나 블록(`_listArenaBlock` 의 마지막 블록을 빌려 본다)
        size_t              _arenaOffset{ 0 };              ///< 활성 아레나 블록 안에서 다음에 쓸 위치
        vector<MemoryBlock> _listLargeAllocation;           /**< 64KB 를 넘는 큰 문자열 전용 개별 힙 블록 목록(목록이 소유한다) */

        Shard _arrShard[kNumShards]; /**< 32개 샤드 해시맵 배열 */

        HashedStringPool::DeclaredNameTable _arrDeclaredNameTable[HashedStringPool::kMaxDeclaredNameTableCount];       ///< `HashedStringPool::findDeclaredNameTable`
        atomic<uint32>                      _arrDeclaredNameDomainKey[HashedStringPool::kMaxDeclaredNameTableCount]{}; ///< 자리마다 잡은 종류 키(0 은 빈 자리). 풀을 비워도 남아 다시 세운 풀에서 같은 자리다
        atomic<uint32>                      _numberedNameCount{ 0 };                                                   ///< `HashedStringPool::tryClaimNumberedName`

        /** @brief intern 테이블 생성자입니다(0번 청크와 미리 정의된 이름을 미리 적재합니다). */
        AllocationInfo()
        {
            initializeStorage();
        }

        /**
         * @brief 0번 청크를 잡고 미리 정의된 이름을 적재합니다. 빈 테이블에서만 부릅니다.
         * @details 생성자와 `HashedStringPool::initialize` 가 함께 쓴다. 후자가 필요한 이유는 그 인스턴스가 함수 지역 static 이라
         *          두 번째 initialize 에서는 생성자가 돌지 않기 때문이다. `clear()` 가 0번 청크까지 돌려준 뒤라 그대로 두면
         *          빈 테이블을 가리키게 된다.
         */
        void initializeStorage()
        {
            const HashedStringPool::ScopedPoolMemoryTag poolMemoryTag;

            // 0번 청크를 미리 할당해 미리 정의된 이름을 적재한다.
            constexpr size_t chunkSize   = sizeof( Entry ) * kChunkSize;
            Entry*           pFirstChunk = static_cast<Entry*>( Memory::allocate( chunkSize ) );
            Memory::set( pFirstChunk, 0, chunkSize );
            _arrChunk[0].store( pFirstChunk, std::memory_order_release );

            createPredefinedNameTypes();

            // 두 이름이 대소문자만 다르면 둘째는 첫째의 표시 엔트리가 되어(같음은 대소문자를 무시한다) 비교 인덱스가 열거값과
            // 어긋난다. 번호가 줄 순서와 맞는지는 static_assert 가 확인하지만, 합쳐진 것은 여기서만 보인다.
            SW_ASSERT( _entryCount.load( std::memory_order_relaxed ) == static_cast<uint32>( PredefinedNameType::Count ) );
        }

        /** @brief 모든 메모리 블록, 청크, 맵을 한꺼번에 해제합니다. 맵과 목록은 저장소(버킷, 밀집 배열, 용량)까지 돌려줍니다. */
        void clear() noexcept SW_NO_THREAD_SAFETY_ANALYSIS // 샤드 잠금을 모두 잡고 끝에 함께 놓는다. 분석은 배열 원소의 잠금을 따라가지 못한다
        {
            for ( uint32 shardIndex = 0; shardIndex < kNumShards; ++shardIndex )
            {
                _arrShard[shardIndex]._mutex.lock();
                // `clear()` 는 버킷과 밀집 배열을 남긴다. 빈 맵을 대입해야 종료 뒤 남는 블록이 없다. `= {}` 는 쓰지 않는다(STL 구성에서 initializer_list 대입이 선택되어 버킷이 남는다).
                _arrShard[shardIndex]._mapKeyToIndex      = typename Shard::NameIndexMap{};
                _arrShard[shardIndex]._mapExactKeyToIndex = typename Shard::SpellingIndexMap{};
            }

            {
                ScopedLock<mutex> globalLock{ _globalAppendMutex };

                for ( uint32 chunkIndex = 0; chunkIndex < kMaxChunks; ++chunkIndex )
                {
                    Entry* pChunk = _arrChunk[chunkIndex].exchange( nullptr, std::memory_order_acq_rel );
                    if ( pChunk != nullptr )
                        Memory::free( pChunk );
                }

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
            for ( uint32 shardIndex = kNumShards; shardIndex > 0; --shardIndex )
            {
                _arrShard[shardIndex - 1]._mutex.unlock();
            }
        }

        /** @brief 문자열 아레나에서 연속 공간을 받아 문자열을 복사합니다. */
        const value_type* allocateString( const value_type* pStr, const size_type length )
        {
            const size_t requiredChars = static_cast<size_t>( length ) + 1;
            const size_t requiredBytes = requiredChars * sizeof( value_type );

            // 64KB 를 넘는 큰 문자열은 따로 할당한다.
            if ( requiredBytes > kArenaBlockSize )
            {
                MemoryBlock largeBlock   = MemoryBlock::allocate( requiredBytes );
                value_type* pLargeBuffer = largeBlock.getAs<value_type>();
                std::char_traits<value_type>::copy( pLargeBuffer, pStr, length );
                pLargeBuffer[length] = static_cast<value_type>( 0 );
                _listLargeAllocation.push_back( std::move( largeBlock ) );
                return pLargeBuffer;
            }

            // 현재 블록의 공간이 모자라면 새 64KB 블록을 할당한다.
            if ( _pCurrentArenaBlock == nullptr || ( _arenaOffset + requiredChars ) * sizeof( value_type ) > kArenaBlockSize )
            {
                MemoryBlock arenaBlock = MemoryBlock::allocate( kArenaBlockSize );
                _pCurrentArenaBlock    = arenaBlock.getAs<value_type>();
                _listArenaBlock.push_back( std::move( arenaBlock ) );
                _arenaOffset = 0;
            }

            value_type* pDestination = _pCurrentArenaBlock + _arenaOffset;
            std::char_traits<value_type>::copy( pDestination, pStr, length );
            pDestination[length] = static_cast<value_type>( 0 );
            _arenaOffset += requiredChars;
            return pDestination;
        }

    private:
        /** @brief PredefinedNameType.xxx 의 이름들을 intern 합니다. */
        void createPredefinedNameTypes()
        {
            static_assert( std::is_same_v<T, utf8>, "hashed_string 은 UTF-8 하나다(쓰지 않던 UTF-16 판은 지웠다)" );
#define REGISTER_NAME( index, name ) basic_hashed_string<T, N> predefined_##name{ *this, #name };
#include "Core/Predefined/PredefinedNameType.xxx"
#undef REGISTER_NAME

            // 빈 이름(0번)의 글은 빈 글이다. 맵 키는 "None" 철자로 남아 읽기가 "None" 을 빈 이름으로 되돌리고, `c_str()` · `view()` 는
            // 분기 없이 빈 글을 낸다("None" 표시는 `toString` 이 맡는다).
            static constexpr value_type kEmptyText[1] = {};
            Entry&                      noneEntry     = _arrChunk[0].load( std::memory_order_relaxed )[static_cast<uint32>( PredefinedNameType::NameType_None )];
            noneEntry._pStr                           = kEmptyText;
            noneEntry._stringLength                   = 0;
        }
    };

    /** @brief 표시 엔트리 번호로 `InternedIndex` 를 만듭니다. */
    template <typename T, typename N>
    typename basic_hashed_string<T, N>::InternedIndex basic_hashed_string<T, N>::makeInterned( uint32 displayIndex ) noexcept
    {
        const auto* pEntry = findEntry( displayIndex );
        return InternedIndex{ ( pEntry != nullptr ) ? pEntry->_comparisonIndex : displayIndex, displayIndex };
    }

    /** @brief 엔트리를 락 없이 O(1) 로 찾습니다. 없는 인덱스면 nullptr 입니다. */
    template <typename T, typename N>
    const typename basic_hashed_string<T, N>::Entry* basic_hashed_string<T, N>::findEntry( uint32 entryIndex ) noexcept
    {
        auto&        info       = getAllocationInfo();
        const uint32 chunkIndex = entryIndex >> kChunkShift;
        const uint32 offset     = entryIndex & kChunkMask;
        if ( chunkIndex >= kMaxChunks )
            return nullptr;
        const auto* chunk = info._arrChunk[chunkIndex].load( std::memory_order_acquire );
        return ( chunk != nullptr ) ? &chunk[offset] : nullptr;
    }

    /** @brief 적은 철자의 길이를 락 없이 O(1) 로 반환합니다. */
    template <typename T, typename N>
    typename basic_hashed_string<T, N>::size_type basic_hashed_string<T, N>::size() const noexcept
    {
        const auto* pEntry = findEntry( _displayIndex );
        return ( pEntry != nullptr ) ? pEntry->_stringLength : 0;
    }

    /** @brief 적은 철자의 널 종료 C 문자열 포인터를 락 없이 O(1) 로 반환합니다. 테이블이 살아 있는 동안 유효하다. */
    template <typename T, typename N>
    const typename basic_hashed_string<T, N>::value_type* basic_hashed_string<T, N>::c_str() const noexcept
    {
        const auto* pEntry = findEntry( _displayIndex );
        return ( pEntry != nullptr ) ? pEntry->_pStr : nullptr;
    }

    /** @brief 적은 철자의 뷰를 락 없이 O(1) 로 반환합니다. `c_str()` · `size()` 를 따로 부르면 엔트리를 두 번 찾는다. */
    template <typename T, typename N>
    std::basic_string_view<typename basic_hashed_string<T, N>::value_type> basic_hashed_string<T, N>::view() const noexcept
    {
        const auto* pEntry = findEntry( _displayIndex );
        return ( pEntry != nullptr ) ? std::basic_string_view<value_type>{ pEntry->_pStr, pEntry->_stringLength } : std::basic_string_view<value_type>{};
    }

    /** @brief 이름의 FNV 해시 값(대소문자 무시라 철자가 달라도 같다)을 락 없이 O(1) 로 반환합니다. */
    template <typename T, typename N>
    typename basic_hashed_string<T, N>::hash_type basic_hashed_string<T, N>::getHash() const noexcept
    {
        const auto* pEntry = findEntry( _displayIndex );
        return ( pEntry != nullptr ) ? pEntry->_hash : 0;
    }

    template <typename T, typename N>
    basic_hashed_string<T, N> basic_hashed_string<T, N>::findInterned( std::basic_string_view<value_type> text ) noexcept
    {
        basic_hashed_string result;
        if ( text.empty() )
            return result;

        auto&           info       = getAllocationInfo();
        const hash_type hash       = computeHash( text );
        const uint32    shardIndex = ( hash ^ ( hash >> 16 ) ) % kNumShards;
        auto&           shard      = info._arrShard[shardIndex];
        StringKey       lookupKey{ hash, text.data(), static_cast<size_type>( text.size() ) };

        ScopedSharedLock<shared_mutex> readLock{ shard._mutex };
        // 그 철자가 있으면 그것을, 없고 이름만 있으면 이름의 첫 철자를 반환한다(철자를 새로 넣지 않고 찾기만 한다).
        const auto exactIter = shard._mapExactKeyToIndex.find( lookupKey );
        if ( exactIter != shard._mapExactKeyToIndex.end() )
        {
            const auto* pEntry      = findEntry( exactIter->second );
            result._comparisonIndex = ( pEntry != nullptr ) ? pEntry->_comparisonIndex : exactIter->second;
            result._displayIndex    = exactIter->second;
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

    /** @brief 전역 intern 테이블에서 인덱스를 찾거나 넣습니다. */
    template <typename T, typename N>
    typename basic_hashed_string<T, N>::InternedIndex basic_hashed_string<T, N>::helper( const T* str, const size_type length ) noexcept
    {
        if ( str == nullptr || length == 0 )
            return {};
        return helper( str, length, computeHash( { str, length } ) );
    }

    template <typename T, typename N>
    typename basic_hashed_string<T, N>::InternedIndex basic_hashed_string<T, N>::helper( const T* str, const size_type length, const hash_type hash ) noexcept
    {
        auto& info = getAllocationInfo();
        return helper_internal( info, str, length, hash );
    }

    /**
     * @brief 32개 샤드의 공유 락으로 빠르게 조회하고, 새 철자만 아레나에 적재해 청크에 등록합니다.
     * @details 철자 테이블에 있으면 그 철자의 엔트리와 그것이 속한 이름의 비교 엔트리를 반환한다. 없으면 엔트리를 하나 더한다.
     *          이름이 처음이면 그 엔트리가 비교 엔트리도 된다. 이름은 있고 철자만 새로우면 표시 엔트리만 더해 기존 비교 엔트리를 가리킨다
     *          (FName 에서 DisplayIndex 가 다른 철자를, ComparisonIndex 가 같은 이름을 가리키는 것과 같다).
     */
    template <typename T, typename N>
    typename basic_hashed_string<T, N>::InternedIndex basic_hashed_string<T, N>::helper_internal( AllocationInfo& info, const T* str,
                                                                                                  size_type length, const hash_type hash ) noexcept
    {
        if ( str == nullptr || length == 0 )
            return {};

        const uint32 shardIndex = ( hash ^ ( hash >> 16 ) ) % kNumShards;
        auto&        shard      = info._arrShard[shardIndex];
        StringKey    lookupKey{ hash, str, length };

        // 1단계: 샤드 공유 락으로 빠르게 조회한다(이미 등록된 철자는 대부분 여기서 끝난다).
        {
            ScopedSharedLock<shared_mutex> readLock{ shard._mutex };
            const auto                     iter = shard._mapExactKeyToIndex.find( lookupKey );
            if ( iter != shard._mapExactKeyToIndex.end() )
                return makeInterned( iter->second );
        }

        // 2단계: 새 철자를 등록한다. 샤드 배타 락과 전역 할당 락을 잡는다.
        UniqueLock<shared_mutex>                    writeLock{ shard._mutex };
        const HashedStringPool::ScopedPoolMemoryTag poolMemoryTag;

        // 다시 확인한다(double-check).
        const auto exactIter = shard._mapExactKeyToIndex.find( lookupKey );
        if ( exactIter != shard._mapExactKeyToIndex.end() )
            return makeInterned( exactIter->second );

        // 같은 이름(대소문자 무시)이 이미 있으면 이 철자는 그 이름의 표시 엔트리다.
        const auto   nameIter       = shard._mapKeyToIndex.find( lookupKey );
        const bool   bKnownName     = nameIter != shard._mapKeyToIndex.end();
        const uint32 knownNameIndex = bKnownName ? nameIter->second : 0;
        // "none" · "NONE" 도 빈 이름이다. 표시 엔트리를 더하면 그 철자가 `view()` 로 새어 경로 자리에 간다.
        if ( bKnownName && knownNameIndex == static_cast<uint32>( PredefinedNameType::NameType_None ) )
            return {};

        ScopedLock<mutex> allocLock{ info._globalAppendMutex };

        const uint32 newIndex = info._entryCount.load( std::memory_order_relaxed );
        if ( newIndex >= kMaxChunks * kChunkSize )
        {
            // 멈춘다 — None 을 돌려주면 그 뒤 모든 새 이름이 서로 같아져 조용히 틀린다(감사 C-17, 언리얼 FName 도 넘치면 치명 오류)
            reportFatalError( "hashed_string pool capacity (%# entries) exceeded - every new name would collapse to None", kMaxChunks * kChunkSize );
        }

        const uint32 chunkIndex = newIndex >> kChunkShift;
        const uint32 offset     = newIndex & kChunkMask;

        auto* chunk = info._arrChunk[chunkIndex].load( std::memory_order_relaxed );
        if ( chunk == nullptr )
        {
            constexpr size_t chunkSize = sizeof( typename AllocationInfo::Entry ) * kChunkSize;
            chunk                      = static_cast<typename AllocationInfo::Entry*>( Memory::allocate( chunkSize ) );
            Memory::set( chunk, 0, chunkSize );
            info._arrChunk[chunkIndex].store( chunk, std::memory_order_release );
        }

        const value_type* internedString = info.allocateString( str, length );
        const uint32      nameIndex      = bKnownName ? knownNameIndex : newIndex;
        chunk[offset]._pStr              = internedString;
        chunk[offset]._stringLength      = length;
        chunk[offset]._hash              = hash;
        chunk[offset]._comparisonIndex   = nameIndex;

        info._entryCount.store( newIndex + 1, std::memory_order_release );

        StringKey internedKey{ hash, internedString, length };
        shard._mapExactKeyToIndex.emplace( internedKey, newIndex );
        if ( bKnownName == false )
            shard._mapKeyToIndex.emplace( internedKey, newIndex );

        return InternedIndex{ nameIndex, newIndex };
    }

    /** @brief 대소문자를 무시한 사전순 비교 함수 객체입니다(FName 의 `FNameLexicalLess`). */
    struct HashedStringLexicalLess
    {
        bool operator()( const hashed_string& lhs, const hashed_string& rhs ) const noexcept { return lhs.lexicalLess( rhs ); }
    };
} // namespace sw

namespace sw
{
    /** @brief 비교 인덱스 순 비교 함수 객체입니다(FName 의 `FNameFastLess`). 순서에 의미가 없고 실행마다 다릅니다. */
    struct HashedStringFastLess
    {
        bool operator()( const hashed_string& lhs, const hashed_string& rhs ) const noexcept { return lhs.fastLess( rhs ); }
    };
} // namespace sw

namespace std
{
    template <typename T, typename N>
    /** @brief intern 해시를 std::unordered_map 키로 쓸 수 있게 하는 특수화입니다. */
    struct hash<sw::basic_hashed_string<T, N>>
    {
        /** @brief intern 해시 값을 size_t 로 반환합니다. */
        size_t operator()( const sw::basic_hashed_string<T, N>& key ) const noexcept { return key.getHash(); }
    };

    template <typename T, typename N>
    /** @brief intern 인덱스가 같으면 같은 이름으로 보는 std::equal_to 특수화입니다. */
    struct equal_to<sw::basic_hashed_string<T, N>>
    {
        /** @brief 인덱스가 같으면 true 를 반환합니다. */
        bool operator()( const sw::basic_hashed_string<T, N>& lhs, const sw::basic_hashed_string<T, N>& rhs ) const noexcept { return lhs.getIndex() == rhs.getIndex(); }
    };
} // namespace std
