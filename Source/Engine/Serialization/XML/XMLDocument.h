/**
 * @file XMLDocument.h
 * @brief 리플렉션 없이 XML 을 파싱하고 탐색합니다. 콘텐츠 테이블, 맵, 툴에서 씁니다.
 * @note 리플렉션 객체 그래프는 XMLSerializer 나 IXMLBackend 를 사용합니다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/Expected.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/Types.h"
#include "Core/Log/LogTypes.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Content/AssetID.h"

namespace sw
{
    class ValidationContext;
    class XMLDocument; // Windows SDK msxml.h 의 전역 XMLDocument 대신 이것을 friend 로 찾게 먼저 선언한다

    struct AssetComposeContext;

    /**
     * @class XMLAttribute
     * @brief XML 속성의 가벼운 핸들입니다.
     */
    class SW_API XMLAttribute
    {
    public:
        /** @brief 빈(무효) 속성 핸들을 만듭니다. */
        XMLAttribute() = default;

        /** @brief 속성이 유효하면 true 입니다. */
        bool isValid() const { return _pAttr != nullptr; }
        /** @brief isValid() 와 같습니다. */
        explicit operator bool() const { return isValid(); }

        /** @brief 속성 이름을 반환합니다. */
        const utf8* getName() const;
        /** @brief 속성 값을 반환합니다. */
        const utf8* getValue() const;
        /** @brief 다음 속성을 반환합니다. */
        XMLAttribute getNext() const;

    private:
        friend class XMLNode;
        /** @brief pugixml 속성 포인터로 핸들을 만듭니다. */
        explicit XMLAttribute( void* pAttr )
            : _pAttr{ pAttr } {}

    private:
        void* _pAttr{ nullptr };
    };
} // namespace sw

namespace sw
{
    /**
     * @class XMLNode
     * @brief XMLDocument 안의 가벼운 핸들입니다. clear 나 destroy 이후에는 무효가 됩니다. 글을 읽은 문서와 이진 쿠킹본(`XMLBinary`)이 같은 핸들이다 — 읽는 쪽은 가르지 않는다.
     */
    class SW_API XMLNode
    {
    public:
        /** @brief 빈(무효) 노드 핸들을 만듭니다. */
        XMLNode() = default;

        /** @brief 노드가 유효하면 true 입니다. */
        bool isValid() const { return _pNode != nullptr; }
        /** @brief isValid() 와 같습니다. */
        explicit operator bool() const { return isValid(); }

        // ------------------------------------------------------------------------------
        // 1) 읽기: 이름, 텍스트, 속성, 자식과 형제
        // ------------------------------------------------------------------------------
        /** @brief 엘리먼트 이름을 반환합니다. */
        const utf8* getName() const;
        /** @brief 원소 노드이면 true 입니다(글 · 주석 노드는 이름이 비어 있다). 자식을 `findChild()` · `findNextSibling()` 으로 훑을 때 원소만 고릅니다. */
        bool isElement() const;
        /** @brief 엘리먼트 텍스트입니다. 노드가 유효하면 빈 문자열이어도 nullptr 이 아닙니다. */
        const utf8* getText() const;
        /**
         * @brief 파싱한 원문에서 이 노드가 시작하는 바이트 위치입니다. 오류에 줄 번호를 적을 때 씁니다. 알 수 없으면(직접 만든 노드, 무효 노드) 없음입니다.
         * @details 줄 번호는 `XMLDocument::computeLineNumber( 원문, 위치 )` 로 센다. 예전에는 모를 때 -1 이라 부르는 쪽마다 `< 0` 을 따로 비교했다.
         */
        [[nodiscard]] optional<size_t> getSourceOffset() const;
        /** @brief 속성 값을 반환합니다. 없으면 nullptr 입니다. */
        const utf8* findAttribute( const utf8* pName ) const;
        /** @brief 속성이 있으면 true 입니다(값은 비어 있어도 된다). */
        [[nodiscard]] bool hasAttribute( const utf8* pName ) const { return findAttribute( pName ) != nullptr; }
        /**
         * @brief 속성 값을 문자열로 반환합니다. 없으면 빈 문자열입니다.
         * @details `string_view` 를 받는 함수(`findKeyByName` 등)에 넘길 때 쓴다. `findAttribute` 가 반환한 nullptr 로 `string_view` 를 만들면 미정의 동작(strlen)이다.
         */
        string_view getAttributeText( const utf8* pName ) const;

