/**
 * @file XMLCatalog.h
 * @brief XML 데이터 표(카탈로그)의 로드 함수(`loadFromAsset` — 종류의 로더만 부른다, `loadFromDetachedText`)를 한 번만 적는 CRTP 베이스를 정의합니다.
 */
#pragma once
#include "Core/Base/StagedRead.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Game/Framework/GameFrameworkExports.h"

namespace sw
{
    class AssetID;
    class ValidationContext;
    class XMLNode;
    class XMLCatalogRoot;
    struct GameDataValueRead;
    template <typename TReader, typename TValueRead>
    struct XMLElementRow;

    /**
     * @class CatalogReadResult
     * @brief 카탈로그 루트 읽기(`loadRoot`)가 돌려주는 결과입니다. 읽은 수와 틀린 원소 수를 함께 들고, 틀린 원소가 하나라도 있으면 로드 실패입니다.
     * @details 수는 비공개다. 루트 읽기는 표 읽기(`readInDocumentOrder` · `readInTableOrder`)의 결과를 그대로 돌려주고, 표로 적을 수 없는 손 읽기만 `makeCounted` 로 두 수를 함께 싣는다.
     *          읽은 수만 넘기면 틀린 행을 뺀 채 로드가 성공한다. 언리얼 `UDataTable` 가져오기 · 유니티 `ScriptableObject` 검증처럼 틀린 행이 있는 표는 받지 않는다.
     *          형식은 여기, 표 줄(`XMLCatalogElement`)과 표 읽기 몸통은 `XMLCatalogElement.h` 에 둔다. 카탈로그 헤더의 `loadRoot` 선언과 테스트의 `loadFromDetachedText` 는 정의를 봐야 하는데, 몸통은 XML 헤더를 끌어온다.
     */
    class [[nodiscard]] SW_GAME_API CatalogReadResult
    {
    public:
        /** @brief 표를 읽기 전에 멈춘 루트 읽기(루트 속성 · 필수 데이터가 틀림)의 결과입니다. 까닭은 부른 쪽이 문맥에 적는다. */
        [[nodiscard]] static constexpr CatalogReadResult makeFailed() { return CatalogReadResult{ 0, 1 }; }
        /** @brief 표로 적을 수 없는 손 읽기(원소 이름이 노드 종류인 재귀 트리)의 결과입니다. 읽은 수만으로는 성공을 만들 수 없게 틀린 원소 수를 함께 받는다. */
        [[nodiscard]] static constexpr CatalogReadResult makeCounted( uint32 loadedCount, uint32 failedCount ) { return CatalogReadResult{ loadedCount, failedCount }; }

        // 문서 순서는 원소끼리 서로 보지 않는 카탈로그, 표 순서는 뒤 줄이 앞 줄을 읽는 동안 찾아보는 카탈로그(줍는 것 → 능력)가 쓴다.
        /** @brief 루트의 자식 원소를 적힌 순서대로 표로 읽습니다. 세는 원소를 하나도 읽지 못했으면 빈 파일 경고(`XMLCatalog.NoEntries`)를 적습니다. */
        template <typename TCatalog, size_t Count>
        [[nodiscard]] static CatalogReadResult readInDocumentOrder( TCatalog& catalog, const XMLCatalogRoot& root, ValidationContext& context, const XMLElementRow<TCatalog, GameDataValueRead> ( &arrElement )[Count] );
        /** @brief 표의 줄 순서대로, 같은 줄의 원소는 적힌 순서대로 읽습니다. 파일 안의 순서와 상관없이 앞 줄이 먼저 다 읽힙니다. */
        template <typename TCatalog, size_t Count>
        [[nodiscard]] static CatalogReadResult readInTableOrder( TCatalog& catalog, const XMLCatalogRoot& root, ValidationContext& context, const XMLElementRow<TCatalog, GameDataValueRead> ( &arrElement )[Count] );

        /** @brief 틀린 원소(읽지 못함 · 모르는 이름 · 되풀이 · 빠진 필수 원소)가 없습니다. */
        [[nodiscard]] constexpr bool isClean() const { return _failedCount == 0; }
        /** @brief 로드 성공입니다. 틀린 원소가 없고 세는 원소를 하나 이상 읽었습니다. */
        [[nodiscard]] constexpr bool isLoaded() const { return isClean() && _loadedCount > 0; }
        /** @brief 읽은 항목 수입니다. 로그에만 쓴다. 성공 판정은 `isLoaded` 다. */
        [[nodiscard]] constexpr uint32 getLoadedCount() const { return _loadedCount; }
        /** @brief 틀린 원소 수입니다. 로그 · 테스트에만 쓴다. */
        [[nodiscard]] constexpr uint32 getFailedCount() const { return _failedCount; }

    private:
        constexpr CatalogReadResult( uint32 loadedCount, uint32 failedCount )
            : _loadedCount{ loadedCount }
            , _failedCount{ failedCount }
        {
        }

