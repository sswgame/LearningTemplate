/**
 * @file XMLCatalogReadResult.h
 * @brief 카탈로그 루트의 "원소 이름 → 읽기" 를 표 한 벌로 적는 형식입니다. 카탈로그의 `.cpp` 만 include 합니다.
 * @details 언리얼 `UDataTable` 의 행 구조체 · Godot `Resource` 처럼 원소 분기를 손으로 적지 않는다(비교는 기억에 의존한다). 순회 · 모르는 원소 오류(`Xml.UnknownElement`) ·
 *          읽은 수 세기는 엔진 표(`XMLElementReadResult.h`)가 하고, 여기는 카탈로그 칸 읽기(`GameCatalog` · `vector`)와 루트의 빈 파일 경고(`XMLCatalog.NoEntries`)만 더한다.
 *          id 참조("이 칸은 저 원소의 id")는 여기 없다 — 쿠커도 읽는 데이터 표(`engine/settings/datacatalogreferences.xml`, `DataCatalogReferenceRules`)에 적고,
 *          카탈로그 읽기(`XMLCatalogLoader`)가 루트 읽기 뒤에 본다. 예전 멤버 포인터 표는 게임 모듈을 올리기 전에 도는 쿠킹이 볼 수 없었고 깨져도 로드가 성공했다.
 *          표는 `loadRoot` 안의 `static constexpr` 배열로 둔다. 멤버 함수 안이라 비공개 칸의 멤버 포인터를 적을 수 있고, 클래스 안의 정적 초기화는 완전한 클래스 문맥이 아니라 쓸 수 없다.
 *          코드 옆 표를 `_base` 합치기 규칙(`Content/engine/settings/datacataloginheritance.xml`)으로 대신하지 않는다 — 쿠킹이 게임 모듈을 올리기 전에 돌아 이 표를 볼 수 없다.
 * @code
 *     CatalogReadResult GhostCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
 *     {
 *         using Element = XMLCatalogElement<GhostCatalog>;
 *         static constexpr Element kArrElement[] = {
 *             Element::of<&GhostCatalog::_flashlight>( "Flashlight" ),    // 설정 하나: 다시 적으면 앞의 값을 잇지 않고 바꾼다
 *             Element::of<&GhostCatalog::_ghostCatalog>( "Ghost" ),       // GameCatalog · vector: 항목을 더한다
 *             Element::of<&GhostCatalog::_rules, &Rules::_hook>( "Hook" ), // 칸 안의 칸
 *             Element::of<&GhostCatalog::loadRoom>( "Room" ),             // 손 읽기
 *         };
 *         return XMLCatalogReadResult::readInDocumentOrder( *this, root, context, kArrElement ); // 틀린 원소가 하나라도 있으면 로드 실패
 *     }
 * @endcode
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogRoot.h"

namespace sw
{
    /**
     * @struct GameDataValueRead
     * @brief 카탈로그 표의 칸 읽기입니다. 엔진 표의 칸 읽기(`XMLElementValueRead`)에 `GameCatalog` · `vector` 칸(항목을 더한다, `GameDataXML::readInto`)을 더합니다.
     */
    struct GameDataValueRead
    {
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
    using XMLCatalogElement = XMLElementRow<TCatalog, GameDataValueRead>;

    /**
     * @brief 카탈로그 루트를 표로 읽는 쪽입니다. 자식 원소 읽기(`readChildren` · `readChildrenInTableOrder`)와 결과 칸은 엔진 표(`XMLElementReadResult`) 그대로이고,
     *        여기는 루트 읽기와 빈 파일 경고(`XMLCatalog.NoEntries`)만 더합니다.
     */
    struct SW_GAME_API XMLCatalogReadResult : XMLElementReadResult
    {
        // 문서 순서는 원소끼리 서로 보지 않는 카탈로그, 표 순서는 뒤 줄이 앞 줄을 읽는 동안 찾아보는 카탈로그(줍는 것 → 능력)가 쓴다.
        /** @brief 루트의 자식 원소를 적힌 순서대로 읽습니다. */
        template <typename TCatalog, size_t Count>
        [[nodiscard]] static XMLCatalogReadResult readInDocumentOrder( TCatalog& catalog, const XMLCatalogRoot& root, ValidationContext& context, const XMLCatalogElement<TCatalog> ( &arrElement )[Count] )
        {
            const XMLCatalogReadResult result{ readChildren( catalog, root._node, context, arrElement, root._source ) };
            reportIfEmpty( root._node, context, result, arrElement );
            return result;
        }
        /** @brief 표의 줄 순서대로, 같은 줄의 원소는 적힌 순서대로 읽습니다. 파일 안의 순서와 상관없이 앞 줄이 먼저 다 읽힙니다. */
        template <typename TCatalog, size_t Count>
        [[nodiscard]] static XMLCatalogReadResult readInTableOrder( TCatalog& catalog, const XMLCatalogRoot& root, ValidationContext& context, const XMLCatalogElement<TCatalog> ( &arrElement )[Count] )
        {
            const XMLCatalogReadResult result{ readChildrenInTableOrder( catalog, root._node, context, arrElement, root._source ) };
            reportIfEmpty( root._node, context, result, arrElement );
            return result;
        }

        /**
         * @brief 루트 읽기가 돌려줄 결과입니다. 로더는 틀린 원소가 하나라도 있으면 로드 실패로 본다(`CatalogReadResult::isLoaded`).
         * @details shortcut: 수가 공개인 이 형식은 옛 `return result._loadedCount;` 를 위해 남았다. 물결 1S 가 읽기 두 함수의 반환을 `CatalogReadResult` 로 바꾸면 이 변환은 지운다.
         */
        operator CatalogReadResult() const { return CatalogReadResult{ _loadedCount, _failedCount }; }

    private:
        template <typename TCatalog, size_t Count>
        static void reportIfEmpty( const XMLNode& root, ValidationContext& context, const XMLCatalogReadResult& result, const XMLCatalogElement<TCatalog> ( &arrElement )[Count] )
        {
            // 틀린 원소가 있으면 그 오류가 이미 까닭을 말했다. 정말 적은 것이 없을 때만 알린다.
            if ( result._loadedCount > 0 || result._failedCount > 0 )
                return;
            for ( const XMLCatalogElement<TCatalog>& element : arrElement )
            {
                if ( element._bCounted == SW_TRUE )
                {
                    reportNoEntries( context, root.getName() );
                    return;
                }
            }
        }
        /** @brief 세는 원소를 하나도 읽지 못한 파일을 @p context 에 경고로 적습니다(`XMLCatalog.NoEntries`). 호출한 쪽은 0 을 실패로 받습니다. */
        static void reportNoEntries( ValidationContext& context, const utf8* pRootName );
    };
} // namespace sw