        /** @brief 자식 노드를 찾습니다. pName 이 nullptr 이면 첫 자식을 반환합니다. */
        XMLNode findChild( const utf8* pName = nullptr ) const;
        /** @brief 다음 형제 노드를 반환합니다. */
        XMLNode findNextSibling( const utf8* pName = nullptr ) const;
        /** @brief 이름이 일치하는 자식의 텍스트를 반환합니다. */
        const utf8* findChildText( const utf8* pName ) const;

        /** @brief 비어 있지 않은 자식 텍스트를 dst 에 복사합니다. 복사했으면 true 입니다. */
        bool tryCopyChildText( const utf8* pName, string& dst ) const;

        // ------------------------------------------------------------------------------
        // 1-0) 모르는 이름 검사 — 원소가 받는 속성 · 자식 원소 표에 없는 이름을 찾고 알립니다.
        //      데이터 로더마다 적던 "표에 없는 속성이면 알림" 을 한 곳에 둬서, 모르는 이름이 조용히 기본값이 되지 않게 합니다.
        //      이름 비교는 철자 그대로이고, 알림 문구는 하나라 로그를 같은 말로 거를 수 있습니다
        //      (`<원소> has unknown attribute '이름'` · `<원소> has unknown element <이름>`).
        // ------------------------------------------------------------------------------
        /** @brief 표 말고도 받을 이름인지 답하는 함수입니다(일정 조건 속성처럼 열린 이름). */
        using AcceptNameFunction = bool ( * )( const utf8* pName );

        /** @brief @p pName 이 @p ppKnown 에 있는지입니다. */
        static bool isKnownName( const utf8* pName, const utf8* const* ppKnown, uint32 knownCount );

        /** @brief 이 노드의 속성 중 표(와 @p pfnAlsoKnown)에 없는 이름을 @p outListName 뒤에 붙입니다. 붙인 수입니다. */
        uint32 collectUnknownAttributes( const utf8* const* ppKnown, uint32 knownCount, vector<const utf8*>& outListName, AcceptNameFunction pfnAlsoKnown = nullptr ) const;
        /** @brief 이 노드의 자식 원소 중 표에 없는 이름을 @p outListName 뒤에 붙입니다. 붙인 수입니다. */
        uint32 collectUnknownChildren( const utf8* const* ppKnown, uint32 knownCount, vector<const utf8*>& outListName ) const;

        /**
         * @brief 표에 없는 속성마다 `<sourceName>: <원소> has unknown attribute '이름'` 을 @p level 로 남깁니다.
         * @return 모두 알면 true 입니다. 첫 것에서 멈추지 않고 모두 알립니다.
         */
        [[nodiscard]] bool reportUnknownAttributes( const utf8* const* ppKnown, uint32 knownCount, string_view sourceName, LogLevel level = LogLevel::Error,
                                                    AcceptNameFunction pfnAlsoKnown = nullptr ) const;
        /** @brief 표에 없는 자식 원소마다 `<sourceName>: <원소> has unknown element <이름>` 을 @p level 로 남깁니다. 모두 알면 true 입니다. */
        [[nodiscard]] bool reportUnknownChildren( const utf8* const* ppKnown, uint32 knownCount, string_view sourceName, LogLevel level = LogLevel::Error ) const;
        /**
         * @brief 표(와 @p pfnAlsoKnown)에 없는 속성마다 `<원소> has unknown attribute '이름'` 을 @p context 에 오류로 적습니다(id `Xml.UnknownAttribute`).
         * @return 모두 알면 true 입니다. 첫 것에서 멈추지 않고 모두 적습니다.
         */
        [[nodiscard]] bool reportUnknownAttributes( const utf8* const* ppKnown, uint32 knownCount, ValidationContext& context, AcceptNameFunction pfnAlsoKnown = nullptr ) const;
        /** @brief 표에 없는 자식 원소마다 `<원소> has unknown element <이름>` 을 @p context 에 오류로 적습니다(id `Xml.UnknownElement`). 모두 알면 true 입니다. */
        [[nodiscard]] bool reportUnknownChildren( const utf8* const* ppKnown, uint32 knownCount, ValidationContext& context ) const;

