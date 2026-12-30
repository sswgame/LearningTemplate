/**
 * @file XMLCatalogElement.h
 * @brief 카탈로그 루트의 "원소 이름 → 읽기" 표의 줄(`XMLCatalogElement`)과 루트 표 읽기(`XMLCatalogLoader::readInDocumentOrder` · `readInTableOrder`)의 몸통입니다. 카탈로그의 `.cpp` 만 include 합니다.
 * @details 언리얼 `UDataTable` 의 행 구조체 · Godot `Resource` 처럼 원소 분기를 손으로 적지 않는다(비교는 기억에 의존한다). 순회 · 모르는 원소 오류(`Xml.UnknownElement`) ·
 *          읽은 수 세기와 결과 형식은 엔진 표(`XMLElementValueRead.h` · `XMLElementReadResult`)가 하고, 여기는 카탈로그 칸 읽기(`GameCatalog` · `vector`)와 루트의 빈 파일 경고(`XMLCatalog.NoEntries`)만 더한다.
 *          id 참조("이 칸은 저 원소의 id")는 여기 없다. 쿠커도 읽는 데이터 표(`engine/settings/data_catalog_references.xml`, `DataCatalogReferenceRules`)에 적고,
 *          카탈로그 읽기(`XMLCatalogLoader`)가 루트 읽기 뒤에 본다. GameFramework 를 링크하지 않는 쿠커는 코드의 표를 볼 수 없다.
 *          카탈로그 키 표(`Scripts/generators/catalog_key_table.py`)가 이 표들을 글로 따라가 정의 형식이 어느 원소에 적히는지 안다. 모르는 꼴로 읽으면 빌드가 그 자리를 대고 멈춘다.
 *          칸(설정 하나 · `GameCatalog` · `vector`)이 받는 원소는 표가 아니라 칸의 선언 줄에 적는다(`XMLCatalogFieldList`) — 칸을 더할 때 고치는 곳이 그 한 줄이다.
 *          표에는 함수가 읽는 원소만 두고, `loadRoot` 안의 `static constexpr` 배열로 적는다(멤버 함수 안이라 비공개 함수의 포인터를 적을 수 있다).
 *          코드 옆 표를 `_base` 합치기 규칙(`Content/engine/resource/settings/data_catalog_inheritance.xml`)으로 대신하지 않는다. GameFramework 를 링크하지 않는 쿠커는 이 표를 볼 수 없다.
 * @code
 *     // GhostCatalog.h
 *     XMLCatalogFieldList<GhostCatalog> _elementRows{};
 *     GhostFlashlightDef             _flashlight{ _elementRows.add<&GhostCatalog::_flashlight>( "Flashlight" ) }; // 설정 하나: 다시 적으면 앞의 값을 잇지 않고 바꾼다
 *     GameCatalog<GhostDef>          _ghostCatalog{ _elementRows.add<&GhostCatalog::_ghostCatalog>( "Ghost" ) };  // GameCatalog · vector: 항목을 더한다
 *
 *     // GhostCatalog.cpp
 *     GhostCatalog::GhostCatalog() = default;
 *     XMLElementReadResult GhostCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
 *     {
 *         using Element = XMLCatalogElement<GhostCatalog>;
 *         static constexpr Element kArrElement[] = {
 *             Element::of<&GhostCatalog::loadRoom>( "Room" ), // 손 읽기
 *         };
 *         return XMLCatalogLoader::readInDocumentOrder( *this, root, context, _elementRows.with( kArrElement ) ); // 틀린 원소가 하나라도 있으면 로드 실패
 *     }
 * @endcode
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLElementValueRead.h"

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
        // 표의 칸(`GameCatalog` · `vector`)으로 읽는 줄은 읽은 뒤 자식을 받는 곳이 없다 — 칸이 아닌 자식 원소는 `readInto` 가 오류로 알린다.
        template <typename TDef>
        [[nodiscard]] static bool read( GameCatalog<TDef>& outCatalog, const XMLNode& node, ValidationContext& context )
        {
            return GameDataXML::readInto( node, context, outCatalog );
        }
        template <typename TDef>
        [[nodiscard]] static bool read( vector<TDef>& outList, const XMLNode& node, ValidationContext& context )
        {
            return GameDataXML::readInto( node, context, outList );
        }
        template <typename TDef>
        [[nodiscard]] static bool read( TDef& outSetting, const XMLNode& node, ValidationContext& context )
        {
            return XMLElementValueRead::read( outSetting, node, context );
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

    template <typename TCatalog, typename TRows>
    XMLElementReadResult XMLCatalogLoader::readInDocumentOrder( TCatalog& catalog, const XMLCatalogRoot& root, ValidationContext& context, const TRows& arrElement )
    {
        return finishRoot( root._node, context, XMLElementReadResult::readChildren( catalog, root._node, context, arrElement, root._source ), arrElement );
    }

    template <typename TCatalog, typename TRows>
    XMLElementReadResult XMLCatalogLoader::readInTableOrder( TCatalog& catalog, const XMLCatalogRoot& root, ValidationContext& context, const TRows& arrElement )
    {
        return finishRoot( root._node, context, XMLElementReadResult::readChildrenInTableOrder( catalog, root._node, context, arrElement, root._source ), arrElement );
    }

    template <typename TRows>
    XMLElementReadResult XMLCatalogLoader::finishRoot( const XMLNode& root, ValidationContext& context, XMLElementReadResult result, const TRows& arrElement )
    {
        // 틀린 원소가 있으면 그 오류가 이미 까닭을 말했다. 정말 적은 것이 없을 때만 알린다.
        if ( result.getLoadedCount() == 0 && result.isClean() )
        {
            for ( const auto& element : arrElement )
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
