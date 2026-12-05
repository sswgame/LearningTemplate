/**
 * @file XMLElementReadResult.h
 * @brief 원소 아래 자식 원소를 "원소 이름 → 읽기" 표 한 벌로 읽는 형식입니다. 읽는 쪽의 `.cpp` 만 include 합니다.
 * @details 유니티 `[XmlElement]` · 언리얼 `UPROPERTY` 처럼 자식 이름을 칸이나 읽기 함수에 붙인다(`if ( isNamed ) … else if` 사슬을 손으로 적지 않는다).
 *          순회 · 모르는 원소 오류(`Xml.UnknownElement`) · 되풀이 오류(`Xml.RepeatedElement`) · 빠진 필수 원소 오류(`Xml.RequiredElementMissing`) · 읽은 수 세기는 여기 한 곳이다.
 *          게임 카탈로그는 `XMLCatalogElement`(칸 읽기에 `GameCatalog` 를 더한 줄)와 루트 읽기(`XMLCatalogReadResult`)를 이 위에 둔다.
 * @code
 *     using Element = XMLElementRow<StyleReader>;
 *     static constexpr Element kArrElement[] = {
 *         Element::of<&StyleReader::_theme>( "Theme" ).once(), // 설정 하나: 리플렉션 칸으로 읽는다
 *         Element::of<&StyleReader::readRule>( "Rule" ),       // 손 읽기 멤버 함수
 *     };
 *     return XMLElementReadResult::readChildren( reader, node, context, kArrElement, XMLSourceText::of( document ) ).isClean();
 * @endcode
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include <type_traits>
#include <utility>

namespace sw
{
    /**
     * @struct XMLElementValueRead
     * @brief 표의 칸 줄이 값 하나를 읽는 기본 방법입니다. 스스로 읽는 값(`load( node, context )` 멤버)은 그 읽기를, 아니면 리플렉션 칸 읽기를 부릅니다.
     * @details 다른 칸 형식(게임 카탈로그 · 목록)을 더하는 층은 이 이름의 `read` 오버로드를 가진 형식을 `XMLElementRow` 의 둘째 인자로 넘긴다.
     */
    struct XMLElementValueRead
    {
        /** @brief 스스로 읽는 값(`load` 멤버, 예: 판정 창 · 경험치 곡선)을 가립니다. 스키마만으로 읽으면 손 읽기 칸이 빈 채로 들어간다. */
        template <typename TValue, typename = void>
        struct HasOwnRead : std::false_type
        {
        };
        template <typename TValue>
        struct HasOwnRead<TValue, std::void_t<decltype( std::declval<TValue&>().load( std::declval<const XMLNode&>(), std::declval<ValidationContext&>() ) )>> : std::true_type
        {
        };

        template <typename TValue>
        [[nodiscard]] static bool read( TValue& outValue, const XMLNode& node, ValidationContext& context )
        {
            // 스스로 읽는 값은 틀리면 값을 그대로 두고, 파일이 정하지 않는 칸(판정 배율)도 지킨다.
            if constexpr ( HasOwnRead<TValue>::value )
            {
                return outValue.load( node, context );
            }
            else
            {
                // 다시 적으면 앞의 값을 잇지 않고 바꾼다. 틀리면 앞의 값을 그대로 둔다.
                auto [value, bRead] = XMLFields::readProperties<TValue>( node, context );
                if ( bRead )
                    outValue = std::move( value );
                return bRead;
            }
        }
    };

    template <typename TReader, typename TValueRead>
    struct XMLElementRow;

    /** @brief 표 읽기의 결과입니다. 항목 수로 답하는 읽기는 `_loadedCount` 를, 틀린 원소가 있으면 전체를 물리는 읽기는 `isClean` 을 봅니다. */
    struct SW_API XMLElementReadResult
    {
        uint32 _loadedCount{ 0 }; ///< 읽기에 성공한 원소 중 세는 줄(`uncounted` 가 아닌 줄)의 수
        uint32 _failedCount{ 0 }; ///< 읽지 못한 원소, 모르는 이름의 원소, 되풀이한 `once` 원소의 수

        [[nodiscard]] bool isClean() const { return _failedCount == 0; }

        /**
         * @brief 원소 @p parent 의 자식을 적힌 순서대로 읽습니다. 이름은 `XMLNode::isSameName` 으로 비교합니다.
         * @details 표에 없는 이름은 `Xml.UnknownElement`, `once` 줄을 두 번 적으면 `Xml.RepeatedElement` 이고 모두 실패로 셉니다.
         *          이름 오류는 @p source 로 그 원소의 `경로:줄:` 을 단다(원문이 없으면 경로만). 기본값이 없어 원문을 빠뜨리려면 `XMLSourceText{}` 를 적어야 한다.
         *          한 문맥에 여러 파일을 모으는 읽기(외형)는 경로와 그 파일 원문을 함께 넘긴다.
         */
        template <typename TReader, typename TValueRead, size_t Count>
        [[nodiscard]] static XMLElementReadResult readChildren( TReader& reader, const XMLNode& parent, ValidationContext& context,
                                                                const XMLElementRow<TReader, TValueRead> ( &arrElement )[Count], const XMLSourceText& source = {} )
        {
            XMLElementReadResult result = validateNames( parent, context, arrElement, source );
            for ( XMLNode node = parent.findChild(); node; node = node.findNextSibling() )
            {
                for ( const XMLElementRow<TReader, TValueRead>& element : arrElement )
                {
                    if ( element.isRowElement( node.getName() ) )
                    {
                        addResult( result, element, element._pRead( reader, node, context ) );
                        break;
                    }
                }
            }
            return result;
        }
        /** @brief `readChildren` 의 표 순서 버전입니다. 파일 안의 순서와 상관없이 앞 줄을 먼저 다 읽는다(뒤 줄이 앞 줄의 결과를 찾아보는 정의). */
        template <typename TReader, typename TValueRead, size_t Count>
        [[nodiscard]] static XMLElementReadResult readChildrenInTableOrder( TReader& reader, const XMLNode& parent, ValidationContext& context,
                                                                            const XMLElementRow<TReader, TValueRead> ( &arrElement )[Count], const XMLSourceText& source )
        {
            XMLElementReadResult result = validateNames( parent, context, arrElement, source );
            for ( const XMLElementRow<TReader, TValueRead>& element : arrElement )
            {
                for ( XMLNode node = element.findFrom( parent.findChild() ); node; node = element.findFrom( node.findNextSibling() ) )
                {
                    addResult( result, element, element._pRead( reader, node, context ) );
                }
            }
            return result;
        }
        /**
         * @brief 원소 @p node 하나를 표에서 이름이 맞는 줄로 읽습니다. 부모 없이 받은 원소(문서 루트 이름으로 데이터 종류를 고르는 묶음)가 씁니다.
         * @details 표에 없는 이름은 `Xml.UnknownElement` 이고 실패로 셉니다. 줄은 @p source 로 단다(`readChildren` 과 같다).
         */
        template <typename TReader, typename TValueRead, size_t Count>
        [[nodiscard]] static XMLElementReadResult readElement( TReader& reader, const XMLNode& node, ValidationContext& context, const XMLElementRow<TReader, TValueRead> ( &arrElement )[Count],
                                                               const XMLSourceText& source )
        {
            XMLElementReadResult result;
            for ( const XMLElementRow<TReader, TValueRead>& element : arrElement )
            {
                if ( element.isRowElement( node.getName() ) )
                {
                    addResult( result, element, element._pRead( reader, node, context ) );
                    return result;
                }
            }
            reportUnknownRoot( context, source, node );
            ++result._failedCount;
            return result;
        }

    private:
        /** @brief 표에 없는 이름의 원소, 두 번 적은 `once` 원소, 빠진 `required` 원소를 모두 알리고 그 수만큼 실패로 세어 시작합니다. */
        template <typename TReader, typename TValueRead, size_t Count>
        [[nodiscard]] static XMLElementReadResult validateNames( const XMLNode& parent, ValidationContext& context, const XMLElementRow<TReader, TValueRead> ( &arrElement )[Count],
                                                                 const XMLSourceText& source )
        {
            XMLElementReadResult result;
            for ( XMLNode node = parent.findChild(); node; node = node.findNextSibling() )
            {
                bool bKnown = false;
                for ( const XMLElementRow<TReader, TValueRead>& element : arrElement )
                {
                    bKnown = bKnown || element.isRowElement( node.getName() );
                }
                if ( bKnown )
                    continue;
                reportUnknown( context, source, parent, node );
                ++result._failedCount;
            }
            for ( const XMLElementRow<TReader, TValueRead>& element : arrElement )
            {
                const XMLNode first = element._bOnce == SW_TRUE ? element.findFrom( parent.findChild() ) : XMLNode{}; // `required` 줄은 `once` 이기도 하다
                if ( element._bRequired == SW_TRUE && first.isValid() == false )
                {
                    reportMissing( context, source, parent, element._pName );
                    ++result._failedCount;
                }
                const XMLNode second = first ? element.findFrom( first.findNextSibling() ) : XMLNode{};
                if ( second )
                {
                    reportRepeated( context, source, parent, first, second );
                    ++result._failedCount;
                }
            }
            return result;
        }
        template <typename TReader, typename TValueRead>
        static void addResult( XMLElementReadResult& inoutResult, const XMLElementRow<TReader, TValueRead>& element, bool bRead )
        {
            if ( bRead == false )
                ++inoutResult._failedCount;
            else if ( element._bCounted == SW_TRUE )
                ++inoutResult._loadedCount;
        }
        /** @brief @p parent 아래 표에 없는 원소 @p node 를 @p context 에 오류로 적습니다(`Xml.UnknownElement`, 줄은 @p node 의 줄). */
        static void reportUnknown( ValidationContext& context, const XMLSourceText& source, const XMLNode& parent, const XMLNode& node );
        /** @brief 부모 없이 받은 원소 @p node 가 표에 없다고 @p context 에 오류로 적습니다(`Xml.UnknownElement`). */
        static void reportUnknownRoot( ValidationContext& context, const XMLSourceText& source, const XMLNode& node );
        /**
         * @brief 한 번만 적는 줄에 맞는 원소 @p first · @p second 가 둘 다 있다고 @p second 의 줄로 @p context 에 오류로 적습니다(`Xml.RepeatedElement`). 둘째 것이 앞의 값을 말없이 덮지 않게 한다.
         * @details 받는 함수 줄(`accepting`)은 이름이 다른 두 원소가 맞을 수 있어 두 이름을 함께 적는다.
         */
        static void reportRepeated( ValidationContext& context, const XMLSourceText& source, const XMLNode& parent, const XMLNode& first, const XMLNode& second );
        /** @brief 반드시 적는 줄의 원소 @p pName 이 @p parent 아래 없다고 @p parent 의 줄로 @p context 에 오류로 적습니다(`Xml.RequiredElementMissing`). */
        static void reportMissing( ValidationContext& context, const XMLSourceText& source, const XMLNode& parent, const utf8* pName );
    };

    /**
     * @struct XMLElementRow
     * @brief 표의 줄 하나(원소 한 종류)입니다. `of` 가 칸의 형식으로 읽기를 고릅니다.
     * @details 칸(또는 칸 안의 칸을 따라간 경로)은 @p TValueRead 의 `read` 로 읽고, `bool ( const XMLNode&, ValidationContext& )` 멤버 함수와
     *          `bool ( TReader&, const XMLNode&, ValidationContext& )` 함수는 손 읽기다.
     *          원소 이름이 열린 집합인 줄(UI 문서의 위젯 형식 이름)은 이름 대신 받는 함수로 고른다(`accepting`).
     */
    template <typename TReader, typename TValueRead = XMLElementValueRead>
    struct XMLElementRow
    {
        using ReadFunction = bool ( * )( TReader&, const XMLNode&, ValidationContext& );

        const utf8*                 _pName;     ///< 원소 이름. 받는 함수 줄이면 nullptr
        XMLNode::AcceptNameFunction _pfnAccept; ///< 이름 대신 원소를 고르는 함수. 이름 줄이면 nullptr
        ReadFunction                _pRead;
        uint8                       _bCounted  : 1;
        uint8                       _bOnce     : 1;
        uint8                       _bRequired : 1;
        [[maybe_unused]] uint8      _reserved  : 5;

        /** @brief 칸(또는 칸 안의 칸을 따라간 경로)이나 손 읽기 함수를 읽는 줄입니다. */
        template <auto pFirst, auto... listRest>
        [[nodiscard]] static constexpr XMLElementRow of( const utf8* pName )
        {
            return XMLElementRow{ pName, nullptr, &readThrough<pFirst, listRest...>, SW_TRUE, SW_FALSE, SW_FALSE, 0 };
        }
        /** @brief 이름이 @p pfnAccept 를 지나는 원소를 손 읽기 함수 @p pRead 로 읽는 줄입니다. 이름 줄을 먼저 보므로 표 끝에 둔다. */
        template <auto pRead>
        [[nodiscard]] static constexpr XMLElementRow accepting( XMLNode::AcceptNameFunction pfnAccept )
        {
            return XMLElementRow{ nullptr, pfnAccept, &readThrough<pRead>, SW_TRUE, SW_FALSE, SW_FALSE, 0 };
        }
        /** @brief 표 앞에서 이미 읽은 원소의 이름입니다. 모르는 원소로 알리지 않고 세지 않습니다. */
        [[nodiscard]] static constexpr XMLElementRow known( const utf8* pName )
        {
            return XMLElementRow{ pName, nullptr, &readNothing, SW_FALSE, SW_FALSE, SW_FALSE, 0 };
        }
        /** @brief 읽어도 항목 수로 세지 않는 줄입니다(규칙 · 곡선처럼 그것만 있으면 빈 파일인 원소). */
        [[nodiscard]] constexpr XMLElementRow uncounted() const { return XMLElementRow{ _pName, _pfnAccept, _pRead, SW_FALSE, _bOnce, _bRequired, 0 }; }
        /** @brief 한 번만 적는 줄입니다(섹션 하나). 두 번 적으면 표가 오류로 알린다(`Xml.RepeatedElement`). */
        [[nodiscard]] constexpr XMLElementRow once() const { return XMLElementRow{ _pName, _pfnAccept, _pRead, _bCounted, SW_TRUE, _bRequired, 0 }; }
        /**
         * @brief 반드시 한 번 적는 줄입니다(규칙 섹션). 없으면 표가 오류로 알리고(`Xml.RequiredElementMissing`) 두 번 적어도 오류다.
         * @details 값이 데이터에만 있는 섹션이 빠진 파일이 C++ 기본값으로 열리지 않게 한다. 카탈로그마다 `_rulesCount` 를 세던 손 검사를 대신한다. 이름 줄에만 쓴다.
         */
        [[nodiscard]] constexpr XMLElementRow required() const { return XMLElementRow{ _pName, _pfnAccept, _pRead, _bCounted, SW_TRUE, SW_TRUE, 0 }; }

        /** @brief 이름 @p pName 의 원소가 이 줄의 것이면 true 입니다. 이름 줄은 `XMLNode::isSameName` 으로 비교한다. */
        [[nodiscard]] bool isRowElement( const utf8* pName ) const { return _pName != nullptr ? XMLNode::isSameName( pName, _pName ) : _pfnAccept( pName ); }
        /** @brief @p node 와 그 뒤 형제 가운데 이 줄의 첫 원소입니다. 없으면 빈 노드입니다. */
        [[nodiscard]] XMLNode findFrom( XMLNode node ) const
        {
            while ( node && isRowElement( node.getName() ) == false )
            {
                node = node.findNextSibling();
            }
            return node;
        }

    private:
        [[nodiscard]] static bool readNothing( TReader&, const XMLNode&, ValidationContext& ) { return true; }
        template <auto pFirst, auto... listRest>
        [[nodiscard]] static bool readThrough( TReader& reader, const XMLNode& node, ValidationContext& context )
        {
            if constexpr ( std::is_member_function_pointer_v<decltype( pFirst )> )
            {
                static_assert( sizeof...( listRest ) == 0, "a read function is the whole row" );
                return ( reader.*pFirst )( node, context );
            }
            else if constexpr ( std::is_member_object_pointer_v<decltype( pFirst )> == false )
            {
                static_assert( sizeof...( listRest ) == 0, "a read function is the whole row" );
                return pFirst( reader, node, context );
            }
            else
            {
                return TValueRead::read( findMember<pFirst, listRest...>( reader ), node, context );
            }
        }
        template <auto pFirst, auto... listRest, typename TObject>
        [[nodiscard]] static auto& findMember( TObject& object )
        {
            if constexpr ( sizeof...( listRest ) == 0 )
                return object.*pFirst;
            else
                return findMember<listRest...>( object.*pFirst );
        }
    };
} // namespace sw
