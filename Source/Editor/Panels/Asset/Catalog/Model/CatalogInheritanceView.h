/**
 * @file CatalogInheritanceView.h
 * @brief 카탈로그 창이 고치는 원문의 항목 상속을 펼쳐 "이 칸을 지우면 무슨 값인가" 에 답합니다(ImGui 없음).
 * @details 창은 언제나 원문을 고치므로 저장은 적은 칸만 쓴다. 이 보기는 물려받은 값을 보여 주고, 부모와 같은 값을 적으면 그 칸을 지우게 한다(`CatalogDocument::setCell`).
 *          언리얼 Details 패널이 아키타입과 같은 칸을 표시하고 다른 칸만 저장하는 것과 같은 일이다. 합치기는 엔진의 `DataCatalogInheritance` 하나이며 여기서 다시 적지 않는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"

#include "Editor/Panels/Asset/Catalog/Model/CatalogChildSection.h"

#include "Engine/Data/Serialization/Inherit/DataCatalogInheritance.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"

namespace sw::editor
{
    struct CatalogXMLElement;
    class CatalogXMLText;

    /** @class CatalogInheritanceView @brief 파일 머리말을 참고하세요. */
    class CatalogInheritanceView
    {
    public:
        CatalogInheritanceView();

        /** @brief 부모 파일을 읽는 곳입니다. 없으면 보기가 꺼져 있습니다. 소유하지 않습니다. */
        void setSource( DataInheritanceSource* pSource )
        {
            _pSource = pSource;
            clearParentFiles();
        }
        /**
         * @brief 펼쳐 둔 부모 파일을 버립니다(다음 `rebuild` 가 다시 읽는다). 글자마다 다시 읽지 않도록 문서를 다시 열거나 저장할 때만 부른다.
         * @details shortcut: 그 사이 밖에서 고친 부모 파일은 옛 값이 보인다. 문제가 되면 에셋 변경 알림으로 버린다.
         */
        void clearParentFiles() { _listParentFile.clear(); }
        /** @brief 원문이 바뀔 때마다 다시 펼칩니다. 규칙 표(`DataCatalogInheritance::kTableAssetID`)에 없는 루트이거나 부모를 읽는 곳이 없으면 꺼집니다(열쇠 선언은 읽는 곳 없이도 읽는다). */
        void rebuild( string_view text, const CatalogXMLText& parsed );

        /** @brief 규칙 표에 있는 카탈로그를 보고 있으면 true 입니다. */
        bool isActive() const { return _bActive == SW_TRUE; }
        /** @brief 펼치지 못했으면 이유입니다(자세한 오류는 로그). 고치는 중에 잠시 깨질 수 있어 편집을 막지 않습니다. */
        const string& getError() const { return _error; }
        /**
         * @brief 규칙 표가 항목 종류 @p type 에 선언한 id 칸입니다. 규칙에 없는 루트 · 종류이면 nullptr 입니다.
         * @details 부모를 읽는 곳이 없어도 답한다. 새 행 · 복사한 행의 겹치지 않는 id 와 겹친 id 경고가 이 선언만 본다(언리얼 DataTable 의 RowName 처럼 열쇠는 선언이고 칸 이름으로 짐작하지 않는다).
         */
        const string* findKeyAttribute( string_view type ) const;
        /** @brief 행 @p row 가 칸 @p column 을 적지 않으면 물려받을 값입니다. 없으면 nullptr 이고, 포인터는 다음 `rebuild` 까지 유효합니다. */
        const utf8* findInherited( const CatalogXMLElement& row, string_view column ) const;
        /** @brief 행이 물려받는 칸 이름을 목록 끝에 더합니다(겹침은 거르지 않는다 — 부르는 쪽이 다 모은 뒤 한 번 거른다). 표의 열이 됩니다. */
        void collectInheritedColumns( const CatalogXMLElement& row, vector<string>& inoutListColumn ) const;
        /**
         * @brief 행의 자식 원소를 규칙대로 펼친 표들입니다. 먼저 출력 목록을 비웁니다. 펼치지 못했거나 규칙에 없는 행이면 비어 있습니다.
         * @details 규칙의 칸은 원소가 없어도 구역이 선다(더할 수 있어야 한다). 줄의 순서는 합친 결과의 순서이고, 합친 결과에서 빠진 `_op="Remove"` 원소는 그 구역 끝에 온다.
         */
        void collectChildSections( const CatalogXMLText& parsed, int32 rowIndex, vector<CatalogChildSection>& outListSection ) const;

        /** @brief 행의 부모 항목입니다(같은 파일 · 다른 파일 · 파일 상속의 같은 id). 없으면 무효입니다. */
        XMLNode findParentEntry( const CatalogXMLElement& row ) const;
        /** @brief 행을 합친 결과입니다. 펼치지 못했으면 무효입니다. */
        XMLNode findFlatEntry( const CatalogXMLElement& row ) const;
        /** @brief 행 아래 @p path 원소의 규칙입니다. 규칙에 없는 칸이면(통째로 바뀐다) nullptr 입니다. */
        const DataInheritanceSchema* findChildSchema( const CatalogXMLElement& row, const CatalogChildPath& path ) const;

        /** @brief 원문의 원소 @p ownerIndex 아래에서 @p step 원소의 번호입니다. 없으면 비어 있고, 담는 원소를 적지 않았으면(@p ownerIndex 가 비면) 그 아래도 없습니다. */
        static optional<int32> findWrittenChild( const CatalogXMLText& parsed, optional<int32> ownerIndex, const CatalogChildStep& step );
        /** @brief @p start 에서 @p path 를 따라 내려간 원소입니다. 없으면 무효입니다. */
        static XMLNode findByPath( const XMLNode& start, const CatalogChildPath& path );

    private:
        /** @brief 한 문서의 한 종류 항목을 열쇠 값으로 찾는 색인입니다. 같은 열쇠가 둘이면 앞의 항목이 남습니다(옛 선형 탐색과 같다). 글은 문서가 쥔다. */
        struct TypeIndex
        {
            string                              _type;
            unordered_map<string_view, XMLNode> _mapEntry;
        };
        /** @brief 문서마다 종류별 색인을 처음 찾을 때 짓습니다. 문서는 `rebuild` 에서만 바뀌므로 거기서 함께 비웁니다. */
        struct EntryTable
        {
            vector<TypeIndex> _listType;
        };
        struct ParentFile
        {
            string             _assetID;
            XMLDocument        _doc;
            mutable EntryTable _table;
        };

        void addParentFile( string_view assetID );
        /** @brief @p root 아래 @p type 항목 가운데 열쇠 칸 @p keyAttribute 가 @p id 인 첫 항목입니다. 없으면 무효입니다. 한 행마다 항목 수만큼 훑지 않는다. */
        static XMLNode findIndexedEntry( const XMLNode& root, EntryTable& inoutTable, string_view type, const string& keyAttribute, string_view id );

    private:
        DataInheritanceSchema  _schema;
        XMLDocument            _flatDoc;        ///< 지금 원문을 펼친 문서
        mutable EntryTable     _flatTable;      ///< `_flatDoc` 의 색인
        vector<ParentFile>     _listParentFile; ///< 다른 파일의 부모를 펼친 문서
        string                 _rootBase;       ///< 루트의 `_base`
        string                 _error;
        DataInheritanceSource* _pSource;
        uint8                  _bActive : 1;
        uint8                  _bListed : 1; ///< 루트가 규칙 표에 있어 `_schema` 를 읽었다(부모를 읽는 곳과 따로)
    };
} // namespace sw::editor
