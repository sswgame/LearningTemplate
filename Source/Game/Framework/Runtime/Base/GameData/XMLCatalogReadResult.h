/**
 * @file XMLCatalogReadResult.h
 * @brief 카탈로그 루트의 "원소 이름 → 읽기" 를 표 한 벌로 적는 형식입니다. 카탈로그의 `.cpp` 만 include 합니다.
 * @details 언리얼 `UDataTable` 의 행 구조체 · Godot `Resource` 처럼 원소 분기를 손으로 적지 않는다(비교는 기억에 의존한다). 순회 · 모르는 원소 오류(`Xml.UnknownElement`) ·
 *          읽은 수 세기 · 빈 파일 경고(`XMLCatalog.NoEntries`)는 여기 한 곳이다 — 파일마다 로그 id 와 대소문자 판정이 갈리던 것을 합쳤다.
 *          id 참조("이 칸은 저 원소의 id")는 여기 없다 — 쿠커도 읽는 데이터 표(`engine/settings/datacatalogreferences.xml`, `DataCatalogReferenceRules`)에 적고,
 *          카탈로그 읽기(`XMLCatalogLoader`)가 루트 읽기 뒤에 본다. 예전 멤버 포인터 표는 게임 모듈을 올리기 전에 도는 쿠킹이 볼 수 없었고 깨져도 로드가 성공했다.
 *          표는 `loadRoot` 안의 `static constexpr` 배열로 둔다. 멤버 함수 안이라 비공개 칸의 멤버 포인터를 적을 수 있고, 클래스 안의 정적 초기화는 완전한 클래스 문맥이 아니라 쓸 수 없다.
 *          코드 옆 표를 `_base` 합치기 규칙(`Content/engine/settings/datacataloginheritance.xml`)으로 대신하지 않는다 — 쿠킹이 게임 모듈을 올리기 전에 돌아 이 표를 볼 수 없다.
 * @code
 *     uint32 GhostCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
 *     {
 *         using Element = XMLCatalogElement<GhostCatalog>;
 *         static constexpr Element kArrElement[] = {
 *             Element::of<&GhostCatalog::_flashlight>( "Flashlight" ),    // 설정 하나: 다시 적으면 앞의 값을 잇지 않고 바꾼다
 *             Element::of<&GhostCatalog::_ghostCatalog>( "Ghost" ),       // GameCatalog · vector: 항목을 더한다
 *             Element::of<&GhostCatalog::_rules, &Rules::_hook>( "Hook" ), // 칸 안의 칸
 *             Element::of<&GhostCatalog::loadRoom>( "Room" ),             // 손 읽기
 *         };
 *         const XMLCatalogReadResult result = XMLCatalogReadResult::readInDocumentOrder( *this, root, context, kArrElement );
 *         return result._loadedCount;
 *     }
 * @endcode
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"

#include "Engine/Serialization/XML/XMLDocument.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogRoot.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include <type_traits>
#include <utility>

namespace sw
{
    template <typename TCatalog>
    struct XMLCatalogElement;

    /** @brief 표 읽기의 결과입니다. 항목 수로 답하는 루트 읽기는 `_loadedCount` 를, 틀린 원소가 있으면 파일 전체를 물리는 루트 읽기는 `isClean` 을 봅니다. */
    struct SW_GAME_API XMLCatalogReadResult
    {
        uint32 _loadedCount{ 0 }; ///< 읽기에 성공한 원소 중 세는 줄(`uncounted` 가 아닌 줄)의 수
        uint32 _failedCount{ 0 }; ///< 읽지 못한 원소와 모르는 이름의 원소 수

        [[nodiscard]] bool isClean() const { return _failedCount == 0; }

        // 표를 돌리는 쪽입니다.
        // 문서 순서는 원소끼리 서로 보지 않는 카탈로그, 표 순서는 뒤 줄이 앞 줄을 읽는 동안 찾아보는 카탈로그(줍는 것 → 능력)가 쓴다.
        /** @brief 자식 원소를 적힌 순서대로 읽습니다. 이름은 `XMLNode::isSameName` 으로 비교합니다(대소문자 무시). */
        template <typename TCatalog, size_t Count>
        [[nodiscard]] static XMLCatalogReadResult readInDocumentOrder( TCatalog& catalog, const XMLCatalogRoot& root, ValidationContext& context, const XMLCatalogElement<TCatalog> ( &arrElement )[Count] )
        {
            XMLCatalogReadResult result = readChildren( catalog, root._node, context, arrElement );
            reportIfEmpty( root._node, context, result, arrElement );
            return result;
        }

        /**
         * @brief 원소 @p parent 의 자식(정의 안의 섹션 · 목록 원소)을 같은 표로 적힌 순서대로 읽습니다. 루트 읽기와 달리 빈 경고는 없습니다(자식은 없어도 된다).
         * @details 표에 없는 이름은 `Xml.UnknownElement`, `once` 줄을 두 번 적으면 `Xml.RepeatedElement` 이고 모두 실패로 셉니다. 유니티 `[XmlElement]` · 언리얼 `UPROPERTY` 처럼 자식 이름을 칸에 붙인다.
         *          @p sourceLabel 을 주면 이름 오류를 그 출처로 적는다. 한 문맥에 여러 파일을 모으는 읽기(외형)가 파일 이름을 넘긴다.
         */
        template <typename TReader, size_t Count>
        [[nodiscard]] static XMLCatalogReadResult readChildren( TReader& reader, const XMLNode& parent, ValidationContext& context, const XMLCatalogElement<TReader> ( &arrElement )[Count],
                                                                string_view sourceLabel = {} )
        {
            XMLCatalogReadResult result = validateNames( parent, context, arrElement, sourceLabel );
            for ( XMLNode node = parent.findChild(); node; node = node.findNextSibling() )
            {
                for ( const XMLCatalogElement<TReader>& element : arrElement )
                {
                    if ( node.isNamed( element._pName ) )
                    {
                        addResult( result, element, element._pRead( reader, node, context ) );
                        break;
                    }
                }
            }
            return result;
        }

        /** @brief 표의 줄 순서대로, 같은 줄의 원소는 적힌 순서대로 읽습니다. 파일 안의 순서와 상관없이 앞 줄이 먼저 다 읽힙니다. */
        template <typename TCatalog, size_t Count>
        [[nodiscard]] static XMLCatalogReadResult readInTableOrder( TCatalog& catalog, const XMLCatalogRoot& root, ValidationContext& context, const XMLCatalogElement<TCatalog> ( &arrElement )[Count] )
        {
            XMLCatalogReadResult result = readChildrenInTableOrder( catalog, root._node, context, arrElement );
            reportIfEmpty( root._node, context, result, arrElement );
            return result;
        }
        /** @brief `readChildren` 의 표 순서 버전입니다. 뒤 줄이 앞 줄의 결과를 찾아보는 정의(부품 → 상태)가 씁니다. */
        template <typename TReader, size_t Count>
        [[nodiscard]] static XMLCatalogReadResult readChildrenInTableOrder( TReader& reader, const XMLNode& parent, ValidationContext& context, const XMLCatalogElement<TReader> ( &arrElement )[Count],
                                                                            string_view sourceLabel = {} )
        {
            XMLCatalogReadResult result = validateNames( parent, context, arrElement, sourceLabel );
            for ( const XMLCatalogElement<TReader>& element : arrElement )
            {
                for ( XMLNode node = parent.findChild( element._pName ); node; node = node.findNextSibling( element._pName ) )
                {
                    addResult( result, element, element._pRead( reader, node, context ) );
                }
            }
            return result;
        }

        /**
         * @brief 원소 @p node 하나를 표에서 이름이 같은 줄로 읽습니다. 부모 없이 받은 원소(문서 루트 이름으로 데이터 종류를 고르는 묶음)가 씁니다.
         * @details 표에 없는 이름은 `Xml.UnknownElement` 이고 실패로 셉니다. @p sourceLabel 은 `readChildren` 과 같습니다.
         */
        template <typename TReader, size_t Count>
        [[nodiscard]] static XMLCatalogReadResult readElement( TReader& reader, const XMLNode& node, ValidationContext& context, const XMLCatalogElement<TReader> ( &arrElement )[Count],
                                                               string_view sourceLabel = {} )
        {
            XMLCatalogReadResult result;
            for ( const XMLCatalogElement<TReader>& element : arrElement )
            {
                if ( node.isNamed( element._pName ) )
                {
                    addResult( result, element, element._pRead( reader, node, context ) );
                    return result;
                }
            }
            reportUnknownElement( context, node.getName(), sourceLabel );
            ++result._failedCount;
            return result;
        }

    private:
        /** @brief 표에 없는 이름의 원소와 두 번 적은 `once` 원소를 모두 알리고 그 수만큼 실패로 세어 시작합니다. */
        template <typename TCatalog, size_t Count>
        [[nodiscard]] static XMLCatalogReadResult validateNames( const XMLNode& root, ValidationContext& context, const XMLCatalogElement<TCatalog> ( &arrElement )[Count],
                                                                 string_view sourceLabel = {} )
        {
            const utf8* arrName[Count];
            for ( size_t index = 0; index < Count; ++index )
            {
                arrName[index] = arrElement[index]._pName;
            }
            const string previousLabel = context.getSourceLabel();
            if ( sourceLabel.empty() == false )
                context.setSource( 0, sourceLabel );
            vector<const utf8*>  listUnknown;
            XMLCatalogReadResult result;
            result._failedCount = root.collectUnknownChildren( arrName, static_cast<uint32>( Count ), listUnknown );
            if ( result._failedCount > 0 )
                (void)root.reportUnknownChildren( arrName, static_cast<uint32>( Count ), context );
            for ( const XMLCatalogElement<TCatalog>& element : arrElement )
            {
                const XMLNode first = element._bOnce == SW_TRUE ? root.findChild( element._pName ) : XMLNode{};
                if ( first && first.findNextSibling( element._pName ) )
                {
                    reportRepeated( context, root.getName(), element._pName );
                    ++result._failedCount;
                }
            }
            if ( sourceLabel.empty() == false )
                context.setSource( 0, previousLabel );
            return result;
        }
        template <typename TCatalog>
        static void addResult( XMLCatalogReadResult& inoutResult, const XMLCatalogElement<TCatalog>& element, bool bRead )
        {
            if ( bRead == false )
                ++inoutResult._failedCount;
            else if ( element._bCounted == SW_TRUE )
                ++inoutResult._loadedCount;
        }
        template <typename TCatalog, size_t Count>
        static void reportIfEmpty( const XMLNode& root, ValidationContext& context, const XMLCatalogReadResult& result, const XMLCatalogElement<TCatalog> ( &arrElement )[Count] )
        {
            // 틀린 원소가 있으면 그 오류가 이미 까닭을 말했다 — 정말 적은 것이 없을 때만 알린다.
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
        /** @brief 한 번만 적는 원소를 되풀이했다고 @p context 에 오류로 적습니다(`Xml.RepeatedElement`). 둘째 것이 앞의 값을 말없이 덮지 않게 한다. */
        static void reportRepeated( ValidationContext& context, const utf8* pParentName, const utf8* pName );
        /** @brief 부모 없이 받은 원소 @p pName 이 표에 없다고 @p context 에 오류로 적습니다(`Xml.UnknownElement`). */
        static void reportUnknownElement( ValidationContext& context, const utf8* pName, string_view sourceLabel );
    };
} // namespace sw

