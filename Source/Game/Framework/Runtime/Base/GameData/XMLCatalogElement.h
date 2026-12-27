/**
 * @file XMLCatalogElement.h
 * @brief 카탈로그 루트의 "원소 이름 → 읽기" 표의 줄(`XMLCatalogElement`)과 루트 표 읽기(`XMLCatalogLoader::readInDocumentOrder` · `readInTableOrder`)의 몸통입니다. 카탈로그의 `.cpp` 만 include 합니다.
 * @details 언리얼 `UDataTable` 의 행 구조체 · Godot `Resource` 처럼 원소 분기를 손으로 적지 않는다(비교는 기억에 의존한다). 순회 · 모르는 원소 오류(`Xml.UnknownElement`) ·
 *          읽은 수 세기와 결과 형식은 엔진 표(`XMLElementRow.h` · `XMLElementReadResult`)가 하고, 여기는 카탈로그 칸 읽기(`GameCatalog` · `vector`)와 루트의 빈 파일 경고(`XMLCatalog.NoEntries`)만 더한다.
 *          id 참조("이 칸은 저 원소의 id")는 여기 없다. 쿠커도 읽는 데이터 표(`engine/settings/data_catalog_references.xml`, `DataCatalogReferenceRules`)에 적고,
 *          카탈로그 읽기(`XMLCatalogLoader`)가 루트 읽기 뒤에 본다. 게임 모듈을 올리기 전에 도는 쿠킹은 코드의 표를 볼 수 없다.
 *          표는 `loadRoot` 안의 `static constexpr` 배열로 둔다. 멤버 함수 안이라 비공개 칸의 멤버 포인터를 적을 수 있고, 클래스 안의 정적 초기화는 완전한 클래스 문맥이 아니라 쓸 수 없다.
 *          코드 옆 표를 `_base` 합치기 규칙(`Content/engine/resource/settings/data_catalog_inheritance.xml`)으로 대신하지 않는다. 쿠킹이 게임 모듈을 올리기 전에 돌아 이 표를 볼 수 없다.
 * @code
 *     XMLElementReadResult GhostCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
 *     {
 *         using Element = XMLCatalogElement<GhostCatalog>;
 *         static constexpr Element kArrElement[] = {
 *             Element::of<&GhostCatalog::_flashlight>( "Flashlight" ),    // 설정 하나: 다시 적으면 앞의 값을 잇지 않고 바꾼다
 *             Element::of<&GhostCatalog::_ghostCatalog>( "Ghost" ),       // GameCatalog · vector: 항목을 더한다
 *             Element::of<&GhostCatalog::_rules, &Rules::_hook>( "Hook" ), // 칸 안의 칸
 *             Element::of<&GhostCatalog::loadRoom>( "Room" ),             // 손 읽기
 *         };
 *         return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement ); // 틀린 원소가 하나라도 있으면 로드 실패
 *     }
 * @endcode
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLElementRow.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogRoot.h"

namespace sw
{
    /**
     * @struct GameDataValueReader
     * @brief 카탈로그 표의 칸 읽기입니다. 엔진 표의 칸 읽기(`XMLElementValueRead`)에 `GameCatalog` · `vector` 칸(항목을 더한다, `GameDataXML::readInto`)을 더합니다.
     */
    struct GameDataValueReader
    {
        template <typename TDef>
        [[nodiscard]] static bool read( GameCatalog<TDef>& outCatalog, const XMLNode& node, ValidationContext& context )
        {
            const bool bKnownChildren = hasOnlyDefChildren<TDef>( node, context );
            return GameDataXML::readInto( node, context, outCatalog ) && bKnownChildren;
        }
        template <typename TDef>
        [[nodiscard]] static bool read( vector<TDef>& outList, const XMLNode& node, ValidationContext& context )
        {
            const bool bKnownChildren = hasOnlyDefChildren<TDef>( node, context );
            return GameDataXML::readInto( node, context, outList ) && bKnownChildren;
        }
        template <typename TDef>
        [[nodiscard]] static bool read( TDef& outSetting, const XMLNode& node, ValidationContext& context )
        {
            return XMLElementValueRead::read( outSetting, node, context );
        }

    private:
        /**
         * @brief 표의 칸이 읽는 정의 줄 @p node 에 칸이 아닌 자식 원소가 없으면 true 입니다. 있으면 하나마다 오류(`Xml.UnknownElement`)를 적습니다.
         * @details 표의 칸(`GameCatalog` · `vector`)으로 읽는 줄은 읽은 뒤 자식을 받는 곳이 없다. 스키마 읽기(`XMLFields::readProperties`)는 속성만 보아, 오타 난 자식 원소가
         *          말없이 버려졌다. 스스로 읽는 정의(`load` 멤버)는 제 읽기가 자식을 본다. 줄을 손으로 읽는 카탈로그(`loadX` 줄)는 제 자식 표로 알린다.
         */
        template <typename TDef>
        [[nodiscard]] static bool hasOnlyDefChildren( const XMLNode& node, ValidationContext& context )
        {
            if constexpr ( XMLElementValueRead::HasOwnRead<TDef>::value )
                return true;
            else
                return XMLFields::hasOnlyFieldChildren<TDef>( node, context );
        }
    };

    /** @brief 카탈로그 루트나 정의 원소 아래의 원소 한 종류입니다(엔진 표의 줄에 카탈로그 칸 읽기를 붙인 것). */
    template <typename TCatalog>
    using XMLCatalogElement = XMLElementRow<TCatalog, GameDataValueReader>;

    /**
     * @struct XMLCatalogEntryReader
     * @brief 정의를 손으로 읽어 카탈로그 칸 하나(`GameCatalog<TDef>`)에 더하는 표 읽기가 받는 것입니다. 경로와 원문(`_source`)은 오류에 `경로:줄:` 을 단다.
     * @details 읽기는 `bool ( XMLCatalogEntryReader<TDef>&, const XMLNode&, ValidationContext& )` 정적 함수(`XMLCatalogElement<…>::of<&함수>`)라 `.cpp` 의 `XxxInternal` 에 둔다.
     *          카탈로그의 `load` 가 비공개 칸을 넘겨 주므로 읽기 함수가 카탈로그 비공개에 닿으려고 함수 안 지역 형식이 될 까닭이 없다.
     *          칸이 둘 이상이거나(슬롯 · 점유) 읽는 동안 따로 모으는 목록이 있는 카탈로그(꾸미기 스키마)는 제 읽기 형식을 둔다.
     */
    template <typename TDef>
    struct XMLCatalogEntryReader
    {
        GameCatalog<TDef>&   _catalog;
        const XMLSourceText& _source;

        /** @brief 원소 한 종류만 받는 루트 @p root 의 `<pName>` 마다 @p ReadEntry 로 읽어 @p outCatalog 에 더합니다. 다른 원소는 표가 오류로 남긴다. */
        template <auto ReadEntry>
        [[nodiscard]] static XMLElementReadResult readRoot( GameCatalog<TDef>& outCatalog, const XMLNode& root, const utf8* pName, ValidationContext& context, const XMLSourceText& source )
        {
            using Element                      = XMLCatalogElement<XMLCatalogEntryReader>;
            const Element         arrElement[] = { Element::template of<ReadEntry>( pName ) };
            XMLCatalogEntryReader reader{ outCatalog, source };
            return XMLElementReadResult::readChildren( reader, root, context, arrElement, source );
        }
    };

    template <typename TCatalog, size_t Count>
    XMLElementReadResult XMLCatalogLoader::readInDocumentOrder( TCatalog& catalog, const XMLCatalogRoot& root, ValidationContext& context, const XMLCatalogElement<TCatalog> ( &arrElement )[Count] )
    {
        return finishRoot( root._node, context, XMLElementReadResult::readChildren( catalog, root._node, context, arrElement, root._source ), arrElement );
    }

    template <typename TCatalog, size_t Count>
    XMLElementReadResult XMLCatalogLoader::readInTableOrder( TCatalog& catalog, const XMLCatalogRoot& root, ValidationContext& context, const XMLCatalogElement<TCatalog> ( &arrElement )[Count] )
    {
        return finishRoot( root._node, context, XMLElementReadResult::readChildrenInTableOrder( catalog, root._node, context, arrElement, root._source ), arrElement );
    }

    template <typename TCatalog, size_t Count>
    XMLElementReadResult XMLCatalogLoader::finishRoot( const XMLNode& root, ValidationContext& context, XMLElementReadResult result, const XMLCatalogElement<TCatalog> ( &arrElement )[Count] )
    {
        // 틀린 원소가 있으면 그 오류가 이미 까닭을 말했다. 정말 적은 것이 없을 때만 알린다.
        if ( result.getLoadedCount() == 0 && result.isClean() )
        {
            for ( const XMLCatalogElement<TCatalog>& element : arrElement )
            {
                if ( element._bCounted == SW_TRUE )
                {
                    reportNoEntries( context, root.getName() );
                    break;
                }
            }
        }
        return result;
    }
} // namespace sw
