/**
 * @file XMLElementValueRead.h
 * @brief 원소 아래 자식 원소를 "원소 이름 → 읽기" 표 한 벌로 읽는 표의 줄(`XMLElementRow`) · 칸 줄 목록(`XMLElementFieldList`) · 표 읽기(`XMLElementReadResult::readChildren` 들)의 몸통입니다. 읽는 쪽의 `.cpp` 만 include 합니다.
 * @details 유니티 `[XmlElement]` · 언리얼 `UPROPERTY` 처럼 자식 이름을 칸이나 읽기 함수에 붙인다(`if ( isNamed ) … else if` 사슬을 손으로 적지 않는다).
 *          순회 · 모르는 원소 오류(`Xml.UnknownElement`) · 되풀이 오류(`Xml.RepeatedElement`) · 빠진 필수 원소 오류(`Xml.RequiredElementMissing`) · 읽은 수 세기는 여기 한 곳이다.
 *          게임 카탈로그는 `XMLCatalogElement`(칸 읽기에 `GameCatalog` 를 더한 줄)와 루트 읽기(`XMLCatalogLoader::readInDocumentOrder`)를 이 위에 둔다.
 *          읽는 형식의 칸은 표에 적지 않고 선언 옆에 원소 이름을 적는다(`XMLElementFieldList`). 표에는 손 읽기 함수만 남는다.
 * @code
 *     using Element = XMLElementRow<StyleReader>;
 *     static constexpr Element kArrElement[] = {
 *         Element::of<&StyleReader::_theme>( "Theme" ).once(), // 설정 하나: 리플렉션 칸으로 읽는다
 *         Element::of<&StyleReader::readRule>( "Rule" ),       // 손 읽기 멤버 함수
 *     };
 *     return XMLElementReadResult::readChildren( reader, node, context, kArrElement, XMLSourceText::make( document ) ).isClean();
 * @endcode
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/ClosestName.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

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
        /** @brief 스스로 읽는 값(`load` 멤버, 예: 잠금 · 경험치 곡선)을 가립니다. 스키마만으로 읽으면 손 읽기 칸이 빈 채로 들어간다. */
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

    /** @brief 표에 없는 원소 오류에 붙일 비슷한 줄 이름입니다. */
    struct XMLElementRowNames
    {
        template <typename TRows>
        [[nodiscard]] static string makeHint( const utf8* pName, const TRows& elements )
        {
            ClosestName closest( pName );
            for ( const auto& element : elements )
            {
                if ( element._pName != nullptr ) // 받는 함수 줄(`accepting`)은 이름이 없다
                    closest.consider( element._pName );
            }
            return closest.makeHint();
        }
    };

    template <typename TReader, typename TValueRead>
    bool XMLElementRow<TReader, TValueRead>::isRowElement( const utf8* pName ) const
    {
        return _pfnAccept != nullptr ? _pfnAccept( pName ) : XMLNode::isSameName( pName, _pName );
    }

    template <typename TReader, typename TValueRead>
    XMLNode XMLElementRow<TReader, TValueRead>::findFrom( XMLNode node ) const
    {
        while ( node && isRowElement( node.getName() ) == false )
        {
            node = node.findNextSibling();
        }
        return node;
    }

    template <typename TReader, typename TValueRead>
    template <auto pFirst, auto... rests>
    bool XMLElementRow<TReader, TValueRead>::readThrough( TReader& reader, const XMLNode& node, ValidationContext& context )
    {
        if constexpr ( std::is_member_function_pointer_v<decltype( pFirst )> )
        {
            static_assert( sizeof...( rests ) == 0, "a read function is the whole row" );
            return ( reader.*pFirst )( node, context );
        }
        else if constexpr ( std::is_member_object_pointer_v<decltype( pFirst )> == false )
        {
            static_assert( sizeof...( rests ) == 0, "a read function is the whole row" );
            return pFirst( reader, node, context );
        }
        else
        {
            return TValueRead::read( findMember<pFirst, rests...>( reader ), node, context );
        }
    }

    template <typename TReader, typename TValueRead>
    template <auto pFirst, auto... rests, typename TObject>
    auto& XMLElementRow<TReader, TValueRead>::findMember( TObject& object )
    {
        if constexpr ( sizeof...( rests ) == 0 )
            return object.*pFirst;
        else
            return findMember<rests...>( object.*pFirst );
    }

    template <typename TReader, typename TValueRead>
    template <auto pField>
    XMLElementFieldValue<pField> XMLElementFieldList<TReader, TValueRead>::add( const utf8* pName )
    {
        return addRow<pField>( Row::template of<pField>( pName ) );
    }

    template <typename TReader, typename TValueRead>
    template <auto pField>
    XMLElementFieldValue<pField> XMLElementFieldList<TReader, TValueRead>::addUncounted( const utf8* pName )
    {
        return addRow<pField>( Row::template of<pField>( pName ).uncounted() );
    }

    template <typename TReader, typename TValueRead>
    template <auto pField>
    XMLElementFieldValue<pField> XMLElementFieldList<TReader, TValueRead>::addOnce( const utf8* pName )
    {
        return addRow<pField>( Row::template of<pField>( pName ).uncounted().once() );
    }

    template <typename TReader, typename TValueRead>
    template <auto pField>
    XMLElementFieldValue<pField> XMLElementFieldList<TReader, TValueRead>::addRequired( const utf8* pName )
    {
        return addRow<pField>( Row::template of<pField>( pName ).uncounted().required() );
    }

    template <typename TReader, typename TValueRead>
    template <auto pField>
    XMLElementFieldValue<pField> XMLElementFieldList<TReader, TValueRead>::addRow( const Row& row )
    {
        _listRow.push_back( row );
        return XMLElementFieldValue<pField>{};
    }

    template <typename TReader, typename TValueRead>
    template <size_t Count>
    XMLElementFieldList<TReader, TValueRead> XMLElementFieldList<TReader, TValueRead>::with( const Row ( &arrReadRow )[Count] ) const
    {
        XMLElementFieldList merged = *this;
        merged._listRow.insert( merged._listRow.end(), arrReadRow, arrReadRow + Count );
        return merged;
    }

    template <typename TReader, typename TRows>
    XMLElementReadResult XMLElementReadResult::readChildren( TReader& reader, const XMLNode& parent, ValidationContext& context, const TRows& elements,
                                                             const XMLSourceText& source )
    {
        XMLElementReadResult result = validateNames( parent, context, elements, source );
        for ( const XMLNode node : parent.children() )
        {
            for ( const auto& element : elements )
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

    template <typename TReader, typename TRows>
    XMLElementReadResult XMLElementReadResult::readChildrenInTableOrder( TReader& reader, const XMLNode& parent, ValidationContext& context,
                                                                         const TRows& elements, const XMLSourceText& source )
    {
        XMLElementReadResult result = validateNames( parent, context, elements, source );
        for ( const auto& element : elements )
        {
            for ( XMLNode node = element.findFrom( parent.findChild() ); node; node = element.findFrom( node.findNextSibling() ) )
            {
                addResult( result, element, element._pRead( reader, node, context ) );
            }
        }
        return result;
    }

    template <typename TReader, typename TRows>
    XMLElementReadResult XMLElementReadResult::readElement( TReader& reader, const XMLNode& node, ValidationContext& context, const TRows& elements,
                                                            const XMLSourceText& source )
    {
        XMLElementReadResult result = makeStarted( context );
        for ( const auto& element : elements )
        {
            if ( element.isRowElement( node.getName() ) )
            {
                addResult( result, element, element._pRead( reader, node, context ) );
                return result;
            }
        }
        reportUnknownRoot( context, source, node, XMLElementRowNames::makeHint( node.getName(), elements ) );
        ++result._failedCount;
        return result;
    }

    template <typename TRows>
    XMLElementReadResult XMLElementReadResult::validateNames( const XMLNode& parent, ValidationContext& context, const TRows& elements,
                                                              const XMLSourceText& source )
    {
        XMLElementReadResult result = makeStarted( context );
        for ( const XMLNode node : parent.children() )
        {
            bool bKnown = false;
            for ( const auto& element : elements )
            {
                bKnown = bKnown || element.isRowElement( node.getName() );
            }
            if ( bKnown )
                continue;
            reportUnknown( context, source, parent, node, XMLElementRowNames::makeHint( node.getName(), elements ) );
            ++result._failedCount;
        }
        for ( const auto& element : elements )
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
    void XMLElementReadResult::addResult( XMLElementReadResult& inoutResult, const XMLElementRow<TReader, TValueRead>& element, bool bRead )
    {
        if ( bRead == false )
            ++inoutResult._failedCount;
        else if ( element._bCounted == SW_TRUE )
            ++inoutResult._loadedCount;
    }
} // namespace sw
