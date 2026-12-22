/**
 * @file hashed_string.h
 * @brief 해시 기반 intern 문자열(hashed_string)과 미리 정의된 이름의 열거형입니다.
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
// 열거자 값(줄 순서)이 곧 intern 인덱스다. 미리 정의된 이름은 빈 테이블에 줄 순서대로 적재되고, hashed_string 은 이 값을 그대로 인덱스로 캐스팅한다.
#define REGISTER_NAME( name ) NameType_##name,
#include "Core/String/Name/PredefinedNameType.xxx"

#undef REGISTER_NAME
        Count
    };
} // namespace sw

namespace sw
{
    /** @brief intern 표(청크 · 문자열 아레나 · 샤드 맵)입니다. 정의는 `HashedStringPoolStorage.h`(언리얼 FNamePool 자리). */
    class HashedStringPoolStorage;

    // 이름 비교의 대소문자는 `TextCase`(CharUtil.h)다. 기본 비교(`==`)는 `IgnoreCase` 이고 FName 의 ENameCase 자리다.
    // ------------------------------------------------------------------------------
    // 1) hashed_string. 비교 인덱스와 표시 인덱스를 가지며, 같음은 비교 인덱스의 정수 비교다(FName).
    // ------------------------------------------------------------------------------
    /**
     * @class hashed_string
     * @brief intern 테이블 인덱스로 O(1) 정수 비교를 하는 불변 문자열입니다. 같음은 대소문자를 무시하고, 표시는 적은 철자 그대로입니다.
     * @details 글자는 UTF-8, 길이 · 해시는 32 비트 하나뿐이라 템플릿이 아니다. intern 표(`HashedStringPoolStorage`)와 몸통은 hashed_string.cpp 에 있고,
     *          표를 직접 세우는 곳(테스트)만 `HashedStringPoolStorage.h` 를 include 한다.
     */
    class SW_API hashed_string
    {
        friend class HashedStringPoolStorage;

        using value_type = utf8;
        using size_type  = uint32;
        using hash_type  = uint32;

    public:
        static constexpr uint32 kChunkShift     = 10;                  /**< 청크 크기의 비트 시프트(1024 = 2^10) */
        static constexpr uint32 kChunkSize      = 1u << kChunkShift;   /**< 청크 하나의 엔트리 수(1024) */
        static constexpr uint32 kChunkMask      = kChunkSize - 1u;     /**< 청크 안 오프셋 마스크 */
        static constexpr uint32 kMaxChunks      = 1024;                /**< 최대 청크 수(총 1,048,576개). 65,536개 정도면 파일 하나가 채울 수 있다 */
        static constexpr uint32 kNumShards      = 32;                  /**< 해시로 나눈 락 샤드 수 */
        static constexpr size_t kArenaBlockSize = size_t{ 64 } * 1024; /**< 문자열 아레나 블록 크기(64KB) */

        /** @brief NameType_None 인덱스인 빈 이름으로 둡니다. */
        hashed_string() noexcept
            : _comparisonIndex{ static_cast<uint32>( PredefinedNameType::NameType_None ) }
            , _displayIndex{ static_cast<uint32>( PredefinedNameType::NameType_None ) } {}

        /** @brief 미리 정의된 이름 타입으로 바로 만듭니다(O(1)). */
        explicit hashed_string( PredefinedNameType type ) noexcept
            : _comparisonIndex{ static_cast<uint32>( type ) }
            , _displayIndex{ static_cast<uint32>( type ) } {}

        /** @brief 문자열을 length 만큼 intern 하고 그 인덱스를 가집니다. */
        hashed_string( const value_type* pStr, const size_type length ) noexcept
            : hashed_string{ intern( pStr, length ) } {}

        /** @brief string_view 를 intern 하고 그 인덱스를 가집니다. */
        explicit hashed_string( const std::basic_string_view<value_type> sv ) noexcept
            : hashed_string{ intern( sv.data(), static_cast<size_type>( sv.size() ) ) } {}

        /** @brief 배열 버퍼를 intern 하고 그 인덱스를 가집니다. */
        template <size_t U>
        explicit hashed_string( const array<value_type, U>& scopedString ) noexcept
            : hashed_string{ intern( scopedString.data() ) } {}

        /**
         * @brief 리터럴 배열을 intern 하고 그 인덱스를 가집니다. 암시적 변환이라 `isActionDown( "Jump" )` 처럼 쓸 수 있습니다.
         * @details 리터럴은 컴파일 타임에 정해진 유한 집합이라 intern 이 계속 늘어날 수 없다. 포인터, `string_view`, `string` 에서의 변환은 그대로 explicit 이다.
         *          동적 텍스트를 이름으로 올리는 곳은 눈에 보여야 하기 때문이다(StringTable 처럼 조회만 하려는 텍스트를 intern 하면 그것이 곧 누수다).
         *          같은 이름의 함수에 `string_view` 오버로드와 `hashed_string` 오버로드를 둘 다 두면 리터럴 호출이 모호해지므로 그런 쌍은 두지 않는다
         *          (InputMap 의 쌍 37개를 이 규칙으로 제거했다).
         */
        template <size_type U>
        hashed_string( const value_type ( &str )[U] ) noexcept
            : hashed_string{ intern( str ) } {}

        /** @brief 널 종료 문자열을 intern 하고 그 인덱스를 가집니다. */
        explicit hashed_string( const value_type* pStr ) noexcept
            : hashed_string{ intern( pStr ) } {}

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
        static hashed_string findInterned( std::basic_string_view<value_type> text ) noexcept;

        /**
         * @brief 비어 있는지 반환합니다. 비교 인덱스만 봅니다.
         * @details 길이 0 인 엔트리는 None 하나다 — 빈 글 · "none" 철자는 intern 이 None 을 돌려주고(`internInStorage`) 엔트리를 더하지 않는다. 그래서 표를 읽지 않는다.
         */
        bool empty() const noexcept { return _comparisonIndex == static_cast<uint32>( PredefinedNameType::NameType_None ); }

        /** @brief 비교 인덱스를 반환합니다. 대소문자를 무시한 이름의 번호이며(FName 의 ComparisonIndex), 같은 이름이면 철자가 달라도 같습니다. */
        uint32 getIndex() const noexcept { return _comparisonIndex; }

        /** @brief 같은 이름인지 확인합니다(FName 의 `IsEqual`). 기본은 `==` 와 같이 대소문자를 무시하고, `Exact` 면 철자까지 봅니다. */
        bool isEqual( const hashed_string& other, TextCase textCase = TextCase::IgnoreCase ) const noexcept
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
        bool lexicalLess( const hashed_string& other ) const noexcept
        {
            return _comparisonIndex != other._comparisonIndex && StringUtil::compare( view(), other.view(), TextCase::IgnoreCase ) < 0;
        }

        /** @brief 비교 인덱스 순으로 앞인지 확인합니다(FName 의 `FastLess`). 빠르지만 순서에 의미가 없고 실행마다 다르므로 찾기용 정렬에만 씁니다. */
        bool fastLess( const hashed_string& other ) const noexcept { return _comparisonIndex < other._comparisonIndex; }

        /** @brief 지정한 미리 정의된 이름 타입인지 확인합니다. */
        bool isPredefinedType( PredefinedNameType type ) const noexcept
        {
            return _comparisonIndex == static_cast<uint32>( type );
        }

    private:
        static constexpr value_type kNoneText[] = "None"; ///< 빈 이름의 표시 글(`toString`)이자 빈 이름으로 읽히는 철자입니다

        /** @brief intern 한 이름의 두 인덱스입니다. */
        struct InternedIndex
        {
            uint32 _comparisonIndex{ static_cast<uint32>( PredefinedNameType::NameType_None ) };
            uint32 _displayIndex{ static_cast<uint32>( PredefinedNameType::NameType_None ) };
        };

        /** @brief intern 결과로 만듭니다. */
        explicit hashed_string( const InternedIndex& interned ) noexcept
            : _comparisonIndex{ interned._comparisonIndex }
            , _displayIndex{ interned._displayIndex } {}

        /**
         * @brief 널 종료 문자열의 intern 인덱스를 구합니다. 길이와 해시를 부르는 자리에서 구한다.
         * @details 리터럴 생성(`hashed_string( "Jump" )`)이 이 길을 탄다. 글이 보이는 인라인 문맥이라 컴파일러가 길이 · FNV 해시를 상수로 접을 수 있다.
         *          intern 몸통(`internInStorage`)은 커서 인라인되지 않으므로 해시를 그 안에서 구하면 접지 못한다.
         */
        SW_INLINE static InternedIndex intern( const value_type* pStr ) noexcept
        {
            if ( pStr == nullptr )
                return {};
            const size_type length = static_cast<size_type>( std::char_traits<value_type>::length( pStr ) );
            if ( length == 0 )
                return {};
            return intern( pStr, length, computeHash( { pStr, length } ) );
        }

        /** @brief 전역 intern 테이블에서 인덱스를 찾거나 넣습니다. */
        static InternedIndex intern( const value_type* pStr, size_type length ) noexcept;

        /** @brief 해시 @p hash(`computeHash` 의 값)를 이미 구한 글로 전역 intern 테이블에서 인덱스를 찾거나 넣습니다. */
        static InternedIndex intern( const value_type* pStr, size_type length, hash_type hash ) noexcept;

        /** @brief 지정한 intern 테이블에 넣고 그 인덱스를 가집니다(미리 정의된 이름용). */
        hashed_string( HashedStringPoolStorage& storage, const value_type* pStr ) noexcept
            : hashed_string{ internInStorage( storage, pStr, StringUtil::strlen( pStr ), computeHash( pStr ) ) } {}

        /**
         * @brief @p storage 표에서 찾거나 사본을 넣어 인덱스를 반환합니다. 새 철자면 표시 엔트리를 더하고, 새 이름이면 그 엔트리가 비교 엔트리도 됩니다.
         * @param hash @p pStr 의 `computeHash` 값입니다(부르는 쪽이 구한다).
         */
        static InternedIndex internInStorage( HashedStringPoolStorage& storage, const value_type* pStr, size_type length, hash_type hash ) noexcept;

        /** @brief 이미 든 철자 엔트리 @p displayIndex 의 두 인덱스입니다. */
        static InternedIndex makeFoundIndex( const HashedStringPoolStorage& storage, uint32 displayIndex ) noexcept;

    private:
        uint32 _comparisonIndex; ///< 대소문자를 무시한 이름의 엔트리(같음 비교, 해시, 미리 정의된 이름에 쓴다).
        uint32 _displayIndex;    ///< 적은 철자의 엔트리(`c_str()` 과 `size()` 에 쓴다).
    };
} // namespace sw

