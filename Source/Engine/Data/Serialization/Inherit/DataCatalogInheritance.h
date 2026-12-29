/**
 * @file DataCatalogInheritance.h
 * @brief 한 파일에 항목이 여럿인 카탈로그(아이템 · 외형 · 어빌리티)의 항목 단위 상속입니다. 합치기는 `DataInheritance` 하나이고 여기는 카탈로그 모양을 그 입력으로 옮깁니다.
 * @details 항목에 `_base="<id>"`(같은 파일) · `_base="<에셋 id>#<id>"`(다른 파일)를 적고 다른 칸만 씁니다. 루트의 `_base="<에셋 id>"` 는 파일 전체를 물려받습니다.
 *          카탈로그의 자식은 래퍼 없이 같은 이름이 되풀이되고 종류도 섞인다(`<Part>` 여럿 · `<Requires>` 여럿). `DataInheritance` 는 칸마다 원소 하나를 보므로,
 *          같은 이름의 형제를 그 이름의 래퍼 하나로 묶어 넘기고 결과를 다시 풉니다. 항목 하나는 가상의 문서이고 부모는 `DataInheritanceSource` 가 돌려주는 글이므로
 *          순환 · 없는 부모 · 깊이 초과 · 목록 합치기 규칙이 파일 상속과 같습니다.
 *
 *          언리얼 Data Asset 은 항목마다 파일 하나이고 부모 관계가 클래스 상속이라 값만 다른 변형에도 자산이 하나씩 든다. 유니티 ScriptableObject Variant 도 자산 단위다.
 *          여기는 작은 표를 한 파일에 쓰는 형식을 지키면서 항목 하나를 자산처럼 짚는다. 쿠킹이 펼치므로 런타임 경로는 하나다(`PackCooker`).
 *
 *          합치는 규칙은 에셋 표(`kTableAssetID`)에 있다. 팩 쿠킹은 게임 모듈을 올리기 전에 도니(`HeadlessSubsystem`) 카탈로그 코드 옆의 정적 등록을 볼 수 없다.
 *          설정(`Config/`)이 아니라 에셋인 까닭: 배포 런타임이 덮어쓰기 층을 얹을 때 이 표를 읽는데 배포본에는 `Config/Dev` 가 없다. 언리얼이 설정 파일을 팩에 함께 담는 것과 같은 자리다(기억에 의존).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct DataInheritanceSchema;
    class DataInheritanceSource;

    /** @brief 규칙 표의 줄 종류입니다. */
    ENUM()
    enum class DataInheritanceRuleType : uint8
    {
        Catalog,  ///< `<Catalog root>`: 한 파일에 항목이 여럿인 카탈로그
        Document, ///< `<Document root>`: 문서 하나가 항목 하나인 게임 · 키트 형식
    };

    /** @brief 규칙 표의 줄(`<Catalog root>` · `<Document root>`)의 속성 스키마입니다. */
    REFLECT()
    struct DataInheritanceRuleRowDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _root; ///< 규칙을 받는 문서의 루트 이름
    };

    /** @brief 규칙 표의 항목 종류 · 칸(`<Entry name key>` · `<Field name key>`)의 속성 스키마입니다. */
    REFLECT()
    struct DataInheritanceRuleFieldDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _name; ///< 원소 이름
        PROPERTY()
        string _key; ///< 목록 원소의 열쇠 속성. `<Entry>` 는 꼭 적는다
    };

    /**
     * @struct DataCatalogInheritance
     * @brief 카탈로그 문서의 펼치기입니다.
     */
    REFLECT( DevReflect )
    struct SW_API DataCatalogInheritance
    {
        REFLECT_BODY( DevReflect );
        static constexpr const utf8* kTableAssetID  = "engine/settings/data_catalog_inheritance.xml"; ///< 규칙 표(에셋 id). 코드 뿌리로 엔진 팩에 담긴다
        static constexpr utf8        kFileSeparator = '#';                                            ///< `_base` 에서 파일과 항목 id 를 가른다
        static constexpr const utf8* kOpClear       = "Clear";                                        ///< 열쇠 없는 되풀이 원소: `<Requires _op="Clear" />` 는 물려받은 목록을 비운다

        /** @brief `kTableAssetID` 를 읽어 `parseRule` 합니다. 쿠킹 작업 안이면 표도 그 작업의 입력이 됩니다. 읽지 못하면 오류입니다. */
        [[nodiscard]] static bool loadRule( DataInheritanceRuleType type, string_view rootName, DataInheritanceSchema& outSchema, bool& outbListed );

        /**
         * @brief 파일 상속과 항목 상속을 차례로 펼쳐 `_base` 가 없는 문서를 만듭니다.
         * @details 항목의 부모 id 는 파일 상속을 합친 결과에서 찾습니다. 다른 파일의 항목은 그 파일의 파일 상속까지 펼쳐 찾고, 그 항목의 `_base` 는 그 파일 기준입니다.
         * @return 순환 · 없는 부모 · 다른 종류의 부모 · 규칙에 없는 종류의 `_base` · 깊이 초과면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool flatten( string_view text, string_view sourceName, const DataInheritanceSchema& schema, DataInheritanceSource& source, string& outText );

        /**
         * @brief 표에 있는 카탈로그이고 루트나 항목이 `_base` 를 적었으면 펼칩니다. 아니면 @p outbFlattened 가 false 입니다(`_base` 없는 글은 글 검색 한 번으로 끝난다).
         * @return 펼치다 실패하면 false 입니다.
         */
        [[nodiscard]] static bool flattenIfListed( string_view text, string_view sourceName, DataInheritanceSource& source, bool& outbFlattened, string& outText );

        /**
         * @brief 펼친 카탈로그 @p fullText 를 부모 @p parentFullText 와의 차이(루트 `_base` = @p baseID)로 씁니다. 파일 상속의 저장 쪽입니다(`DataInheritance::tryMakeDelta` 의 카탈로그 판).
         * @details 두 글을 `flatten` 과 같은 래퍼 꼴로 묶어 차이를 만든 뒤 다시 풉니다. 부모에 있고 자식에 없는 항목은 `_op="Remove"` 줄이 됩니다. 두 글은 같은 직렬화기가 쓴 것이어야 합니다.
         * @return 어느 글이 XML 이 아니거나 규칙에 맞지 않으면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool tryMakeFileDelta( string_view fullText, string_view parentFullText, const DataInheritanceSchema& schema, string_view baseID, string& outText );

    private:
        /**
         * @brief 규칙 표 글에서 루트 @p rootName 의 @p type 줄을 찾아 규칙으로 읽습니다.
         * @details 카탈로그 줄(`<Catalog root>`)은 맨 위 노드가 루트이고 `_listChild` 한 칸이 항목 종류 하나입니다(`_keyAttribute` 가 항목의 id 칸).
         *          줄 바로 아래의 `<Field>` 는 항목이 아닌 루트 칸입니다(`key` 가 없어도 되고 `_base` 를 받지 않는다 — 입력 맵의 `<layers>` 래퍼).
         *          문서 줄(`<Document root>`)은 게임 · 키트 형식이다. 쿠킹이 코드를 보지 못해 여기 적고 `<Field>` 들이 @p outSchema 가 됩니다
         *          (리플렉션 형식의 표 줄은 `AssetComposerTest.DocumentTableMatchesReflection` 이 코드와 대조합니다).
         * @param outbListed 표에 있으면 true 입니다. 없으면 @p outSchema 는 그대로입니다.
         * @return 표가 깨졌으면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool parseRule( DataInheritanceRuleType type, string_view tableText, string_view rootName, DataInheritanceSchema& outSchema, bool& outbListed );
    };
} // namespace sw
