/**
 * @file JSONDocument.h
 * @brief 리플렉션 없이 JSON 을 파싱하고 탐색합니다. 콘텐츠 테이블, 맵, 툴에서 씁니다.
 * @note 리플렉션 객체 그래프는 JSONSerializer 를 사용합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/ReadResult.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/EngineFwd.h"

namespace sw
{
    class AssetReadOrigin;
    class SecretText;
    struct float3;

    /**
     * @enum JSONType
     * @brief JSON 값의 종류입니다.
     */
    enum class JSONType : uint8
    {
        Null = 0,
        Bool,
        Number,
        String,
        Array,
        Object,
    };

    /**
     * @class JSONValue
     * @brief JSONDocument 안의 가벼운 핸들입니다. clear 나 destroy 이후에는 무효가 됩니다.
     * @warning 같은 부모에 항목을 추가하면 앞서 받은 핸들이 무효가 됩니다. 이 핸들은 문서 안의
     *          노드를 가리키는 빌린 포인터이고, 객체도 배열도 연속 저장(`std::vector`)이라
     *          `set( 새 키 )` 나 `pushBack()` 이 재할당을 일으키면 그 부모에서 앞서 꺼낸 핸들이
     *          해제된 메모리를 가리킵니다. 안전한 쓰기 순서는 **하나를 받아 다 채운 뒤 다음 것을
     *          받는 것**입니다. 형제 핸들을 여럿 보관해 번갈아 쓰지 마십시오. 읽기(`get`/`at`)만
     *          하는 동안에는 문서가 변하지 않으므로 여러 핸들을 보관해도 됩니다.
     */
    class SW_API JSONValue
    {
    public:
        /** @brief 빈(무효) 값 핸들을 만듭니다. */
        JSONValue() = default;

        /** @brief 값이 유효하면 true 입니다. */
        bool isValid() const { return _pValue != nullptr; }
        /** @brief isValid() 와 같습니다. */
        explicit operator bool() const { return isValid(); }

        // ------------------------------------------------------------------------------
        // 1) 읽기: 타입, 스칼라, 객체와 배열
        // ------------------------------------------------------------------------------
        /** @brief JSON 타입을 반환합니다. 무효이면 Null 입니다. */
        JSONType getType() const;
        /** @brief 객체이면 true 입니다. */
        bool isObject() const { return getType() == JSONType::Object; }
        /** @brief 배열이면 true 입니다. */
        bool isArray() const { return getType() == JSONType::Array; }
        /** @brief 문자열이면 true 입니다. */
        bool isString() const { return getType() == JSONType::String; }
        /** @brief 숫자이면 true 입니다. */
        bool isNumber() const { return getType() == JSONType::Number; }
        /** @brief 불리언이면 true 입니다. */
        bool isBool() const { return getType() == JSONType::Bool; }
        /** @brief null 이면 true 입니다. */
        bool isNull() const { return getType() == JSONType::Null; }
        /** @brief 정수로 적은 숫자이면 true 입니다(`3` 은 참, `3.0` · `3e0` 은 거짓). 크기는 보지 않는다(범위는 읽는 칸이 본다). 값을 로그에 남기지 않는다. */
        bool isInteger() const;

        /** @brief 문자열 내용을 반환합니다. 문자열이 아니면 스칼라를 dump 한 값(따옴표 없음)을 반환합니다. */
        string asString() const;
        /**
         * @brief 멤버 @p key 의 글을 중간 사본 없이 @p outSecret 에 옮깁니다. 비어 있지 않은 글이면 true 입니다.
         * @details 비밀(서비스 계정 키)을 `asString` 으로 꺼내면 지우지 않는 `string` 사본이 남는다. 문서 쪽 원본은 `JSONDocument::secureZero` 로 지운다.
         */
        [[nodiscard]] bool readSecret( string_view key, SecretText& outSecret ) const;
        /** @brief 이 값 자체(배열 원소 · 구조체 칸)의 글을 `readSecret( key, … )` 규칙으로 옮깁니다. 가린 글(`kSecretRedactedText`)은 값이 아니라 false 입니다. */
        [[nodiscard]] bool readSecret( SecretText& outSecret ) const;
        /**
         * @brief 칸 형식 @p fieldTypeName 이 `SecretText` 면 이 값을 칸 @p pField 에 `readSecret` 규칙으로 옮기고 그 결과를 돌려줍니다. 비밀 글 칸이 아니면 빈 값입니다.
         * @details 리플렉션 칸을 읽는 길(`JSONFields` · `JSONSerializer`)이 비밀 글 칸을 가르는 곳은 여기 하나다. 글 처리기는 가린 글만 알아 늘 실패하고, `asString` 은 지우지 않는 사본을 남긴다.
         */
        [[nodiscard]] optional<bool> readSecretField( const hashed_string& fieldTypeName, void* pField ) const;
        /**
         * @brief 이 값 자체(배열 원소처럼 키가 없는 값)를 타입 T 로 읽습니다. 무효 · null 이면 nullopt, 타입이 다르면(정수 칸의 실수 · 범위 밖 포함)
         *        값을 적어 오류를 남기고 nullopt 입니다.
         * @details 폴백을 받던 `asInt( fallback )` · `asFloat( fallback )` · `asBool( fallback )` 를 대신한다(데이터 주도 계획 D9). 없음을 어떻게 다룰지는
         *          부르는 쪽이 정한다. 타입으로 가지를 칠 때는 `isNumber()` 같은 검사를 먼저 쓴다. T 는 `readMember` 와 같다.
         *          `optional<bool>` 은 조건식에서 "값이 있다"로 읽히므로 `if ( value.read<bool>() )` 로 쓰지 말고 `== true` 로 비교한다.
         */
        template <typename T>
        [[nodiscard]] optional<T> read() const
        {
            static_assert( kIsReadableValue<T>, "JSONValue::read: int32 / uint32 / int64 / uint64 / float32 / float64 / bool / string only" );
            T value{};
            return readNode( string_view{}, value ) == ReadResult::Read ? optional<T>{ value } : nullopt;
        }

        /** @brief 객체 멤버 수 또는 배열 원소 수를 반환합니다. */
        size_t size() const;
        /** @brief 객체 멤버 이름을 삽입 순으로 반환합니다. */
        vector<string> getMemberNames() const;
        /**
         * @brief 코드의 키 @p key 와 같은 이름(`matchesKey`)의 멤버를 찾습니다. 없으면 무효 핸들을 반환합니다.
         * @details 엔진 데이터 문서는 키의 대소문자를 무시하고(XML 이름과 한 규칙) 대소문자만 다른 키는 받되 철자 쌍마다 한 번 경고한다. 외부 형식 문서는 철자 그대로 찾는다.
         */
        JSONValue get( string_view key ) const;
        /**
         * @brief 이 값이 든 문서의 키 규칙(`JSONDocument( TextCase )`)으로 적힌 키 @p written 이 코드의 키 @p key 인지입니다.
         * @details `getMemberNames` 로 훑으며 키를 견주는 쪽(모르는 키 검사)이 `==` 대신 이것을 써야 `get` 과 규칙이 갈리지 않는다.
         */
        [[nodiscard]] bool matchesKey( string_view written, string_view key ) const;
        /** @brief 객체에 키가 있으면 true 입니다. */
        bool has( string_view key ) const;
        /**
         * @brief 이 객체 안의 이름 붙은 배열을 돌며 객체 원소만 넘겨줍니다.
         * @param pArrayName 배열 멤버 이름("nodes", "links" 등). 없거나 배열이 아니면 아무것도 하지 않습니다.
         * @param visit `(const JSONValue& element, size_t index)` 를 받는 호출 가능 객체입니다.
         * @details 손으로 읽는 JSON 에셋이 함께 쓴다. 배열을 얻고, 배열인지 묻고, 개수를 세고, 원소가 객체가 아니면
         *          건너뛰는 일을 한 곳에 모았다. `isObject` 검사를 빠뜨리면 망가진 파일 하나로 그 에셋이 통째로 깨지므로, 검사를
         *          여기 한 번만 둔다.
         * @note 인덱스를 함께 넘기는 이유는 id 가 없는 원소에 순번을 기본값으로 쓰는 에셋이 있기 때문입니다.
         */
        template <typename VisitFn>
        void forEachObjectInArray( const utf8* pArrayName, VisitFn&& visit ) const;
        /**
         * @brief 점으로 이은 경로(`response.params.status`)의 값을 글로 읽습니다. 글이나 수면 그 글이고, 경로가 끊기거나 다른 형식이면 false 이고 @p outText 는 그대로입니다.
         * @details 외부 공급자 응답(로그인 프로필 · 영수증)이 경로를 설정으로 받는다 — 공급자마다 같은 걸음을 손으로 적었다.
         */
        [[nodiscard]] bool findPathText( string_view dottedPath, string& outText ) const;
        /** @brief 배열 원소를 반환합니다. 범위 밖이면 무효 핸들을 반환합니다. */
        JSONValue at( size_t index ) const;
        /**
         * @brief 이 배열의 @p offset 번째부터 숫자 @p count 개를 @p pOutValue 에 읽습니다(벡터 · 점처럼 숫자 N 개를 펼쳐 둔 배열용).
         * @return 배열이 아니거나 범위를 넘거나 숫자가 아닌 칸이 있으면 false 입니다(0 으로 두지 않는다). 숫자가 아닌 칸은 `read` 처럼 값을 적어 오류를 남기며,
         *         false 일 때 @p pOutValue 의 내용은 정해지지 않습니다.
         */
        [[nodiscard]] bool readFloats( size_t offset, float32* pOutValue, size_t count ) const;
        /**
         * @brief 이 배열의 @p offset 번째부터 숫자 셋을 `float3` 로 읽습니다(`readFloats` 와 같은 규칙). 실패하면 @p outValue 는 그대로입니다.
         */
        [[nodiscard]] bool readFloat3( size_t offset, float3& outValue ) const;

        /**
         * @brief 객체 멤버 @p key 를 타입 T 로 읽어 @p inoutValue 에 넣습니다. 읽지 못하면 @p inoutValue 는 그대로입니다.
         * @details 없으면(또는 null) @p requirement 가 정한다. `Optional` 은 true(기본값은 부르는 쪽이 넣어 둔 값이고 폴백 인자를 받지 않는다),
         *          `Required` 는 키와 함께 `JSON.MissingRequired` 오류와 false 다. 타입이 다르면(정수 칸의 실수 · 범위 밖 포함) 오류와 false 다.
         *          XML 의 `XMLReadUtil::readAttribute` 와 같은 규칙이다. T 는 int32 · uint32 · int64 · uint64 · float32 · float64 · bool · string · Duration(키의 단위 접미로 읽는다) 입니다.
         */
        template <typename T>
        [[nodiscard]] bool readMember( string_view key, Requirement requirement, T& inoutValue ) const
        {
            static_assert( kIsReadableMember<T>, "JSONValue::readMember: int32 / uint32 / int64 / uint64 / float32 / float64 / bool / string / Duration only" );
            T                value{};
            const ReadResult read = parseMember( key, value );
            if ( read == ReadResult::Read )
                inoutValue = value;
            if ( read == ReadResult::Missing && requirement == Requirement::Required )
            {
                reportMissing( key );
                return false;
            }
            return read != ReadResult::Invalid;
        }

        /**
         * @brief 이 서브트리를 JSON 문자열로 직렬화합니다. indent 가 음수이면 한 줄로 만듭니다.
         * @return 키 · 문자열에 잘못된 UTF-8 바이트가 있으면(`setString` 은 바이트를 검사하지 않는다) `InvalidArgument` 오류입니다. 바이트를 몰래 바꾸지 않습니다.
         */
        [[nodiscard]] expected<string> dump( int32 indent = -1 ) const;
        /**
         * @brief 한 줄 글입니다. 실패하지 않습니다 — 잘못된 UTF-8 은 U+FFFD 로 바꿉니다(`JSONWriter` 와 같은 규칙).
         * @details 바꿔 써도 되는 곳(로그 · 오류 세부 · 구조화 로그 줄 · 텔레메트리)만 쓴다. 다시 읽어 값으로 쓰는 저장 · 전송은 `dump` 다.
         */
        string describe() const;
        /** @brief 다른 핸들의 값을 이 노드에 복사합니다. */
        void assignFrom( const JSONValue& other ) const;

        // ------------------------------------------------------------------------------
        // 2) 쓰기: 문서는 호출자가 소유한다
        // ------------------------------------------------------------------------------
        /** @brief null 로 만듭니다. */
        void setNull() const;
        /** @brief 불리언으로 만듭니다. */
        void setBool( bool value ) const;
        /** @brief 정수로 만듭니다. */
        void setInt( int64 value ) const;
        /** @brief 부호 없는 정수로 만듭니다. */
        void setUint( uint64 value ) const;
        /** @brief 실수로 만듭니다. */
        void setFloat( float64 value ) const;
        /** @brief 문자열로 만듭니다. */
        void setString( string_view value ) const;
        /** @brief 빈 객체로 만듭니다. */
        void setObject() const;
        /** @brief 빈 배열로 만듭니다. */
        void setArray() const;

        /**
         * @brief 객체 멤버를 만들거나 기존 키를 반환합니다.
         * @details 키는 `get` 과 같은 규칙으로 찾는다. 대소문자만 다른 기존 키는 같은 멤버이고, 그 이름을 @p key 철자로 고친다(쓰기는 코드의 철자로 한다).
         */
        JSONValue set( string_view key ) const;
        /** @brief 배열 끝에 null 원소를 붙이고 반환합니다. */
        JSONValue pushBack() const;

    private:
        friend class JSONDocument;
        /** @brief `read` 가 받는 값 형식입니다. 몸통은 JSONDocument.cpp 에 있고 이 형식마다 명시적으로 인스턴스화한다(헤더 끝 `extern template`). */
        template <typename T>
        static constexpr bool kIsReadableValue = std::is_same_v<T, int32> || std::is_same_v<T, uint32> || std::is_same_v<T, int64> || std::is_same_v<T, uint64> ||
                                                 std::is_same_v<T, float32> || std::is_same_v<T, float64> || std::is_same_v<T, bool> || std::is_same_v<T, string>;
        /** @brief `readMember` 가 받는 값 형식입니다. `kIsReadableValue` 에 Duration 을 더한다. */
        template <typename T>
        static constexpr bool kIsReadableMember = kIsReadableValue<T> || std::is_same_v<T, Duration>;
        /**
         * @brief 멤버 @p key 를 @p outValue 형식으로 읽습니다.
         * @details Duration 은 수를 @p key 의 단위 접미(…Seconds · …Ms)로 읽는다(`Duration::parseKeyUnit`). 접미가 없거나 int64 나노초를 넘으면 `JSON.DurationOutOfRange` 오류와 Invalid 입니다.
         */
        template <typename T>
        ReadResult parseMember( string_view key, T& outValue ) const;
        /** @brief 이 노드를 @p outValue 형식으로 읽습니다(`read` · `parseMember` 의 몸통). @p key 는 오류 글에만 씁니다(자기 자신이면 빈 글). */
        template <typename T>
        ReadResult readNode( string_view key, T& outValue ) const;
        /** @brief 필수 멤버가 없다고 오류로 남깁니다. */
        void reportMissing( string_view key ) const;
        /** @brief 내부 JSON 노드 포인터와 문서의 키 규칙으로 핸들을 만듭니다. 자식 핸들은 부모의 규칙을 물려받는다. */
        JSONValue( void* pValue, TextCase keyCase )
            : _pValue{ pValue }
            , _keyCase{ keyCase } {}

    private:
        void*    _pValue{ nullptr };
        TextCase _keyCase{ TextCase::IgnoreCase }; /**< 문서의 키 규칙(`JSONDocument( TextCase )`) */
    };

    // `JSONValue::kIsReadableValue` · `kIsReadableMember` 형식마다 JSONDocument.cpp 가 인스턴스화한다. 다른 모듈은 인라인 `read` · `readMember` 를 거쳐 DLL 너머의 이것을 부른다.
    extern template SW_API_EXTERN_TEMPLATE ReadResult JSONValue::readNode<int32>( string_view, int32& ) const;
    extern template SW_API_EXTERN_TEMPLATE ReadResult JSONValue::readNode<uint32>( string_view, uint32& ) const;
    extern template SW_API_EXTERN_TEMPLATE ReadResult JSONValue::readNode<int64>( string_view, int64& ) const;
    extern template SW_API_EXTERN_TEMPLATE ReadResult JSONValue::readNode<uint64>( string_view, uint64& ) const;
    extern template SW_API_EXTERN_TEMPLATE ReadResult JSONValue::readNode<float32>( string_view, float32& ) const;
    extern template SW_API_EXTERN_TEMPLATE ReadResult JSONValue::readNode<float64>( string_view, float64& ) const;
    extern template SW_API_EXTERN_TEMPLATE ReadResult JSONValue::readNode<bool>( string_view, bool& ) const;
    extern template SW_API_EXTERN_TEMPLATE ReadResult JSONValue::readNode<string>( string_view, string& ) const;
    extern template SW_API_EXTERN_TEMPLATE ReadResult JSONValue::parseMember<int32>( string_view, int32& ) const;
    extern template SW_API_EXTERN_TEMPLATE ReadResult JSONValue::parseMember<uint32>( string_view, uint32& ) const;
    extern template SW_API_EXTERN_TEMPLATE ReadResult JSONValue::parseMember<int64>( string_view, int64& ) const;
    extern template SW_API_EXTERN_TEMPLATE ReadResult JSONValue::parseMember<uint64>( string_view, uint64& ) const;
    extern template SW_API_EXTERN_TEMPLATE ReadResult JSONValue::parseMember<float32>( string_view, float32& ) const;
    extern template SW_API_EXTERN_TEMPLATE ReadResult JSONValue::parseMember<float64>( string_view, float64& ) const;
    extern template SW_API_EXTERN_TEMPLATE ReadResult JSONValue::parseMember<bool>( string_view, bool& ) const;
    extern template SW_API_EXTERN_TEMPLATE ReadResult JSONValue::parseMember<string>( string_view, string& ) const;
    extern template SW_API_EXTERN_TEMPLATE ReadResult JSONValue::parseMember<Duration>( string_view, Duration& ) const;
} // namespace sw