namespace sw
{
    /**
     * @struct XMLCatalogElement
     * @brief 카탈로그 루트나 정의 원소 아래의 원소 한 종류입니다. `of` 가 칸의 형식으로 읽기를 고릅니다.
     * @details `GameCatalog` · `vector` 칸은 항목을 더하고(`GameDataXML::readInto`), 그 밖의 칸은 설정 하나(`readValue` — 읽기에 성공해야 바꾼다)다.
     *          `bool ( const XMLNode&, ValidationContext& )` 멤버 함수와 `bool ( TCatalog&, const XMLNode&, ValidationContext& )` 함수는 손 읽기다.
     */
    template <typename TCatalog>
    struct XMLCatalogElement
    {
        using ReadFunction = bool ( * )( TCatalog&, const XMLNode&, ValidationContext& );

        const utf8*            _pName;
        ReadFunction           _pRead;
        uint8                  _bCounted : 1;
        uint8                  _bOnce    : 1;
        [[maybe_unused]] uint8 _reserved : 6;

        /** @brief 칸(또는 칸 안의 칸을 따라간 경로)이나 손 읽기 함수를 읽는 줄입니다. */
        template <auto pFirst, auto... listRest>
        [[nodiscard]] static constexpr XMLCatalogElement of( const utf8* pName )
        {
            return XMLCatalogElement{ pName, &readThrough<pFirst, listRest...>, SW_TRUE, SW_FALSE, 0 };
        }
        /** @brief 루트 읽기가 표 앞에서 이미 읽은 원소의 이름입니다(규칙을 한 번에 조립하는 카탈로그). 모르는 원소로 알리지 않고 세지 않습니다. */
        [[nodiscard]] static constexpr XMLCatalogElement known( const utf8* pName )
        {
            return XMLCatalogElement{ pName, &readNothing, SW_FALSE, SW_FALSE, 0 };
        }
        /** @brief 읽어도 항목 수로 세지 않는 줄입니다(규칙 · 곡선처럼 그것만 있으면 빈 파일인 원소). */
        [[nodiscard]] constexpr XMLCatalogElement uncounted() const { return XMLCatalogElement{ _pName, _pRead, SW_FALSE, _bOnce, 0 }; }
        /** @brief 한 번만 적는 줄입니다(섹션 하나). 두 번 적으면 표가 오류로 알린다(`Xml.RepeatedElement`). */
        [[nodiscard]] constexpr XMLCatalogElement once() const { return XMLCatalogElement{ _pName, _pRead, _bCounted, SW_TRUE, 0 }; }