        template <typename TCatalog, size_t Count>
        [[nodiscard]] static CatalogReadResult finishRoot( const XMLNode& root, ValidationContext& context, uint32 loadedCount, uint32 failedCount, const XMLElementRow<TCatalog, GameDataValueRead> ( &arrElement )[Count] );
        /** @brief 세는 원소를 하나도 읽지 못한 파일을 @p context 에 경고로 적습니다(`XMLCatalog.NoEntries`). 결과는 읽은 것이 없어 실패입니다. */
        static void reportNoEntries( ValidationContext& context, const utf8* pRootName );

    private:
        uint32 _loadedCount;
        uint32 _failedCount;
    };

    /**
     * @struct XMLCatalogLoader
     * @brief `XMLCatalog` 가 부르는 문서 열기와 루트 찾기의 몸통입니다. 템플릿 밖에 두어서 카탈로그 헤더가 XML 헤더를 끌어오지 않게 합니다.
     * @details 문서 열기 · 루트 찾기 · 루트 읽기는 문맥 하나(`ValidationContext`, 출처 이름은 읽은 경로)에 적고 읽기를 끝낸 자리에서 한 번 낸다. 성공 판정은 `isLoaded` 오버로드다.
     *          루트 읽기 뒤에 카탈로그 참조 규칙(데이터 표 `engine/settings/datacatalogreferences.xml` — `DataCatalogReferenceRules`)을 보고 필수 참조가 깨졌으면 실패다.
     *          쿠커가 팩에 담기 전에 같은 표로 같은 검사를 한다 — 에디터 · 쿠커 · 런타임이 같은 답을 낸다. 팩의 카탈로그는 이진 쿠킹본(`XMLBinary`)이라 배포 읽기는 글자 해석도 이 검사도 하지 않는다.
     *          `GameDataXML::loadFromAsset` · `loadFromDetachedText`(다른 카탈로그를 함께 받는 문맥 버전 포함)도 이 몸통을 쓴다 — 문서 열기 · 루트 찾기는 여기 하나다.
     */
    struct SW_GAME_API XMLCatalogLoader
    {
        using ReadRootFunction = bool ( * )( void* pCatalog, const XMLCatalogRoot& root, ValidationContext& context );

        /** @brief 에셋 경로의 XML 을 열어 @p pRootName 루트를 @p pReadRoot 에 넘깁니다. */
        [[nodiscard]] static bool loadFromAsset( void* pCatalog, ReadRootFunction pReadRoot, const AssetID& assetID, const utf8* pRootName );
        /** @brief `loadFromAsset` 과 같되 카탈로그 프레임(`XMLCatalog`)의 루트가 쿠킹 표(`<Cooked root>`)에 있는지 봅니다 — 글로 읽은 루트에 줄이 없으면 오류입니다(배포본만 글 해석으로 남는 카탈로그가 없게). */
        [[nodiscard]] static bool loadCatalog( void* pCatalog, ReadRootFunction pReadRoot, const AssetID& assetID, const utf8* pRootName );
        /** @brief XML 문자열 버전입니다. 테스트와 에디터 미리보기가 씁니다. */
        [[nodiscard]] static bool loadFromDetachedText( void* pCatalog, ReadRootFunction pReadRoot, string_view xmlText, string_view sourceName, const utf8* pRootName );

        /** @brief 루트 읽기를 부르고 참조 규칙을 봅니다(둘 다 돈다 — 오류를 한 번에 알린다). 둘 다 통과해야 true 입니다. */
        [[nodiscard]] static bool readAndValidate( void* pCatalog, ReadRootFunction pReadRoot, const XMLCatalogRoot& root, ValidationContext& context );

        /** @brief 표로 읽은 루트의 결과를 성공 여부로 바꿉니다. 틀린 원소가 하나라도 있거나 읽은 것이 없으면 실패입니다. */
        static constexpr bool isLoaded( const CatalogReadResult& result ) { return result.isLoaded(); }
        /** @brief 항목을 세지 않는 설정 루트 읽기(루트 속성 · 섹션 하나)의 성공 여부를 그대로 반환합니다. */
        static constexpr bool isLoaded( bool bLoaded ) { return bLoaded; }
    };
} // namespace sw