namespace sw
{
    template <typename VisitFn>
    void JSONValue::forEachObjectInArray( const utf8* pArrayName, VisitFn&& visit ) const
    {
        const JSONValue arrayValue = get( pArrayName );
        if ( arrayValue.isArray() == false )
            return;

        const size_t count = arrayValue.size();
        for ( size_t index = 0; index < count; ++index )
        {
            const JSONValue element = arrayValue.at( index );
            if ( element.isObject() )
                visit( element, index );
        }
    }

    /**
     * @class JSONDocument
     * @brief JSON 트리입니다. TypeInfo 없이 손으로 읽을 때 씁니다.
     */
    class SW_API JSONDocument
    {
    public:
        /** @brief `dump` 의 indent 로 넘기면 한 줄 글입니다(음수면 한 줄). */
        static constexpr int32 kSingleLineIndent = -1;

        // ------------------------------------------------------------------------------
        // 3) 수명: 복사 금지, 이동 가능
        // ------------------------------------------------------------------------------
        /** @brief 빈(null) 엔진 데이터 문서를 만듭니다. 키는 대소문자를 무시하고, 한 객체 안에 대소문자만 다른 두 키가 있으면 파싱이 실패합니다. */
        JSONDocument();
        /**
         * @brief 키 규칙 @p keyCase 를 고른 빈 문서를 만듭니다. 규칙은 문서의 모든 값(`get` · `set` · `matchesKey`)과 파싱에 함께 걸린다.
         * @details 외부 형식(HTTP 응답 · 로그인 프로필 · 영수증 · JWT · glTF/VRM · 외부 도구 출력)은 `TextCase::Exact` 로 만든다 — 그 명세가 키를
         *          철자 그대로 정하고(RFC 8259, Godot `JSON` · 유니티 `JsonUtility` 와 같다), 대소문자만 다른 두 키도 서로 다른 키로 받는다(경고 · 파싱 오류 없음).
         */
        explicit JSONDocument( TextCase keyCase );
        /** @brief 파싱 트리를 해제합니다. */
        ~JSONDocument();