        template <size_t Count>
        static bool isKnownName( const utf8* pName, const utf8* const ( &arrKnown )[Count] )
        {
            return isKnownName( pName, arrKnown, static_cast<uint32>( Count ) );
        }

        template <size_t Count>
        uint32 collectUnknownAttributes( const utf8* const ( &arrKnown )[Count], vector<const utf8*>& outListName, AcceptNameFunction pfnAlsoKnown = nullptr ) const
        {
            return collectUnknownAttributes( arrKnown, static_cast<uint32>( Count ), outListName, pfnAlsoKnown );
        }

        template <size_t Count>
        [[nodiscard]] bool reportUnknownAttributes( const utf8* const ( &arrKnown )[Count], string_view sourceName, LogLevel level = LogLevel::Error,
                                                    AcceptNameFunction pfnAlsoKnown = nullptr ) const
        {
            return reportUnknownAttributes( arrKnown, static_cast<uint32>( Count ), sourceName, level, pfnAlsoKnown );
        }

        template <size_t Count>
        [[nodiscard]] bool reportUnknownChildren( const utf8* const ( &arrKnown )[Count], string_view sourceName, LogLevel level = LogLevel::Error ) const
        {
            return reportUnknownChildren( arrKnown, static_cast<uint32>( Count ), sourceName, level );
        }

        template <size_t Count>
        [[nodiscard]] bool reportUnknownAttributes( const utf8* const ( &arrKnown )[Count], ValidationContext& context, AcceptNameFunction pfnAlsoKnown = nullptr ) const
        {
            return reportUnknownAttributes( arrKnown, static_cast<uint32>( Count ), context, pfnAlsoKnown );
        }

        template <size_t Count>
        [[nodiscard]] bool reportUnknownChildren( const utf8* const ( &arrKnown )[Count], ValidationContext& context ) const
        {
            return reportUnknownChildren( arrKnown, static_cast<uint32>( Count ), context );
        }

