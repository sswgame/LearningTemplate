/**
 * @file DataDocumentUtil.h
 * @brief 데이터 XML 문서의 입구입니다. 부모(`_base`) · 조건 · 덮어쓰기 층을 합친(`AssetComposer`) 글을 `XMLDocument` 에 읽고, 루트를 찾고, 저장합니다.
 * @details `XMLDocument` 는 XML 문법만 알고 합치기를 모른다. 합치기도 문서를 읽으므로 문서가 합치기를 부르면 두 형식이 서로를 물고, 그래서 합친 문서를 여는 일은 합치기 쪽에 둔다
 *          (Godot 은 `ResourceLoader` 가 `VariantParser` 위에 있다 — 기억에 의존).
 *          `loadRoot` · `parseRoot` 는 무엇이 실패했는지만 돌려주고 알리지 않는다. 검사 문맥(`ValidationContext`)을 받는 읽기는 실패를 문맥에 적고, 로그는 읽기를 끝낸 자리가 `report` 로 한 번 낸다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/CoreFwd.h"

#include "Engine/Data/Content/AssetID.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class AssetReadOrigin;
    class ValidationContext;
    class XMLDocument;
    class XMLNode;

    struct AssetComposeContext;

    /**
     * @enum XMLRootStatus
     * @brief `DataDocumentUtil::loadRoot` · `parseRoot` 의 결과입니다.
     */
    ENUM()
    enum class XMLRootStatus : uint8
    {
        Found,       ///< 루트 원소를 찾았다
        NotLoaded,   ///< 읽지 못했거나 구문 오류다 — 이유는 `XMLDocument::getLastError`
        RootMissing, ///< 문서는 읽었지만 그 이름의 루트 원소가 없다
    };

    /**
     * @struct DataDocumentUtil
     * @brief 데이터 문서 읽기 · 저장 도우미입니다(전부 static). 문서를 받는 읽기가 실패하면 문서는 부르기 전 그대로이고 까닭은 `XMLDocument::getLastError` 입니다.
     */
    struct SW_API DataDocumentUtil
    {
        // ------------------------------------------------------------------------------
        // 1) 문서
        // ------------------------------------------------------------------------------
        /**
         * @brief 데이터 문서로 파싱합니다. 합칠 것이 있으면 합친 결과를 파싱합니다(`AssetComposer`). `loadAsset` 와 같은 읽기의 글 판입니다.
         * @return 펼치지 못하면 false 입니다. 부모 없이 자식 칸만으로 읽지 않습니다.
         */
        [[nodiscard]] static bool parseData( XMLDocument& outDocument, string_view xmlText, string_view sourceName = {} );
        /** @brief 부르는 쪽이 이미 읽은 에셋 @p assetID 의 글을 `parseData` 처럼 읽되 덮어쓰기 층 · 다시 읽기 기록 · 접속 대조를 받습니다(글이 먼저 필요한 형식 — 부모 id 를 드는 저장). */
        [[nodiscard]] static bool parseAssetText( XMLDocument& outDocument, string_view xmlText, const AssetID& assetID );
        /**
         * @brief `loadAsset` 와 같되 합치기 규칙을 읽는 쪽이 고릅니다(@p context — 카탈로그 표에 없는 손 형식 · 리플렉션 형식의 부모와 층).
         * @param pOutBaseID 펼치기 전 원문의 `_base` 입니다(저장이 부모와의 차이로 쓰려고 든다. 펼친 글에는 없다).
         * @param pOutContentHash 펼치기 전 파일 바이트(BOM 포함)의 해시입니다. 파싱한 바로 그 읽기의 값이라 읽은 뒤 디스크가 바뀌었는지 `ContentHash::computeFile` 과 견줄 수 있습니다.
         */
        [[nodiscard]] static bool loadAssetAs( XMLDocument& outDocument, const AssetID& assetID, const AssetComposeContext& context, AssetReadOrigin* pOutOrigin = nullptr, string* pOutBaseID = nullptr, uint64* pOutContentHash = nullptr );
        /**
         * @brief `XMLDocument::loadFromFile` 의 데이터 문서 판입니다. 에셋 id 가 아니라 디스크 경로로 고른 데이터 파일을 에셋 읽기와 같은 길로 읽고, 합치기 규칙은 읽는 쪽이 고릅니다(`loadAssetAs` 의 디스크 판).
         * @param pOutBaseID 펼치기 전 원문의 `_base` 입니다. nullptr 이면 받지 않습니다.
         */
        [[nodiscard]] static bool loadDataFileAs( XMLDocument& outDocument, const AbsolutePath& absPath, const AssetComposeContext& context, string* pOutBaseID );
        /**
         * @brief 에셋 id · OS 절대 경로 · 작업 경로를 `AssetIO::readTextAsset` 로 읽고 `parseData` 합니다(낱개 파일 · 팩).
         * @details 디스크를 먼저 보는 별도 입구를 두지 않는다 — 낱개 파일 허용 정책은 `AssetIO` 한 곳이 본다.
         * @param pOutContentHash `loadAssetAs` 의 것과 같습니다.
         */
        [[nodiscard]] static bool loadAsset( XMLDocument& outDocument, const AssetID& assetID, AssetReadOrigin* pOutOrigin = nullptr, uint64* pOutContentHash = nullptr );
        /** @brief @p context 로 합친 글을 파싱합니다(`parseData` · `loadAsset` 의 본문). 문맥을 고르는 읽는 쪽(UI 문서 · 스타일 시트 캐시 — 에셋 id 와 미리보기 변형의 태그)이 직접 부릅니다. */
        [[nodiscard]] static bool parseComposed( XMLDocument& outDocument, string_view xmlText, string_view sourceName, const AssetComposeContext& context );
        /**
         * @brief 칸을 빼지 않은(쓰는 쪽이 모든 칸을 지은) 문서를 절대 경로에 씁니다 — 저장 입구(`AssetComposer::saveText`)에 이 문서 그대로를 빼지 않은 짝으로 넘긴다.
         * @details 기본값 · 부모와 같은 칸을 뺀 문서(차이 · 기본값 생략)는 이 함수를 쓰지 않고 빼지 않은 짝과 함께 `AssetComposer::saveText( AssetComposer::SaveText::makeWithComplete )` 로 쓴다 —
         *          이름이 갈라 섞어 쓸 수 없다(빠진 칸을 "그대로" 로 읽어 조건이 정한 칸의 되돌림을 잃는다).
         */
        [[nodiscard]] static bool saveCompleteToFile( const XMLDocument& document, const AbsolutePath& absPath );

        // ------------------------------------------------------------------------------
        // 2) 루트 찾기
        // ------------------------------------------------------------------------------
        /**
         * @brief 경로(에셋 상대 또는 절대)의 문서를 읽고 루트 원소를 찾습니다.
         * @param pRootName 루트 원소 이름입니다(코드의 철자, 비교는 `XMLNode::isSameName`).
         * @param pOutOrigin 있으면 실제로 읽은 자리를 받습니다(`loadAsset`).
         */
        [[nodiscard]] static XMLRootStatus loadRoot( XMLDocument& outDocument, const AssetID& assetID, const utf8* pRootName, XMLNode& outRoot,
                                                     AssetReadOrigin* pOutOrigin = nullptr );
        /** @brief 텍스트를 파싱하고 루트 원소를 찾습니다. @p sourceName 은 구문 오류에 적는 이름입니다. */
        [[nodiscard]] static XMLRootStatus parseRoot( XMLDocument& outDocument, string_view xmlText, string_view sourceName, const utf8* pRootName,
                                                      XMLNode& outRoot );
        /** @brief 부르는 쪽이 이미 읽은 에셋 @p assetID 의 글로 `parseRoot` 합니다(`parseAssetText`). */
        [[nodiscard]] static XMLRootStatus parseAssetRoot( XMLDocument& outDocument, string_view xmlText, const AssetID& assetID, const utf8* pRootName, XMLNode& outRoot );
        /** @brief `parseRoot` 를 하고 실패를 값으로 돌려줍니다(구문 오류와 다른 루트를 가른다). 결과를 `expected` 로 돌려주는 읽기가 씁니다. */
        [[nodiscard]] static expected<void> parseRootOrError( XMLDocument& outDocument, string_view xmlText, string_view sourceName, const utf8* pRootName, XMLNode& outRoot );
        /**
         * @brief `loadRoot` 를 하고 실패하면 @p context 에 경고를 적습니다.
         * @details @p context 의 출처 이름은 실제로 읽은 경로가 된다(`ValidationContext::setSource`). 이후 결과가 어느 파일인지 가리킨다.
         */
        [[nodiscard]] static bool loadRootOrWarn( XMLDocument& outDocument, const AssetID& assetID, const utf8* pRootName, XMLNode& outRoot, ValidationContext& context );
        /** @brief `parseRoot` 를 하고 실패하면 @p context 에 경고를 적습니다. 구문 오류에 적는 이름은 @p context 의 출처 이름입니다. 테스트와 에디터 미리보기가 씁니다. */
        [[nodiscard]] static bool parseRootOrWarn( XMLDocument& outDocument, string_view xmlText, ValidationContext& context, const utf8* pRootName, XMLNode& outRoot );
        /**
         * @brief 에셋 @p assetID 를 열어 루트 @p pRootName 을 찾고 @p fnRead 로 읽은 뒤 문맥을 한 번 알립니다. 손으로 읽는 XML 파일의 로드 입구입니다.
         * @details @p fnRead 는 `bool( const XMLDocument& document, const XMLNode& root, ValidationContext& context )` 이고 루트를 찾았을 때만 부른다.
         *          못 읽은 파일 · 없는 루트는 오류다(`loadRootOrWarn` 은 경고). 루트가 없거나 @p fnRead 가 false 이거나 문맥에 오류가 하나라도 남으면 false 다(카탈로그 판정 `XMLCatalogLoader::readAndValidate` 와 같다).
         *          실패할 때 쓰던 값을 두려면 바깥을 `StagedRead::into` 로 감싼다(판정이 끝난 뒤에 옮긴다).
         */
        template <typename TRead>
        [[nodiscard]] static bool loadAssetDocument( const AssetID& assetID, const utf8* pRootName, const TRead& fnRead )
        {
            return loadAssetDocument( assetID, pRootName, &fnRead, &DataDocumentUtil::invokeDocumentRead<TRead> );
        }
        /** @brief `loadAssetDocument` 의 떼어 낸 글 판입니다(테스트 · 에디터 미리 보기). @p sourceName 은 문맥의 출처 이름입니다. */
        template <typename TRead>
        [[nodiscard]] static bool loadDetachedDocument( string_view xmlText, string_view sourceName, const utf8* pRootName, const TRead& fnRead )
        {
            return loadDetachedDocument( xmlText, sourceName, pRootName, &fnRead, &DataDocumentUtil::invokeDocumentRead<TRead> );
        }
        /** @brief 루트만 보는 읽기 멤버 @p pfnReadRoot( root, context ) 를 @p owner 에 부르는 `loadAssetDocument` 입니다. 에셋 판과 글 판이 같은 멤버를 넘긴다. */
        template <typename TOwner>
        [[nodiscard]] static bool loadAssetDocument( const AssetID& assetID, const utf8* pRootName, TOwner& owner, bool ( TOwner::*pfnReadRoot )( const XMLNode&, ValidationContext& ) )
        {
            return loadAssetDocument( assetID, pRootName, [&owner, pfnReadRoot]( const XMLDocument&, const XMLNode& root, ValidationContext& context )
            { return ( owner.*pfnReadRoot )( root, context ); } );
        }
        /** @brief 루트만 보는 읽기 멤버를 넘기는 `loadDetachedDocument` 입니다. */
        template <typename TOwner>
        [[nodiscard]] static bool loadDetachedDocument( string_view xmlText, string_view sourceName, const utf8* pRootName, TOwner& owner,
                                                        bool ( TOwner::*pfnReadRoot )( const XMLNode&, ValidationContext& ) )
        {
            return loadDetachedDocument( xmlText, sourceName, pRootName, [&owner, pfnReadRoot]( const XMLDocument&, const XMLNode& root, ValidationContext& context )
            { return ( owner.*pfnReadRoot )( root, context ); } );
        }

    private:
        /** @brief 문서 읽기의 몸통을 템플릿 밖에 두려고 읽기 함수를 지운 꼴입니다(`ValidationContext` 는 .cpp 에서만 완전하다). */
        using DocumentReadFunction = bool ( * )( const void* pRead, const XMLDocument& document, const XMLNode& root, ValidationContext& context );
        template <typename TRead>
        static bool invokeDocumentRead( const void* pRead, const XMLDocument& document, const XMLNode& root, ValidationContext& context )
        {
            return ( *static_cast<const TRead*>( pRead ) )( document, root, context );
        }
        [[nodiscard]] static bool loadAssetDocument( const AssetID& assetID, const utf8* pRootName, const void* pRead, DocumentReadFunction pfnRead );
        [[nodiscard]] static bool loadDetachedDocument( string_view xmlText, string_view sourceName, const utf8* pRootName, const void* pRead, DocumentReadFunction pfnRead );
    };
} // namespace sw