        /** @brief 복사를 금지합니다. */
        JSONDocument( const JSONDocument& ) = delete;
        /** @brief 대입을 금지합니다. */
        JSONDocument& operator=( const JSONDocument& ) = delete;
        /** @brief 문서를 이동합니다. */
        JSONDocument( JSONDocument&& ) noexcept;
        /** @brief 문서를 이동 대입합니다. */
        JSONDocument& operator=( JSONDocument&& ) noexcept;

        /** @brief 문서를 null 로 비웁니다. */
        void clear();
        /** @brief 모든 키 · 글 값의 바이트를 지운 뒤 null 로 비웁니다. 비밀이 든 문서(서비스 계정 JSON)를 놓기 전에 부른다. */
        void secureZero();

        // ------------------------------------------------------------------------------
        // 4) 파싱과 로드
        // ------------------------------------------------------------------------------
        /**
         * @brief JSON 전체 문서를 파싱합니다.
         * @param sourceName 오류에 적는 이름(대개 경로)입니다. 비우면 `<memory>` 입니다.
         * @return 실패하면 false 이고 문서는 부르기 전 그대로입니다(parse · tryParse · load 모두). 까닭은 `getLastError` 입니다.
         */
        [[nodiscard]] bool parse( string_view jsonText, string_view sourceName = {} );
        /**
         * @brief JSON 인지 알아보려고 파싱합니다. `parse` 와 같지만 실패를 로그로 남기지 않습니다(오류 텍스트는 비어 있습니다).
         * @details 값이 JSON 스칼라인지 확인하는 쪽(`JSONSerializer` 쓰기)이 `parse` 를 쓰면, `"0,0,0"` 같은 정상 값을 쓸 때마다 `[Error]` 가 찍힌다.
         */
        [[nodiscard]] bool tryParse( string_view jsonText );