        // ------------------------------------------------------------------------------
        // 1-1) 값 읽기 — 폴백 인자 없이. 폴백을 받던 `getAttributeInt` · `getChildFloat` 같은 읽기는 지웠다(D9).
        //      좁은 칸은 `static_cast<uint8>( … )` 로 감지 말고 `readOptionalAttributeInRange` 로 의미의 범위를 준다("256" 이 0 번 패드가 되지 않게).
        //      필수: 없거나 깨지면 원소 · 속성 이름으로 오류를 남기고 nullopt.
        //      선택: 없으면 `out` 이 비고 true(기본값은 Def 초기값이 정한다 — 여기서 정하지 않는다), 깨지면 오류와 false.
        //      T 는 int32 · uint32 · float32 · bool · string 입니다.
        //      @p pIssues 를 주면 오류(id 와 글)를 로그 대신 거기에 적는다 — 모았다가 끝에 한꺼번에 내는 읽기가 넘긴다(한 읽기 안에서 로그와 문맥이 섞이지 않게).
        // ------------------------------------------------------------------------------
        /** @brief 반드시 있어야 하는 속성을 읽습니다. */
        template <typename T>
        [[nodiscard]] optional<T> readRequiredAttribute( const utf8* pName, ValidationContext* pIssues = nullptr ) const
        {
            T                  value{};
            const XMLValueRead read = parseAttributeValue( pName, value, pIssues );
            if ( read == XMLValueRead::Absent )
                reportMissing( "attribute", pName, pIssues );
            return read == XMLValueRead::Read ? optional<T>{ value } : nullopt;
        }
        /** @brief 없어도 되는 속성을 읽습니다. 없으면 @p outValue 를 비우고 true, 깨졌으면 false 입니다. */
        template <typename T>
        [[nodiscard]] bool readOptionalAttribute( const utf8* pName, optional<T>& outValue, ValidationContext* pIssues = nullptr ) const
        {
            T                  value{};
            const XMLValueRead read = parseAttributeValue( pName, value, pIssues );
            outValue                = read == XMLValueRead::Read ? optional<T>{ value } : nullopt;
            return read != XMLValueRead::Invalid;
        }
        /** @brief 반드시 있어야 하는 자식 원소의 글을 읽습니다. */
        template <typename T>
        [[nodiscard]] optional<T> readRequiredChild( const utf8* pName, ValidationContext* pIssues = nullptr ) const
        {
            T                  value{};
            const XMLValueRead read = parseChildValue( pName, value, pIssues );
            if ( read == XMLValueRead::Absent )
                reportMissing( "child", pName, pIssues );
            return read == XMLValueRead::Read ? optional<T>{ value } : nullopt;
        }
        /** @brief 없어도 되는 자식 원소의 글을 읽습니다. 없으면 @p outValue 를 비우고 true, 깨졌으면 false 입니다. */
        template <typename T>
        [[nodiscard]] bool readOptionalChild( const utf8* pName, optional<T>& outValue, ValidationContext* pIssues = nullptr ) const
        {
            T                  value{};
            const XMLValueRead read = parseChildValue( pName, value, pIssues );
            outValue                = read == XMLValueRead::Read ? optional<T>{ value } : nullopt;
            return read != XMLValueRead::Invalid;
        }
        /**
         * @brief 없어도 되는 숫자 속성을 [@p minValue, @p maxValue] 안에서 읽습니다(스키마 구조체 없이 손으로 읽는 곳).
         * @details 없으면 @p inoutValue 를 두고 true 다 — 기본값은 부르는 쪽이 넣어 둔 값(Def 의 초기값)이고 여기서 정하지 않는다.
         *          깨진 값이나 범위 밖 값은 원소 · 속성 이름으로 오류를 남기고 false 이며 @p inoutValue 는 그대로다(자르지 않는다).
         */
        template <typename T>
        [[nodiscard]] bool readOptionalAttributeInRange( const utf8* pName, T minValue, T maxValue, T& inoutValue, ValidationContext* pIssues = nullptr ) const
        {
            T                  value{};
            const XMLValueRead read = parseAttributeValue( pName, value, pIssues );
            if ( read == XMLValueRead::Absent )
                return true;
            if ( read == XMLValueRead::Invalid )
                return false;
            const bool bInRange = minValue <= value && value <= maxValue;
            if ( bInRange == false )
            {
                reportOutOfRange( pName, static_cast<float64>( value ), static_cast<float64>( minValue ), static_cast<float64>( maxValue ), pIssues );
                return false;
            }
            inoutValue = value;
            return true;
        }

        template <typename T>
        [[nodiscard]] optional<T> readRequiredAttribute( const utf8* pName, ValidationContext& context ) const
        {
            return readRequiredAttribute<T>( pName, &context );
        }
        template <typename T>
        [[nodiscard]] bool readOptionalAttribute( const utf8* pName, optional<T>& outValue, ValidationContext& context ) const
        {
            return readOptionalAttribute( pName, outValue, &context );
        }
        template <typename T>
        [[nodiscard]] optional<T> readRequiredChild( const utf8* pName, ValidationContext& context ) const
        {
            return readRequiredChild<T>( pName, &context );
        }
        template <typename T>
        [[nodiscard]] bool readOptionalChild( const utf8* pName, optional<T>& outValue, ValidationContext& context ) const
        {
            return readOptionalChild( pName, outValue, &context );
        }
        template <typename T>
        [[nodiscard]] bool readOptionalAttributeInRange( const utf8* pName, T minValue, T maxValue, T& inoutValue, ValidationContext& context ) const
        {
            return readOptionalAttributeInRange( pName, minValue, maxValue, inoutValue, &context );
        }

        /** @brief 첫 속성을 반환합니다. */
        XMLAttribute getFirstAttribute() const;

        // ------------------------------------------------------------------------------
        // 2) 쓰기: 메모리는 문서 풀에서 할당한다
        // ------------------------------------------------------------------------------
        /** @brief 새 자식 노드를 추가합니다. */
        XMLNode appendChild( const utf8* pName ) const;
        /** @brief 새 자식 노드를 추가하고 값을 설정합니다. 값 타입은 `setValue` 가 받는 것이면 무엇이든 됩니다. */
        template <typename T>
        XMLNode appendChild( const utf8* pName, const T& value ) const
        {
            XMLNode childNode = appendChild( pName );
            childNode.setValue( value );
            return childNode;
        }