namespace sw
{
    /** @brief 같은 이름인지 비교합니다. 비교 인덱스를 정수로 비교하므로 대소문자를 무시합니다. 철자까지 비교하려면 `isEqual( other, TextCase::Exact )` 를 씁니다. */
    inline bool operator==( const hashed_string& lhs, const hashed_string& rhs ) noexcept
    {
        return lhs.getIndex() == rhs.getIndex();
    }

    /** @brief 다른 이름인지 비교합니다. */
    inline bool operator!=( const hashed_string& lhs, const hashed_string& rhs ) noexcept
    {
        return lhs.getIndex() != rhs.getIndex();
    }

    // 순서 연산자(<, <=, >, >=)는 두지 않는다. FName 처럼 용도에 맞게 고른다. 사람이 보는 순서는 `HashedStringLexicalLess`, 찾기용은 `HashedStringFastLess` 를 쓴다.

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

        /**
         * @brief 코드가 아는 이름(`TagRegistry::requireNative`)을 풀어 둔 값을 풀 안에 쥡니다. 종류 @p domainKey 의 표마다 칸 `kNativeNameSlotCount` 개(이름 해시 % 칸 수)이고, 풀이 비면 함께 비어 수명이 표와 같다.
         * @details 읽기는 잠금이 없다(seqlock). 칸은 이름을 가리지 않으므로 읽는 쪽이 돌려받은 글자를 자기 이름과 대조해야 한다(`DeclaredNameRegistry::findNative`).
         *          칸이 같은 두 이름은 서로 밀어내며 느려질 뿐 틀린 값을 내지 않는다. 쓰기는 캐시라 겹치면 버리고, 표 잠금(공유)을 쥔 채 부른다 — `clearNativeNames` 는 표 잠금(독점) 안에서 불러
         *          비운 뒤 낡은 값이 늦게 써지는 길이 없다.
         */
        static constexpr size_t kNativeNameSlotCount = 128;
        /** @brief 종류 @p domainKey 의 칸 @p hash 에 든 값이 있으면 true 이고 @p outID · @p outpName 을 채웁니다. 풀이 서지 않았으면 false 입니다. */
        [[nodiscard]] static bool tryReadNativeName( uint32 domainKey, uint32 hash, uint64& outID, const utf8*& outpName ) noexcept;
        /** @brief 종류 @p domainKey 의 칸 @p hash 에 풀어 낸 값을 둡니다(다른 스레드가 쓰는 중이면 버린다). */
        static void cacheNativeName( uint32 domainKey, uint32 hash, uint64 id, const utf8* pName ) noexcept;
        /** @brief 종류 @p domainKey 의 칸을 모두 비웁니다(선언을 뺄 때 — 뺀 이름을 든 칸이 남지 않게). */
        static void clearNativeNames( uint32 domainKey ) noexcept;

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

