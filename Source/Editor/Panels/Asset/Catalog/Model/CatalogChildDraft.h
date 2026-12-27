/**
 * @file CatalogChildDraft.h
 * @brief 카탈로그 문서 편집 한 번의 초안 글입니다. 자식 원소 편집(`CatalogDocument::setChildCell` 등)과 곡선 키 편집(`CatalogCurve`)이 함께 쓴다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Editor/Common/Workspace/Asset/CatalogXMLText.h"
#include "Editor/Panels/Asset/Catalog/Model/CatalogDocument.h"

namespace sw
{
    class XMLNode;
} // namespace sw

namespace sw::editor
{
    /**
     * @class CatalogChildDraft
     * @brief 문서 글의 사본을 고칠 때마다 다시 훑고, 다 고친 글 하나를 문서에 넣어 되돌리기 한 단계가 됩니다(되돌리기 스택을 들지 않는다).
     * @details 원소 번호는 문서 순서라 행의 안쪽을 고쳐도 행과 그 앞 원소의 번호는 그대로다. 경로의 원소는 고칠 때마다 다시 찾는다.
     *          실패 이유는 문서의 상태 글(`CatalogDocument::setError`)에 남긴다 — 편집 함수는 참 · 거짓만 돌려주고 패널이 그 글을 보인다.
     */
    class CatalogChildDraft
    {
    public:
        /** @param rowIndex 경로(`find` · `ensure`)가 시작하는 원소입니다. 경로를 쓰지 않는 편집(곡선)은 고칠 원소를 준다. */
        CatalogChildDraft( string_view text, int32 rowIndex, CatalogDocument& document );

        const string&            getText() const { return _text; }
        const CatalogXMLText&    getParsed() const { return _parsed; }
        const CatalogXMLElement& get( int32 index ) const { return _parsed.getElement( index ); }

        /** @brief 경로의 원소입니다. 빈 경로는 행 자신이고, 적지 않았으면 비어 있습니다. */
        [[nodiscard]] optional<int32> find( const CatalogChildPath& path ) const;
        /** @brief 경로의 원소를 없으면 위부터 열쇠만 적어 만듭니다. 실패하면 비어 있고 이유는 문서의 상태 글에 있습니다. */
        [[nodiscard]] optional<int32> ensure( const CatalogChildPath& path );
        [[nodiscard]] bool            appendChild( int32 ownerIndex, string_view name, const vector<CatalogXMLNewAttribute>& listAttribute );
        /** @brief 원소의 원문을 그대로 @p ownerIndex 의 마지막 자식으로 옮깁니다. */
        [[nodiscard]] bool moveToEnd( int32 elementIndex );
        [[nodiscard]] bool setAttribute( int32 elementIndex, string_view name, string_view value );
        /** @brief 칸이 없으면 할 일이 없습니다. */
        [[nodiscard]] bool removeAttribute( int32 elementIndex, string_view name );
        /** @brief 원소를 지웁니다. 담던 원소에 글이 남지 않으면 자기 닫힘으로 되돌립니다 — 더했다 지우면 원문이 처음과 같아야 한다. */
        [[nodiscard]] bool removeElement( int32 elementIndex );
        /** @brief @p ownerIndex 아래 이름이 @p name 인 원소를 모두 지웁니다. */
        [[nodiscard]] bool removeGroup( int32 ownerIndex, string_view name );
        /** @brief 합친 원소 @p node 를 자식째 @p ownerIndex 아래에 적습니다. 글 값은 옮기지 못해 오류입니다. */
        [[nodiscard]] bool copyNode( int32 ownerIndex, const XMLNode& node );

    private:
        /** @brief 고친 글을 받아 다시 훑습니다. 고치기나 훑기가 실패하면 문서에 이유를 남기고 false 입니다. */
        [[nodiscard]] bool accept( expected<string>&& edited );
        [[nodiscard]] bool accept( string&& edited );

    private:
        string           _text;
        CatalogXMLText   _parsed;
        int32            _rowIndex;
        CatalogDocument& _document;
    };
} // namespace sw::editor