    private:
        [[nodiscard]] static bool readNothing( TCatalog&, const XMLNode&, ValidationContext& ) { return true; }
        template <auto pFirst, auto... listRest>
        [[nodiscard]] static bool readThrough( TCatalog& catalog, const XMLNode& node, ValidationContext& context )
        {
            if constexpr ( std::is_member_function_pointer_v<decltype( pFirst )> )
            {
                static_assert( sizeof...( listRest ) == 0, "a read function is the whole row" );
                return ( catalog.*pFirst )( node, context );
            }
            else if constexpr ( std::is_member_object_pointer_v<decltype( pFirst )> == false )
            {
                static_assert( sizeof...( listRest ) == 0, "a read function is the whole row" );
                return pFirst( catalog, node, context );
            }
            else
            {
                return readValue( findMember<pFirst, listRest...>( catalog ), node, context );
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
        template <typename TDef>
        [[nodiscard]] static bool readValue( GameCatalog<TDef>& outCatalog, const XMLNode& node, ValidationContext& context )
        {
            return GameDataXML::readInto( node, context, outCatalog );
        }
        template <typename TDef>
        [[nodiscard]] static bool readValue( vector<TDef>& outList, const XMLNode& node, ValidationContext& context )
        {
            return GameDataXML::readInto( node, context, outList );
        }
        template <typename TDef>
        [[nodiscard]] static bool readValue( TDef& outSetting, const XMLNode& node, ValidationContext& context )
        {
            // 스스로 읽는 값(경험치 곡선 · 판정 창)은 스키마로 읽지 않고 그 읽기를 부른다. 그 읽기는 틀리면 값을 그대로 두고, 파일이 정하지 않는 칸(판정 배율)도 지킨다.
            if constexpr ( GameDataXML::HasOwnRead<TDef>::value )
            {
                return outSetting.load( node, context );
            }
            else
            {
                // 다시 적으면 앞의 값을 잇지 않고 바꾼다. 틀리면 앞의 값을 그대로 둔다.
                auto [setting, bRead] = XMLFields::readProperties<TDef>( node, context );
                if ( bRead )
                    outSetting = std::move( setting );
                return bRead;
            }
        }
    };
} // namespace sw
