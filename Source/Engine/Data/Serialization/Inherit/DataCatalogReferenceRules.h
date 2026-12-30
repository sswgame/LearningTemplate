/**
 * @file DataCatalogReferenceRules.h
 * @brief 카탈로그 안의 id 참조 규칙("이 원소의 이 속성은 저 원소의 id 다")을 데이터 표 한 벌로 적고, 런타임 · 쿠커 · 에디터가 같은 표로 봅니다.
 *
 * @details 예전에는 규칙이 카탈로그 .cpp 의 멤버 포인터 표(`XMLCatalogReference`)라 GameFramework 를 링크하지 않는 팩 쿠커가 볼 수 없었고, 깨진 참조는 로그만 남긴 채
 *          로드가 성공했다. 이제 규칙은 에셋 표(`kTableAssetID`)이고 XML 원문 위에서 본다 — 쿠커(`PackCooker`)는 팩에 담기 전에, 카탈로그 읽기(`XMLCatalogLoader`)는
 *          펼친(`_base`) 문서 위에서 같은 함수(`validateDocument`)를 부른다. 필수 참조가 깨지면 로드 · 쿠킹 실패다. 선택 참조(`optional="true"`)는 경고만 하고 넘어간다 —
 *          다른 팩 · 코드 등록이 채우는 id 처럼 이 파일 안에서 다 볼 수 없는 연결에만 쓴다. 빈 값은 적지 않은 것이라 보지 않는다(필수 칸은 리플렉션 `Required` 가 본다).
 *          언리얼 데이터 검증(`UEditorValidatorSubsystem` · 쿠커의 에셋 참조 검사)이 쿠킹 전에 같은 규칙을 돌리는 자리다(기억). 에셋인 까닭은 `DataCatalogInheritance` 와 같다 —
 *          쿠커가 카탈로그 코드를 볼 수 없고 배포 런타임도 읽는다.
 * @code
 *     <DataCatalogReferenceTable>
 *       <Catalog root="GhostHunt">
 *         <Reference owner="Room" attribute="ghosts" target="Ghost"/>             <!-- 목록(쉼표 · 공백 · 세미콜론) -->
 *         <Reference owner="Class/Learn" attribute="spell" target="Spell"/>       <!-- 항목의 자식 원소 -->
 *         <Reference owner="Quest/Stage" attribute="next" target="Stage" inEntry="true"/> <!-- 같은 퀘스트 안의 단계 -->
 *         <Unique owner="Ghost" attribute="id"/>                                    <!-- 한 파일 안에서 겹치면 오류 -->
 *         <Reference owner="Part" attribute="replaces" target="Part" absent="true"/> <!-- 지운 항목의 id — 아직 있으면 오류 -->
 *       </Catalog>
 *       <Catalog root="*">                                                          <!-- 루트를 가리지 않는다: 여러 카탈로그가 함께 쓰는 정의 -->
 *         <Reference owner="Pattern" attribute="start" target="State" inEntry="true"/>
 *       </Catalog>
 *       <Cooked root="Chart"/>                                                              <!-- 팩에 이진 쿠킹본(`XMLBinary`)으로 담는 루트 — `XMLCatalog` 프레임 밖의 것만 -->
 *     </DataCatalogReferenceTable>
 * @endcode
 *          `XMLCatalog` 프레임의 루트는 표에 적지 않는다. 선언(`kXMLRootName`)을 configure 가 엔진에 굽고(`sw/config/XMLCatalogRoots.gen.h`) 생성자가 쿠킹 루트로 올린다 —
 *          카탈로그를 더할 때 고치는 곳은 그 선언 하나다. 프레임 루트를 `<Cooked>` 로 다시 적으면 겹친 줄이라 표 전체가 오류다.
 *          카탈로그 밖(씬 · 프리팹의 컴포넌트 · 구조체 칸 `CatalogKey<Tag>`)에서 항목을 가리키는 칸은 이 표에 적지 않는다. 쿠커가 빌드가 만든 표(DevTools 의 `DataCatalogKeyTable`)로 대조한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    class XMLNode;

    /**
     * @struct DataCatalogReferenceRule
     * @brief 참조 규칙 한 줄입니다(표의 `<Reference>`). 속성 이름은 PROPERTY 이름이다(`XMLFields`).
     */
    REFLECT()
    struct SW_API DataCatalogReferenceRule
    {
        REFLECT_BODY();

        static constexpr const utf8* kAnyRoot = "*"; ///< 표: 루트를 가리지 않는 `<Catalog root>` 값

        string         _rootName;      ///< 카탈로그 루트 원소 이름. `*` 는 어느 루트에나 걸린다(여러 카탈로그가 함께 쓰는 정의)
        vector<string> _listOwnerPath; ///< 루트의 자식(항목)에서 값을 적은 원소까지의 원소 이름들(`_owner` 를 '/' 로 나눈 것)
        PROPERTY( Required )
        string _owner; ///< 값을 적은 원소 경로 글(`Class/Learn`)
        PROPERTY( Required )
        string _attribute; ///< id 를 적은 속성
        PROPERTY( Required )
        string _target; ///< 가리키는 원소 이름(루트의 자식). 겹침 규칙(`<Unique>`)은 비어 있다
        PROPERTY( DefaultName )
        string _targetKey{ "id" }; ///< 가리키는 원소의 id 속성
        PROPERTY()
        bool _bOptional{ false }; ///< 깨져도 경고만 한다
        PROPERTY()
        bool _bInEntry{ false }; ///< 가리키는 원소를 루트가 아니라 같은 항목(owner 경로의 첫 원소)의 자식에서 찾는다(퀘스트 안의 단계 · 트리 안의 스킬)
        PROPERTY()
        bool _bAbsent{ false }; ///< 값이 가리키는 원소가 없어야 한다(`absent="true"` — 지운 항목의 id 를 이어받는 칸, 부품의 `replaces`)
        bool _bUnique{ false }; ///< 겹침 규칙(`<Unique owner attribute>`) — owner 원소의 attribute 값이 한 파일 안에서 겹치면 오류다
    };

    /**
     * @class DataCatalogReferenceRules
     * @brief 참조 규칙 표 한 벌입니다. 읽은 뒤에는 바꾸지 않는다(`validateDocument` 는 const — 쿠킹 작업이 나란히 불러도 된다).
     */
    REFLECT( DevReflect )
    class SW_API DataCatalogReferenceRules
    {
    public:
        REFLECT_BODY( DevReflect );
        static constexpr const utf8* kTableAssetID = "engine/settings/data_catalog_references.xml"; ///< 규칙 표(에셋 id). 코드 뿌리로 엔진 팩에 담긴다

        DataCatalogReferenceRules();

        /**
         * @brief `kTableAssetID` 를 읽은 표입니다. 쿠킹 작업 안이면 표도 그 작업의 입력이 된다. 읽지 못하거나 깨졌으면 오류를 남기고 nullptr 입니다(규칙 없이 통과시키지 않는다).
         * @details 글이 지난번과 같으면 푼 표 한 벌을 나눠 준다(카탈로그를 읽을 때마다 표를 복사하지 않는다). 표는 읽은 뒤 바꾸지 않으므로 나눠 쥐어도 된다.
         */
        [[nodiscard]] static shared_ptr<const DataCatalogReferenceRules> load();

        /** @brief 루트 @p rootName 을 팩에 이진 쿠킹본으로 담으면 true 입니다. 카탈로그 프레임(`XMLCatalog`)의 루트는 선언에서 오고(파일 머리말), 그 밖은 `<Cooked root>` 줄이다. */
        [[nodiscard]] bool isCookedRoot( string_view rootName ) const;
        /**
         * @brief 문서 루트 @p root 의 규칙을 모두 봅니다. 없는 id 마다 `XMLCatalog.UnknownReference`(필수) · `XMLCatalog.UnknownOptionalReference`(선택)를,
         *        `absent` 규칙의 값이 아직 있는 항목이면 `XMLCatalog.RemovedIDStillPresent` 를, 겹침 규칙의 겹친 값마다 `XMLCatalog.DuplicateID` 를 @p issues 에 적는다.
         *        카탈로그 읽기는 그 문서의 문맥을 넘겨 칸 오류와 함께 한 번에 낸다.
         * @return 필수 참조가 깨졌거나 지운 id 가 남아 있거나 겹침이 있으면 false 입니다. 규칙이 없는 루트는 true 입니다.
         */
        [[nodiscard]] bool validateDocument( const XMLNode& root, ValidationContext& issues ) const;

    private:
        /** @brief 루트 @p rootName 의 규칙이 있으면 true 입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        bool hasRulesFor( string_view rootName ) const;
        /** @brief 표 글을 읽습니다(테스트). 줄마다 `owner` · `attribute` · `target` 이 필수이고, 모르는 속성 · 원소는 오류입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        bool loadFromDetachedText( string_view tableText, string_view sourceName );

    private:
        /** @brief 표의 줄을 원소 이름 표(`XMLElementReadResult`)로 읽어 이 표에 담습니다. 안에 든 형식이라 줄 목록을 바로 채운다. */
        struct TableReader;

        /** @brief 빈 표에 @p tableText 를 읽습니다. 깨졌으면 false 이고, 부른 쪽(`loadFromDetachedText`)이 버린다. */
        [[nodiscard]] bool readTable( string_view tableText, string_view sourceName );
        /** @brief 겹침 규칙 하나를 봅니다. 겹친 값마다 알리고, 겹침이 있으면 false 입니다. */
        [[nodiscard]] static bool validateUnique( const XMLNode& root, const DataCatalogReferenceRule& rule, ValidationContext& issues );

    private:
        PROPERTY( NoSave )
        vector<DataCatalogReferenceRule> _listRule;       ///< 표의 줄(루트 · 줄 순서)
        vector<string>                   _listCookedRoot; ///< 팩에 이진 쿠킹본으로 담는 루트(생성 표의 프레임 루트 + 표의 `<Cooked>` 줄)
    };
} // namespace sw
