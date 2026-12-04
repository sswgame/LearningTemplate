/**
 * @file XMLCatalogRoot.h
 * @brief 카탈로그 루트 읽기(`loadRoot`)가 받는 루트 원소입니다. 루트의 속성은 읽고, 자식 원소는 표(`XMLCatalogReadResult`)로만 돈다.
 * @details 2026-11-07 카탈로그 68 곳이 루트 자식을 저마다 손으로 고르면서 대소문자 판정 · 모르는 원소 처리 · 로그 id 가 갈렸다. 그 뒤 린트(catalog-root)가 `root.findChild` 고리를
 *          막았지만 변수 이름만 바꿔도 빠져나갔다. 이제 루트 읽기는 `XMLNode` 가 아니라 이 형식을 받는다 — `findChild` 가 없어 손으로 도는 모양을 쓸 수 없고,
 *          자식을 도는 길은 friend 인 `XMLCatalogReadResult::readInDocumentOrder` · `readInTableOrder` 뿐이다(언리얼 `UDataTable` 행 구조체처럼 원소 분기를 손으로 적지 않는다).
 *          정말 루트를 손으로 읽어야 하는 자리(원소 이름이 리플렉션 표에서 나오는 설정, 한 원소만 골라 보는 편집기 데이터)는 이름 붙은 입구 `getRawNode` 를 쓴다 —
 *          찾으면 그 자리가 곧 예외 목록이다.
 *          루트는 `XMLCatalogLoader` 가 만들어 넘긴다. 카탈로그를 거치지 않고 자기 문서를 여는 읽기(`XMLReadUtil::loadRoot`)는 이 형식을 만들어 표를 돌린다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"

#include <initializer_list>

namespace sw
{
    struct XMLCatalogReadResult;

    /**
     * @class XMLCatalogRoot
     * @brief 루트 원소 하나입니다. 이름과 속성은 읽고, 자식 원소는 표 읽기만 돈다. 부른 쪽이 쥔 노드를 가리키므로 루트 읽기 동안만 산다.
     */
    class XMLCatalogRoot
    {
    public:
        /** @brief 문서 @p document 의 루트 @p node 입니다. 표의 이름 오류는 문서의 원문으로 줄을 센다(경로는 문맥의 출처 이름). */
        XMLCatalogRoot( const XMLDocument& document, const XMLNode& node )
            : _node( node )
            , _source( XMLSourceText::of( document ) )
        {
        }
        /** @brief 다른 문서 안에 든 원소를 루트로 읽습니다. 원문을 모르면 @p source 를 비워 넘긴다(줄 없음). */
        XMLCatalogRoot( const XMLNode& node, const XMLSourceText& source )
            : _node( node )
            , _source( source )
        {
        }

        [[nodiscard]] const utf8* getName() const { return _node.getName(); }
        [[nodiscard]] const utf8* findAttribute( const utf8* pName ) const { return _node.findAttribute( pName ); }
        [[nodiscard]] string_view getAttributeText( const utf8* pName ) const { return _node.getAttributeText( pName ); }
        /** @brief `XMLNode::readAttribute` 와 같습니다. */
        template <typename T>
        [[nodiscard]] bool readAttribute( const utf8* pName, Requirement requirement, optional<T>& outValue, ValidationContext& context ) const
        {
            return _node.readAttribute( pName, requirement, outValue, context );
        }
        /** @brief `XMLNode::readAttributeInRange` 와 같습니다. */
        template <typename T>
        [[nodiscard]] bool readAttributeInRange( const utf8* pName, Requirement requirement, T minValue, T maxValue, T& inoutValue, ValidationContext& context ) const
        {
            return _node.readAttributeInRange( pName, requirement, minValue, maxValue, inoutValue, context );
        }
        /** @brief 루트의 속성을 새 리플렉션 구조체로 읽어 돌려줍니다(`XMLFields::readProperties<TDef>` — 속성만 본다). */
        template <typename TDef>
        [[nodiscard]] PropertyReadResult<TDef> readProperties( ValidationContext& context, std::initializer_list<string_view> listHandRead = {} ) const
        {
            return XMLFields::readProperties<TDef>( _node, context, listHandRead );
        }
        /** @brief 루트의 속성을 @p inoutDef 위에 읽습니다(`XMLFields::overlayProperties`). 카탈로그 자신이 스키마인 곳(`*this`)이 쓴다 — 카탈로그 읽기가 새 값에 부르므로 지금 값은 기본값이다. */
        template <typename TDef>
        [[nodiscard]] bool overlayProperties( TDef& inoutDef, ValidationContext& context, std::initializer_list<string_view> listHandRead = {} ) const
        {
            return XMLFields::overlayProperties( _node, inoutDef, context, listHandRead );
        }

        /** @brief 표로 적을 수 없는 손 읽기의 입구입니다. 부르는 자리마다 왜 표가 아닌지 한 줄 적는다. */
        [[nodiscard]] const XMLNode& getRawNode() const { return _node; }
        /** @brief 루트를 읽은 원문입니다. 루트 읽기 안에서 자식 원소 아래를 다시 표로 읽는 곳이 넘긴다. */
        [[nodiscard]] const XMLSourceText& getSource() const { return _source; }

    private:
        friend struct XMLCatalogReadResult;

        const XMLNode& _node;
        XMLSourceText  _source;
    };
} // namespace sw