        /** @brief 새 속성을 추가합니다. */
        void appendAttribute( const utf8* pName, const utf8* pValue ) const;
        /** @brief 새 속성을 추가합니다. */
        void appendAttribute( const utf8* pName, string_view value ) const;
        /** @brief bool 속성(1/0)을 추가합니다. */
        void appendAttribute( const utf8* pName, bool value ) const;
        /** @brief 숫자 속성을 추가합니다(int32, uint32, float32). */
        template <typename T, typename = std::enable_if_t<std::is_arithmetic_v<T>>>
        void appendAttribute( const utf8* pName, T value ) const
        {
            appendAttribute( pName, formatNumber( value ).c_str() );
        }

        /** @brief 기존 속성 값을 바꾸거나, 없으면 추가합니다. */
        void setAttribute( const utf8* pName, const utf8* pValue ) const;
        /** @brief 기존 속성 값을 바꾸거나, 없으면 추가합니다. */
        void setAttribute( const utf8* pName, string_view value ) const;
        /** @brief bool 속성(1/0)을 설정합니다. */
        void setAttribute( const utf8* pName, bool value ) const;
        /** @brief 숫자 속성을 설정합니다(int32, uint32, float32). */
        template <typename T, typename = std::enable_if_t<std::is_arithmetic_v<T>>>
        void setAttribute( const utf8* pName, T value ) const
        {
            setAttribute( pName, formatNumber( value ).c_str() );
        }

        /** @brief 노드 이름을 설정합니다. */
        void setName( const utf8* pName ) const;
        /** @brief 속성 @p pOldName 의 이름을 @p pNewName 으로 바꿉니다(값 · 자리는 그대로). 없으면 false 입니다. 판 올림 단계가 칸 이름을 바꿀 때 쓴다. */
        bool renameAttribute( const utf8* pOldName, const utf8* pNewName ) const;
        /** @brief 노드 값을 설정합니다. */
        void setValue( const utf8* pValue ) const;
        /** @brief 노드 값을 설정합니다. */
        void setValue( string_view value ) const;
        /** @brief 노드 값을 bool(1/0)로 설정합니다. */
        void setValue( bool value ) const;
        /** @brief 노드 값을 숫자로 설정합니다(int32, uint32, float32). */
        template <typename T, typename = std::enable_if_t<std::is_arithmetic_v<T>>>
        void setValue( T value ) const
        {
            setValue( formatNumber( value ).c_str() );
        }

        /** @brief 이 서브트리를 XML 문자열로 직렬화합니다(Prefab 이나 임베드용). */
        string toString() const;
        /** @brief 다른 문서의 서브트리를 이 노드의 자식으로 복사합니다. */
        XMLNode appendClone( XMLNode src ) const;
        /** @brief 이 노드의 자식 @p child 를 서브트리째 지웁니다. 이 노드의 자식이 아니면 false 이고 아무것도 바꾸지 않습니다(판 올림이 옛 래퍼 원소를 걷어 낼 때). */
        bool removeChild( XMLNode child ) const;

    private:
        /** @brief 값 글 하나를 읽은 결과입니다. 깨진 값은 읽는 함수가 원소 · 이름과 함께 오류로 남깁니다. */
        enum class XMLValueRead : uint8
        {
            Read,
            Absent,
            Invalid,
        };

