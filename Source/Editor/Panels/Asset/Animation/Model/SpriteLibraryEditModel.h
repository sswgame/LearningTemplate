/**
 * @file SpriteLibraryEditModel.h
 * @brief 스프라이트 라이브러리(`*.spritelib.xml`)의 편집 모델 — 분류 · 라벨을 더하고 빼고, 라벨의 프레임을 아틀라스 칸으로 정합니다. ImGui 를 모릅니다.
 * @details 행은 부모 파일(`_base`)까지 합친 라이브러리의 라벨이고, 고침은 이 파일이 적은 원소만 바꾼다. 물려받은 라벨의 프레임을 정하면 그 라벨만 이 파일에 덮어쓴 원소로 적고,
 *          덮어쓴 라벨을 빼면 부모의 값으로 돌아가고, 물려받은 라벨을 빼면 뺀 표시(`_op="Remove"`)를 이 파일에 적는다. 유니티 Sprite Library Editor 의 Variant 편집과 같은 자리다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Editor/Panels/Asset/Catalog/Model/CatalogDomainEditModel.h"

#include "Engine/Rendering/Visual/2D/Sprite/SpriteLibrary.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct float4;
} // namespace sw

namespace sw::editor
{
    /** @brief 라벨 한 줄입니다. */
    struct SpriteLibraryRow
    {
        uint32          _category{ 0 }; ///< `SpriteLibrary::_listCategory` 의 번호
        uint32          _label{ 0 };    ///< 그 분류의 `_listLabel` 번호
        optional<int32> _element{};     ///< 이 파일이 적은 라벨 원소. 비어 있으면 부모에서 물려받은 라벨이다
    };

    /**
     * @class SpriteLibraryEditModel
     * @brief 파일 머리말 참고.
     */
    REFLECT( DevReflect )
    class SW_EDITOR_API SpriteLibraryEditModel final : public CatalogRuntimeEditModel<SpriteLibrary>
    {
    public:
        REFLECT_BODY( DevReflect );
        explicit SpriteLibraryEditModel( CommandStack& stack );

        /** @brief 런타임 로더가 부모까지 합쳐 읽은 라이브러리입니다. 읽지 못한 문서면 비어 있다. */
        const SpriteLibrary& getLibrary() const { return _runtime; }
        /** @brief 합친 라이브러리의 라벨을 분류 · 라벨 순서로 편 것입니다. */
        const vector<SpriteLibraryRow>& getRows() const { return _listRow; }
        const SpriteLibraryCategory&    getCategory( const SpriteLibraryRow& row ) const { return _runtime._listCategory[row._category]; }
        const SpriteLibraryLabel&       getLabel( const SpriteLibraryRow& row ) const { return getCategory( row )._listLabel[row._label]; }
        /** @brief 이 파일이 적은 행 @p row 의 분류 원소 번호입니다. 물려받은 행이면 비어 있습니다. */
        [[nodiscard]] optional<int32> findCategoryElement( uint32 row ) const;

        /** @brief 새 분류를 라벨 하나와 함께 더합니다(라벨이 없는 분류는 행이 없어 고를 수 없다). 넣었으면 더한 행 번호입니다. */
        [[nodiscard]] optional<uint32> addCategory();
        /** @brief 행 @p row 의 분류에 같은 프레임의 라벨을 더합니다. 넣었으면 더한 행 번호입니다. */
        [[nodiscard]] optional<uint32> addLabel( uint32 row );
        /**
         * @brief 라벨 @p row 를 뺍니다. 이 파일이 덮어쓴 라벨이면 부모의 값으로 돌아가고, 물려받기만 한 라벨이면 이 파일에서 뺀다(부모 파일은 그대로다).
         * @details 뺀 이름으로 다시 더한 라벨을 빼면 부모의 라벨이 되살아나지 않는다. 비게 되는 분류까지 뺀다 — 라벨이 없는 분류는 행이 없어 창에서 다시 고를 수 없다. 그 분류가 부모의 것이면 분류를 뺀 표시를 적는다.
         */
        [[nodiscard]] bool removeLabel( uint32 row );
        /** @brief 열 · 행으로 나눈 아틀라스에서 위치 (@p u, @p v)의 칸을 행 @p row 의 프레임으로 정합니다. 아틀라스 밖이면 false 입니다. */
        [[nodiscard]] bool pickCell( uint32 row, float32 u, float32 v, int32 columnCount, int32 rowCount );

    private:
        void rebuildRows() override;
        /** @brief 이 파일의 분류 @p category 끝에 라벨 하나를 더한 원문입니다. 분류 · 목록 원소가 없으면 함께 더한다. */
        [[nodiscard]] expected<string> makeTextWithLabel( string_view category, string_view label, const float4& uvRect ) const;
        /** @brief 행 @p row 의 라벨을 뺀 원문입니다. 이 파일이 적은 원소는 비게 되는 목록 · 분류까지 지우고, 부모의 것을 대신한 원소와 물려받은 라벨은 `_op="Remove"` 로 적는다. */
        [[nodiscard]] expected<string> makeTextWithoutLabel( const SpriteLibraryRow& row ) const;
        /** @brief @p text 에서 부모의 분류 @p category 를 뺀 원문입니다. 이 파일이 그 분류에 적은 것은 뺀 표시 하나로 바뀐다. */
        [[nodiscard]] static expected<string> makeTextWithoutInheritedCategory( string text, string_view category );
        /** @brief 프레임 사각형을 문서에 적는 글(`u,v,폭,높이`)입니다. */
        [[nodiscard]] static string makeRectText( const float4& uvRect );
        /** @brief 분류 @p category 의 라벨 @p label 의 행 번호입니다. 없으면 비어 있습니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        optional<uint32> findRow( string_view category, string_view label ) const;
        /** @brief 행 @p row 의 프레임을 @p uvRect(u, v, 폭, 높이)로 정합니다. 물려받은 행이면 덮어쓴 라벨을 이 파일에 적는다. */
        [[nodiscard]] FUNCTION( TestCallable )
        bool setLabelRect( uint32 row, const float4& uvRect );

    private:
        vector<SpriteLibraryRow> _listRow;
    };
} // namespace sw::editor