namespace sw
{
    /**
     * @class XMLCatalog
     * @brief 카탈로그가 물려받으면 종류의 로더가 부르는 `loadFromAsset( path )` 와 공개 `loadFromDetachedText( xmlText, sourceName )` 가 생깁니다.
     * @details 카탈로그는 루트 원소 이름 `kXMLRootName` 과 루트 읽기 `loadRoot( const XMLCatalogRoot&, ValidationContext& context )` 만 두면 된다(결과는 문맥에 적는다). 루트 읽기는 원소를 손으로 고르지 않고 `XMLCatalogElement` 표로 돌린다(`XMLCatalogElement.h`).
     *          항목을 읽는 루트 읽기는 `CatalogReadResult` 를 돌려준다. 항목을 세지 않는 설정 루트만 성공 여부(`bool`)를 돌려준다.
     *          둘 다 비공개로 두고 베이스를 friend 로 연다.
     *          다른 카탈로그를 함께 받는 루트 읽기(기술, 코스터 설계)는 `GameDataXML::loadFromAsset` 의 문맥 버전을 그대로 쓴다.
     *          사본을 만들지 않는다. 파일에서 읽는 길은 공유 캐시 하나다 — 그 카탈로그의 .cpp 가 캐시를 인스턴스화하고(`SW_MODULE_SHARED_ASSET_CACHE`, 헤더에 `extern template`) 쓰는 쪽은
     *          `SharedAssetCache<카탈로그>::acquire` · `request` 로 같은 경로의 한 벌을 쥔다. 그래서 `loadFromAsset` 은 비공개이고 종류의 로더(`AssetTypeLoader`)만 friend 다 —
     *          쓰는 쪽이 멤버 · 지역 변수로 사본을 읽으면 다시 읽기가 닿지 않고 같은 파일을 여러 번 읽는다(언리얼 `UDataTable` · 유니티 `ScriptableObject` 처럼 에셋 한 벌을 참조한다).
     *          창구를 이 베이스에 두지 않는다 — 내보내는 카탈로그가 베이스 멤버를 모두 인스턴스화해 캐시가 없는 카탈로그에서 링크가 깨진다.
     *          받은 카탈로그는 `const` 이고 실행 상태는 쓰는 쪽이 따로 가진다. 다시 읽기는 기본이 제자리(`InPlace`)라 쥔 쪽 모두가 다음 읽기부터 새 값을 본다 — 쥔 쪽은
     *          항목 포인터를 프레임을 넘어 들지 않고 id 로 다시 찾는다. 항목에서 지은 것이 있으면 `SharedAssetCache<카탈로그>::getReloadCount` 가 바뀔 때 다시 짓는다.
     *          테스트와 에디터 미리보기는 `loadFromDetachedText` 로 자기 사본을 만든다(파일이 아니라 글이다).
     * @code
     *     class SW_GAME_API CropCatalog : public XMLCatalog<CropCatalog>
     *     {
     *         friend class XMLCatalog<CropCatalog>;
     *     ...
     *     private:
     *         static constexpr const utf8* kXMLRootName = "CropCatalog";
     *         CatalogReadResult loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
     *     };
     * @endcode
     */
    template <typename TCatalog>
    class XMLCatalog
    {
        friend struct AssetTypeLoader;

    public:
        /** @brief XML 문자열을 읽습니다. 테스트와 에디터 미리보기가 씁니다. @p sourceName 은 경고에 쓰는 이름입니다. 실패하면 카탈로그는 부르기 전 값 그대로입니다. */
        [[nodiscard]] bool loadFromDetachedText( string_view xmlText, string_view sourceName = {} )
        {
            return StagedRead::into( static_cast<TCatalog&>( *this ), [&]( TCatalog& staged )
            { return XMLCatalogLoader::loadFromDetachedText( &staged, &XMLCatalog::readRoot, xmlText, sourceName, TCatalog::kXMLRootName ); } );
        }

    protected:
        /**
         * @brief 에셋 경로의 XML 을 읽습니다. 문서나 루트가 없거나 읽은 것이 없으면 false 입니다. 종류의 로더(공유 캐시 · 스키마 검사)와 자기 읽기를 감싸는 파생만 부른다.
         * @details 새 카탈로그에 읽고 통과해야 옮긴다(`StagedRead`). 반쯤 찬 표나 앞 읽기에 덧붙은 표가 남지 않고, 공유 캐시가 새 판을 읽을 때와 같은 값이 된다.
         */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID )
        {
            return StagedRead::into( static_cast<TCatalog&>( *this ), [&]( TCatalog& staged )
            { return XMLCatalogLoader::loadCatalog( &staged, &XMLCatalog::readRoot, assetID, TCatalog::kXMLRootName ); } );
        }

        /**
         * @brief 루트 읽기를 `XMLCatalogLoader` 에 넘기는 입구입니다.
         * @details 읽기 문맥(하위 파일을 찾는 곳)을 새 카탈로그에 먼저 놓아야 하는 파생(`BehaviorTreeAsset`)은 자기 `StagedRead` 안에서 이것으로 `XMLCatalogLoader` 를 부른다.
         *          위 두 입구는 빈 새 값에 읽어 이 객체에 놓은 문맥을 보지 못한다.
         */
        [[nodiscard]] static bool readRoot( void* pCatalog, const XMLCatalogRoot& root, ValidationContext& context )
        {
            return XMLCatalogLoader::isLoaded( static_cast<TCatalog*>( pCatalog )->loadRoot( root, context ) );
        }
    };
} // namespace sw