        friend class XMLDocument;
        /**
         * @brief 숫자를 XML 텍스트로 바꿉니다. 받는 타입을 세 가지로 고정합니다. 암묵 변환을 허용하면 int64 를 int32 로 잘라
         *        적어도 컴파일이 되기 때문입니다. 다른 타입은 여기서 컴파일 오류가 납니다.
         */
        template <typename T>
        static StringBuilder<constant::buffer::kMax32> formatNumber( T value )
        {
            static_assert( std::is_same_v<T, int32> || std::is_same_v<T, uint32> || std::is_same_v<T, float32>,
                           "XMLNode number text: int32 / uint32 / float32 only" );
            StringBuilder<constant::buffer::kMax32> sb;
            sb.append( value );
            return sb;
        }
        XMLValueRead parseAttributeValue( const utf8* pName, int32& outValue, ValidationContext* pIssues ) const;
        XMLValueRead parseAttributeValue( const utf8* pName, uint32& outValue, ValidationContext* pIssues ) const;
        XMLValueRead parseAttributeValue( const utf8* pName, float32& outValue, ValidationContext* pIssues ) const;
        XMLValueRead parseAttributeValue( const utf8* pName, bool& outValue, ValidationContext* pIssues ) const;
        XMLValueRead parseAttributeValue( const utf8* pName, string& outValue, ValidationContext* pIssues ) const;
        XMLValueRead parseChildValue( const utf8* pName, int32& outValue, ValidationContext* pIssues ) const;
        XMLValueRead parseChildValue( const utf8* pName, uint32& outValue, ValidationContext* pIssues ) const;
        XMLValueRead parseChildValue( const utf8* pName, float32& outValue, ValidationContext* pIssues ) const;
        XMLValueRead parseChildValue( const utf8* pName, bool& outValue, ValidationContext* pIssues ) const;
        XMLValueRead parseChildValue( const utf8* pName, string& outValue, ValidationContext* pIssues ) const;
        /** @brief 필수 속성 · 자식이 없다고 원소 이름과 함께 오류로 남깁니다. */
        void reportMissing( const utf8* pKind, const utf8* pName, ValidationContext* pIssues ) const;
        /** @brief 속성 값이 범위 밖이라고 원소 이름과 함께 오류로 남깁니다. */
        void reportOutOfRange( const utf8* pName, float64 value, float64 minValue, float64 maxValue, ValidationContext* pIssues ) const;
        /** @brief pugixml 노드 포인터로 핸들을 만듭니다. */
        explicit XMLNode( void* pNode )
            : _pNode{ pNode } {}

    private:
        void* _pNode{ nullptr };
    };
} // namespace sw

namespace sw
{
    /**
     * @class XMLDocument
     * @brief pugixml 문서 트리입니다. TypeInfo 없이 손으로 읽을 때 씁니다.
     */
    class SW_API XMLDocument
    {
    public:
        /** @brief 원소 중첩의 상한입니다(루트가 1). 글 · 이진 쿠킹본 모두 넘으면 읽지 않는다 — 문서를 재귀로 도는 코드(합치기 · 되살리기 · 카탈로그 읽기)가 모드 글 하나에 C 스택을 다 쓰지 않게. */
        static constexpr uint32 kMaxDepth = 256;
        /** @brief 글 XML 문서 파일의 접미사입니다(소문자). 쿠킹본(`XMLBinary`)은 이 접미사가 아니다. */
        static constexpr string_view kFileSuffix = ".xml";

        /** @brief @p path 가 글 XML 문서 파일이면 true 입니다(대소문자 무시). 쿠커가 글을 읽어 볼 후보를 고를 때 씁니다. */
        [[nodiscard]] static bool isDocumentPath( string_view path );

        // ------------------------------------------------------------------------------
        // 3) 수명: 복사 금지, 이동 가능
        // ------------------------------------------------------------------------------
        /** @brief 빈 문서를 만듭니다. */
        XMLDocument();
        /** @brief 파싱한 문서를 해제합니다. */
        ~XMLDocument();

        /** @brief 복사를 금지합니다. */
        XMLDocument( const XMLDocument& ) = delete;
        /** @brief 대입을 금지합니다. */
        XMLDocument& operator=( const XMLDocument& ) = delete;
        /** @brief 문서를 이동합니다. */
        XMLDocument( XMLDocument&& ) noexcept;
        /** @brief 문서를 이동 대입합니다. */
        XMLDocument& operator=( XMLDocument&& ) noexcept;

        /** @brief 문서를 비우고 파싱된 데이터를 해제합니다. */
        void clear();