        /** @brief 디스크의 절대 경로를 그대로 읽고 파싱합니다. 팩을 보지 않습니다(도구 · 설정 · Saved 파일용). */
        [[nodiscard]] bool loadFromFile( const DiskPath& absPath );

        /**
         * @brief 에셋 id · OS 절대 경로 · 작업 경로를 `AssetIO::readTextAsset` 로 읽고 파싱합니다(낱개 파일 · 팩).
         * @details 디스크를 먼저 보는 별도 입구를 두지 않는다 — 낱개 파일 허용 정책은 `AssetIO` 한 곳이 본다.
         */
        [[nodiscard]] bool loadAsset( const AssetID& assetID, AssetReadOrigin* pOutOrigin = nullptr );

        /**
         * @brief 마지막 parse 나 load 가 실패한 이유입니다. 성공했으면 빈 문자열입니다. `XMLDocument::getLastError` 와 같은 형태입니다.
         * @details 구문 오류는 `경로:줄:열: 이유` 형태다. 어느 파일의 어디인지 알 수 있다.
         */
        const string& getLastError() const { return _lastError; }

        /** @brief 루트 값을 반환합니다. */
        JSONValue getRoot() const;

        // ------------------------------------------------------------------------------
        // 5) 쓰기
        // ------------------------------------------------------------------------------
        /** @brief 루트를 빈 객체로 만들고 반환합니다. */
        JSONValue makeObject();
        /** @brief 루트를 빈 배열로 만들고 반환합니다. */
        JSONValue makeArray();
        /** @brief 현재 문서를 JSON 문자열로 직렬화합니다. indent 가 음수이면 한 줄로 만듭니다. 실패 규칙은 `JSONValue::dump` 와 같습니다. */
        [[nodiscard]] expected<string> dump( int32 indent = -1 ) const;
        /** @brief 현재 문서를 절대 경로에 씁니다. indent 가 음수이면 한 줄로 씁니다. 직렬화가 실패하면(잘못된 UTF-8) 오류를 남기고 쓰지 않습니다. */
        [[nodiscard]] bool saveToFile( const AbsolutePath& absPath, int32 indent = -1 ) const;

        // ------------------------------------------------------------------------------
        // 6) 문자열 유틸: 따옴표 안의 이스케이프
        // ------------------------------------------------------------------------------
        /** @brief JSON 문자열 값의 이스케이프를 해제합니다(주변 따옴표는 제외합니다). */
        static string unescapeString( string_view value );
        /**
         * @brief 최상위 객체에서 필드를 문자열로 추출합니다.
         * @details 문자열이면 내용을, 그 밖의 스칼라는 dump 한 값을 반환합니다. 객체나 배열이면 빈 문자열입니다.
         */
        static string extractStringField( string_view json, string_view fieldName );

    private:
        struct Impl;
        unique_ptr<Impl> _impl;
        string           _lastError;                       /**< 마지막 parse 나 load 의 실패 이유(`getLastError`) */
        TextCase         _keyCase{ TextCase::IgnoreCase }; /**< 키 규칙(`JSONDocument( TextCase )`). `clear` 해도 그대로다 */
    };
} // namespace sw
