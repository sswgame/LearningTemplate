/**
 * @file TagCatalog.h
 * @brief 팩 하나의 태그 선언 파일(`*.tags.xml`)입니다. 읽어서 태그 등록 표(`TagRegistry`)에 선언합니다.
 * @details 계층은 `<Tag>` 를 겹쳐 적는다 — `<Tag name="Ammo"><Tag name="Rifle"/></Tag>` 가 `Ammo` 와 그 자식 `Ammo.Rifle` 을 선언한다.
 *          이름 칸에는 점을 쓰지 않는다. 부모는 표의 나무가 정하고 이름 글자를 잘라 찾지 않는다.
 *          팩마다 제 콘텐츠와 그 층 코드가 쓰는 태그를 적는다(언리얼 플러그인 `Config/Tags/<이름>.ini` 와 같다). 기동 단계 `DeclarationCatalogSubsystem` 이 마운트된 팩의 표를 모아 읽고,
 *          틀린 표는 기동을 멈춘다 — 표에 없는 태그를 담은 데이터는 로드 오류다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/TagID.h"

#include "Engine/Base/EngineFwd.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    class XMLNode;

    /** @brief `<Tag name>` 입니다. */
    REFLECT()
    struct SW_API TagCatalogEntryParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _name{};
    };

    /**
     * @class TagCatalog
     * @brief 읽은 태그 선언 목록입니다. 읽기는 검사만 하고, 등록 표에 올리는 일은 `declareAll` 이 한다(스키마 테스트 · 카탈로그 편집기의 검사 읽기가 표를 바꾸지 않게).
     */
    class SW_API TagCatalog
    {
    public:
        TagCatalog();

        /** @brief 에셋 경로의 XML 을 읽습니다. 모르는 요소 · 속성, 이름이 없거나 점을 담은 태그, 같은 부모 아래 같은 이름 둘은 오류를 남기고 false 이며 표는 비어 있습니다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /** @brief XML 본문을 읽습니다(테스트). 규칙은 `loadFromAsset` 과 같습니다. */
        [[nodiscard]] bool loadFromDetachedText( string_view xmlText, string_view sourceName );
        /**
         * @brief 읽은 태그를 모두 등록 표에 선언합니다. 해시가 부딪히면 오류(`TagCatalog.DeclareFailed`)를 남기고 false 입니다(앞에서 선언한 것은 남는다).
         * @param pOutListAdded 있으면 이 표가 새로 더한 태그(다른 표가 이미 선언한 것은 빼고)를 선언한 차례로 뒤에 붙인다. 세션 중에 붙는 팩이 내릴 때 뺄 목록이다.
         */
        [[nodiscard]] bool declareAll( string_view sourceName, vector<TagID>* pOutListAdded = nullptr ) const;

        size_t getCount() const { return _listRow.size(); }

    private:
        static constexpr uint32 kNoParent = 0xFFFFFFFFu;

        /** @brief 선언 한 줄입니다. 부모 줄이 늘 앞에 있다. */
        struct Row
        {
            uint32 _parentIndex{ kNoParent };
            string _name{};
        };

        /** @brief 찾은 루트의 `<Tag>` 를 빈 표에 읽습니다(`XMLReadUtil::loadAssetDocument` 의 읽기). 오류가 하나라도 있으면 표를 비우고 false 입니다. */
        [[nodiscard]] bool readRoot( const XMLNode& root, ValidationContext& context );
        /** @brief @p node 의 `<Tag>` 자식을 @p parentIndex 아래로 읽습니다(끝까지 읽고 오류는 @p context 에 남긴다). */
        void readChildren( const XMLNode& node, uint32 parentIndex, ValidationContext& context );

    private:
        vector<Row> _listRow;
    };
} // namespace sw