        // ------------------------------------------------------------------------------
        // 4) 파싱과 로드
        // ------------------------------------------------------------------------------
        /**
         * @brief XML 전체 문서를 파싱합니다(내부 버퍼에 복사합니다).
         * @param sourceName 오류에 적는 이름(대개 경로)입니다. 비우면 `<memory>` 입니다.
         */
        [[nodiscard]] bool parse( string_view xmlText, string_view sourceName = {} );
        /**
         * @brief `parse` 와 같되 주석을 노드로 남깁니다 — 도구가 데이터 파일을 고쳐 다시 쓸 때(`saveToString`) 파일의 설명 주석이 사라지지 않게 합니다.
         * @details 읽기 길(`parse` · `parseData`)은 주석을 버린다(런타임은 볼 일이 없다). 주석 노드는 원소가 아니라 `findChild( 이름 )` · 원소 순회에 걸리지 않는다.
         */
        [[nodiscard]] bool parseKeepingComments( string_view xmlText, string_view sourceName = {} );
        /**
         * @brief 데이터 문서로 파싱합니다. 합칠 것이 있으면 합친 결과를 파싱합니다(`AssetComposer`). `loadAsset` 와 같은 읽기의 글 판입니다.
         * @return 펼치지 못하면 false 입니다. 부모 없이 자식 칸만으로 읽지 않습니다.
         */
        [[nodiscard]] bool parseData( string_view xmlText, string_view sourceName = {} );
        /** @brief 부르는 쪽이 이미 읽은 에셋 @p assetID 의 글을 `parseData` 처럼 읽되 덮어쓰기 층 · 다시 읽기 기록 · 접속 대조를 받습니다(글이 먼저 필요한 형식 — 부모 id 를 드는 저장). */
        [[nodiscard]] bool parseAssetText( string_view xmlText, const AssetID& assetID );
        /**
         * @brief `loadAsset` 와 같되 합치기 규칙을 읽는 쪽이 고릅니다(@p context — 카탈로그 표에 없는 손 형식 · 리플렉션 형식의 부모와 층).
         * @param pOutBaseID 펼치기 전 원문의 `_base` 입니다(저장이 부모와의 차이로 쓰려고 든다. 펼친 글에는 없다).
         */
        [[nodiscard]] bool loadAssetAs( const AssetID& assetID, const AssetComposeContext& context, string* pOutAbsPath = nullptr, string* pOutBaseID = nullptr );

        /** @brief 디스크의 절대 경로를 그대로 읽고 파싱합니다. 팩을 보지 않습니다(도구 · 설정 · Saved 파일용). */
        [[nodiscard]] bool loadFromFile( const DiskPath& absPath );
        /** @brief `loadFromFile` 의 데이터 문서 판입니다(`parseData`). 에셋 id 가 아니라 디스크 경로로 고른 데이터 파일을 에셋 읽기와 같은 길로 읽습니다. */
        [[nodiscard]] bool loadDataFile( const AbsolutePath& absPath );
        /** @brief `loadDataFile` 과 같되 합치기 규칙을 읽는 쪽이 고릅니다(`loadAssetAs` 의 디스크 판). @p pOutBaseID 는 펼치기 전 원문의 `_base` 입니다. */
        [[nodiscard]] bool loadDataFileAs( const AbsolutePath& absPath, const AssetComposeContext& context, string* pOutBaseID );

        /**
         * @brief 에셋 id · OS 절대 경로 · 작업 경로를 `AssetIO::readTextAsset` 로 읽고 `parseData` 합니다(낱개 파일 · 팩).
         * @details 디스크를 먼저 보는 별도 입구를 두지 않는다 — 낱개 파일 허용 정책은 `AssetIO` 한 곳이 본다.
         */
        [[nodiscard]] bool loadAsset( const AssetID& assetID, string* pOutAbsPath = nullptr );