        /**
         * @brief 풀의 블록(청크, 문자열 아레나, 샤드 맵)을 세는 할당 태그입니다. 새 이름을 넣는 느린 경로와 저장소를 만드는 곳이 `ScopedMemoryTag{ kPoolMemoryTag }` 로 잡는다.
         * @details 풀의 블록은 이름을 처음 넣은 하위 시스템의 것이 아니다. 둘러싼 스코프의 태그로 세면 같은 메모리가 "누가 먼저 넣었나"에 따라 태그를 옮겨 다닌다.
         */
        static constexpr MemoryTag kPoolMemoryTag = MemoryTag::EngineMisc;

    private:
        friend class hashed_string;
        friend struct HashedStringTestAccess; ///< 테스트만 `s_pInstance` 의 번호 이름 몫(`_numberedNameCount`)을 직접 읽는다

        /** @brief 전역 intern 표입니다. 풀이 서기 전이면 멈춥니다. */
        static HashedStringPoolStorage& getPoolStorage() noexcept;

        static HashedStringPoolStorage* s_pInstance; ///< 서 있는 풀(`initialize` ~ `shutdown`). 없으면 nullptr
    };

    using NameHash = decltype( hashed_string::computeHash( {} ) ); ///< 이름 해시 형식(`hashed_string::hash_type` 은 비공개라 반환 형식으로 받는다). 미리 구한 해시로 찾는 표의 키다

    /**
     * @brief 글자 리터럴 이름과 컴파일 때 구한 이름 해시입니다. 형식이 붙은 이름 키(`BlackboardKey` · `AnimationParameterKey`)가 상속해 생성자를 물려받는다.
     * @details 쓰는 쪽은 `static constexpr` 상수로 한 번 선언하고, 찾을 때 이름을 intern 하지 않는다(`hashed_string::computeHash` 와 `getHash` 는 같은 값이다).
     *          리터럴만 받으므로 `_pName` 은 프로그램 내내 산다. 언리얼 `FName` 상수 · 유니티 `Animator.StringToHash` 로 미리 구한 id 자리다.
     */
    struct HashedNameLiteral
    {
        const utf8* _pName;
        NameHash    _hash;

        template <size_t N>
        constexpr HashedNameLiteral( const utf8 ( &name )[N] ) noexcept
            : _pName{ name }
            , _hash{ hashed_string::computeHash( std::basic_string_view<utf8>{ name, N - 1 } ) }
        {
        }
    };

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
    /** @brief intern 해시를 std::unordered_map 키로 쓸 수 있게 하는 특수화입니다. */
    template <>
    struct hash<sw::hashed_string>
    {
        /** @brief intern 해시 값을 size_t 로 반환합니다. */
        size_t operator()( const sw::hashed_string& key ) const noexcept { return key.getHash(); }
    };

    /** @brief intern 인덱스가 같으면 같은 이름으로 보는 std::equal_to 특수화입니다. */
    template <>
    struct equal_to<sw::hashed_string>
    {
        /** @brief 인덱스가 같으면 true 를 반환합니다. */
        bool operator()( const sw::hashed_string& lhs, const sw::hashed_string& rhs ) const noexcept { return lhs.getIndex() == rhs.getIndex(); }
    };
} // namespace std