        /**
         * @brief 마지막 parse 나 load 가 실패한 이유입니다. 성공했으면 빈 문자열입니다.
         * @details 구문 오류는 `경로:줄:열: 이유` 형태다. IDE 터미널에서 눌러 그 위치로 이동할 수 있다. 파일이 없으면 `not found`, 읽지 못하면 `cannot read` 다.
         *          부르는 쪽(씬, 프리팹)은 이것으로 구문 오류와 없는 파일을 구분한다.
         */
        const string& getLastError() const { return _lastError; }
        /** @brief 마지막 `loadAsset` 가 실패한 이유가 "파일이 없다" 인가(구문 오류 · 읽기 실패가 아니라). 글(`getLastError`)을 뒤지지 않고 가르는 길이다. */
        bool isLastErrorNotFound() const { return _bLastErrorNotFound; }
        /** @brief 원문 @p text 의 바이트 위치 @p offset 이 몇 번째 줄(1 부터)인지 셉니다. 위치를 모르면(`XMLNode::getSourceOffset` 이 없음) 0 — 오류 글의 "줄 모름" 이다. */
        static uint32 computeLineNumber( string_view text, const optional<size_t>& offset );
        /** @brief 읽기 오류의 대상 글 `<경로>:<줄>: <까닭>` 입니다. 줄을 모르면(0 — `computeLineNumber`) 경로와 까닭만 적습니다. */
        static string makeSourceError( string_view path, uint32 line, string_view message );

        /** @brief 이진 쿠킹본(`XMLBinary`)을 읽은 문서이면 true 입니다 — 쿠커가 부모 · 조건 · 참조 규칙을 이미 풀고 본 한 벌이다. 읽기 전용이다(쓰기 함수는 아무것도 하지 않는다). */
        bool isCooked() const;
        /** @brief 첫 엘리먼트를 반환합니다. pName 이 있으면 이름으로 찾습니다(철자 그대로 — 대소문자가 다르면 없는 이름). */
        XMLNode getRoot( const utf8* pName = nullptr ) const;

        // ------------------------------------------------------------------------------
        // 5) 쓰기
        // ------------------------------------------------------------------------------
        /** @brief 루트 노드를 만들고 반환합니다. */
        XMLNode appendRoot( const utf8* pName );
        /** @brief 현재 문서를 XML 문자열로 직렬화합니다. */
        string saveToString() const;
        /**
         * @brief 칸을 빼지 않은(쓰는 쪽이 모든 칸을 지은) 문서를 절대 경로에 씁니다 — 저장 입구(`AssetComposer::saveText`)에 이 문서 그대로를 빼지 않은 짝으로 넘긴다.
         * @details 기본값 · 부모와 같은 칸을 뺀 문서(차이 · 기본값 생략)는 이 함수를 쓰지 않고 빼지 않은 짝과 함께 `AssetComposer::saveText( AssetSaveText::makeWithComplete )` 로 쓴다 —
         *          이름이 갈라 섞어 쓸 수 없다(빠진 칸을 "그대로" 로 읽어 조건이 정한 칸의 되돌림을 잃는다).
         */
        [[nodiscard]] bool saveCompleteToFile( const AbsolutePath& absPath ) const;

        // ------------------------------------------------------------------------------
        // 6) 문자열 유틸: escape, unescape
        // ------------------------------------------------------------------------------
        /** @brief XML 엔티티 문자열(&amp;, &lt;, &gt;, &quot;, &apos;)을 원래 문자로 복원합니다. 쓰는 쪽(이스케이프)은 `XMLWriter::appendEscaped` 하나다. */
        static string unescapeString( string_view text );

        /** @brief @p context 로 합친 글을 파싱합니다(`parseData` · `loadAsset` 의 본문). 문맥을 고르는 읽는 쪽(UI 문서 · 스타일 시트 캐시 — 에셋 id 와 미리보기 변형의 태그)이 직접 부릅니다. */
        [[nodiscard]] bool parseComposed( string_view xmlText, string_view sourceName, const AssetComposeContext& context );

    private:
        /** @brief 이진 쿠킹본을 그대로 듭니다(글자 해석 없음). 깨졌으면 까닭을 남기고 false 입니다. */
        [[nodiscard]] bool attachCooked( string_view bytes, string_view sourceName );
        /** @brief `parse` · `parseKeepingComments` 의 본문입니다. 이진 쿠킹본이면 `attachCooked` 입니다. */
        [[nodiscard]] bool parseText( string_view xmlText, string_view sourceName, bool bKeepComments );

    private:
        struct Impl;
        unique_ptr<Impl> _impl;
        string           _lastError;              /**< 마지막 parse 나 load 의 실패 이유(`getLastError`) */
        uint8            _bLastErrorNotFound : 1; /**< 마지막 실패가 "파일 없음" 이었는가(`isLastErrorNotFound`) — 초기값은 생성자가 정한다 */
    };
} // namespace sw
