/**
 * @file CatalogDocument.h
 * @brief 카탈로그 XML 한 파일을 테이블로 편집하는 문서 상태입니다 — 원문, 저장된 원문, 되돌리기 스택, 훑은 결과, 원소 이름별 표(행 · 열). ImGui 를 모릅니다.
 * @details 원문이 유일한 진실입니다. 셀을 고치면 `CatalogXMLText` 가 원문의 그 구간만 바꾸고 새 원문을 다시 훑습니다(주석 · 들여쓰기가 그대로 남는다).
 *          되돌리기는 원문 스냅숏 스택입니다 — 카탈로그 파일은 작아서 스냅숏이 싸고, 셀 · 행 편집과 글 상자 편집이 한 스택에 섭니다.
 *          언리얼 `UDataTable` 편집기가 행을 테이블로 고치고 CSV · JSON 으로 가져오고 내보내는 것에 해당하지만, 이 엔진의 카탈로그는 손으로 읽는 XML 이라 행은 리플렉션 구조체가 아니라 XML 원소입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Editor/Base/Workspace/Asset/CatalogXMLText.h"
#include "Editor/Base/Workspace/Selection/ListSelection.h"
#include "Editor/Base/Workspace/Undo/EditSnapshotHistory.h"
#include "Editor/Panels/Asset/Catalog/Model/CatalogChildSection.h"
#include "Editor/Panels/Asset/Catalog/Model/CatalogInheritanceView.h"

#include "Engine/Data/Serialization/Inherit/DataInheritance.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /**
     * @class CatalogDocument
     * @brief 테이블 편집기가 고치는 카탈로그 파일 하나입니다. 도메인 편집기(어빌리티 카탈로그 창 — GameplayTools 확장)도 같은 원문 편집을 쓰려고 내보낸다(주석 · 들여쓰기를 지키는 편집은 한 벌).
     */
    REFLECT( DevReflect )
    class SW_EDITOR_API CatalogDocument
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 같은 이름의 원소(루트의 자식)를 한 테이블로 묶은 것입니다. */
        struct Group
        {
            string         _name{};
            vector<int32>  _listRow{};     ///< 원소 인덱스(문서 순서)
            vector<string> _listColumn{};  ///< 속성 이름의 합집합(처음 나온 순서)
            string         _duplicateID{}; ///< 두 행이 같이 쓰는 첫 id(규칙 표가 선언한 열쇠 칸, `CatalogInheritanceView::findKeyAttribute`). 없으면 비어 있습니다 — 로더는 겹친 id 를 거절하므로 저장 전에 알린다
        };

        using InteractionDelegate = UndoRecorder::InteractionDelegate;

        /**
         * @brief 되돌리기 명령을 @p stack(문서 패널의 스택)에 올립니다. Ctrl+Z · History 창이 이 문서의 편집을 움직인다. 스택은 이 문서보다 오래 산다. 버리는 사본은 초안 스택(`UndoBufferLimit::makeDraft`)을 준다.
         * @param readInteraction 글 상자 · 칸을 치는 구간을 쥘지 정할 때 읽는 위젯 상호작용입니다. 창은 `EditorWidgets::getEditInteraction` 을 건다. 버리는 사본은 묶지 않는다(편집마다 한 단계).
         */
        explicit CatalogDocument( CommandStack& stack, InteractionDelegate readInteraction = {} );

        /** @brief 원문을 읽어 문서를 처음 상태로 둡니다(저장된 원문 = 이 원문, 스택 비움). 형식이 깨졌으면 false 이고 `getError` 에 이유가 있습니다 — 원문은 글 상자로 고칠 수 있게 남습니다. */
        [[nodiscard]] bool load( string_view text );
        /** @brief 저장에 성공한 뒤 부릅니다. 지금 원문을 저장된 원문으로 삼습니다. */
        void markSaved();
        /** @brief 저장된 원문으로 되돌립니다. 되돌리기 한 단계이므로 버린 편집은 Undo 로 돌아옵니다. */
        void revert();
        /** @brief 디스크를 이 글로 되돌린 뒤 부릅니다. 저장된 원문과 지금 원문이 이 글이 되고, 그전 원문은 Undo 로 돌아옵니다. */
        void replaceSavedText( string_view text );

        /**
         * @brief 원문을 되돌리기 단계 없이 @p text 로 바꿉니다. 문서 패널이 자동 저장 사본 · 옮기기 앞의 편집을 얹고 되돌리기 왕복을 볼 때 부른다. 편집은 `replaceTextChecked` · `replaceText` 다.
         * @details 저장한 원문과 다르면 미저장이고 같으면 깨끗하다. 지금 원문과 같은 글이면 저장 지점을 건드리지 않는다. 훑지 못하는 글도 받는다(오류를 보이며 고친다).
         */
        void applyText( string_view text );

        const string& getText() const { return _source.getText(); }
        /** @brief 원문을 다시 훑을 때마다 오르는 세대입니다(읽기 · 편집 · 되돌리기 모두). 원문에서 파생한 값을 캐시한 쪽이 견준다. */
        uint32        getGeneration() const { return _generation; }
        const string& getSavedText() const { return _state.getSaved(); }
        /** @brief 저장 지점 뒤에 편집이 있으면 true 입니다(스택의 판 번호 — `EditSnapshotHistory::isUnsaved`). */
        bool                  isUnsaved() const { return _state.isUnsaved(); }
        bool                  isParsed() const { return getParsed().isParsed(); }
        const string&         getError() const { return _error; }
        const CatalogXMLText& getParsed() const { return _source.getParsed(); }
        const vector<Group>&  getGroups() const { return _listGroup; }
        /** @brief 모든 표의 행 수입니다. */
        uint32 countRows() const;
        /** @brief 원소 하나의 속성 값입니다. 속성이 없으면 nullptr 입니다(포인터는 다음 편집까지 유효합니다). */
        const string* findCellValue( int32 elementIndex, string_view column ) const;
        /** @brief 부모 파일을 읽는 곳을 줍니다(`load` 전에). 없으면 상속을 보지 않고 원문만 봅니다. 소유하지 않습니다. */
        void setInheritanceSource( DataInheritanceSource* pSource ) { _inheritance.setSource( pSource ); }
        /** @brief 원소가 칸 @p column 을 적지 않으면 물려받을 값입니다(카탈로그 항목 상속). 없으면 nullptr 이고, 포인터는 다음 편집까지 유효합니다. */
        const utf8* findInheritedValue( int32 elementIndex, string_view column ) const;
        /**
         * @brief 행 @p elementIndex 의 칸 @p column 을 지워 부모(`_base`) 값으로 되돌릴 수 있으면 true 입니다 — 휠클릭 "상속값으로"(EditorUI R10)의 조건.
         * @details `_base` 를 적은 루트 행이 그 칸을 적었고, 그 칸이 항목 자신의 칸(열쇠 · `_base`)이 아니어야 한다. 지우면 부모 값이(부모도 안 적었으면 스키마 기본이) 보인다(데이터 상속 규칙).
         */
        [[nodiscard]] bool canRevertToInherited( int32 elementIndex, string_view column ) const;
        /** @brief 항목 상속을 펼치지 못한 이유입니다. 없으면 빈 글입니다. */
        const string& getInheritanceError() const { return _inheritance.getError(); }
        /** @brief 이 원소를 부모로 하는 변형을 만들 수 있으면(규칙 표에 있는 종류의 행이면) true 입니다. */
        bool canCreateVariant( int32 elementIndex ) const;
        /** @brief 행의 자식 원소를 규칙대로 펼친 표들입니다(`CatalogInheritanceView::collectChildSections`). 먼저 출력 목록을 비웁니다. */
        void collectChildSections( int32 elementIndex, vector<CatalogChildSection>& outListSection ) const;
        /** @brief 표의 행 중 속성 값이 @p filter 를 포함하는 행을 문서 순서로 모읍니다(대소문자 무시). 필터가 비면 모두입니다. 먼저 출력 목록을 비웁니다. */
        void collectVisibleRows( const Group& group, string_view filter, vector<int32>& outListRow ) const;

        // ------------------------------------------------------------------------------
        // 편집 — 성공하면 되돌리기 스택에 이전 원문을 한 단계 쌓습니다. 실패하면 아무것도 바뀌지 않고 `getError` 에 이유가 있습니다.
        // ------------------------------------------------------------------------------
        /** @brief 칸을 고칩니다. 물려받을 값과 같은 값이면 적지 않고 그 칸을 지웁니다 — 저장은 부모와 다른 칸만 쓴다(이미 없으면 그대로 두고 true). */
        [[nodiscard]] bool setCell( int32 elementIndex, string_view column, string_view value );
        [[nodiscard]] bool unsetCell( int32 elementIndex, string_view column );
        /**
         * @brief @p groupName 테이블의 끝에 행을 더합니다. 테이블이 없으면 선언한 열쇠 칸 하나(`id="new"`)로, 선언이 없으면 칸 없이 시작합니다.
         * @details 값은 마지막 행을 따른다(그 행에 없는 칸은 적지 않는다) — 빈 값(`cost=""`)을 적으면 로더가 읽지 못해 새 행마다 검증이 실패했다.
         *          규칙 표가 선언한 열쇠 칸(`CatalogInheritanceView::findKeyAttribute`)만 표 안에서 겹치지 않는 값(`new`, `new_2`)이다. 겹친 id 는 로더가 거절한다.
         */
        [[nodiscard]] bool addRow( string_view groupName );
        [[nodiscard]] bool removeRow( int32 elementIndex );
        /** @brief 루트의 자식 원소 하나를 자식째 복사해 바로 뒤에 놓습니다(언리얼 Data Table 의 Duplicate). 선언한 열쇠 칸은 `<값>_copy` 로 겹치지 않게 바꿉니다. */
        [[nodiscard]] bool duplicateRow( int32 elementIndex );
        /** @brief 이 행을 `_base` 로 가리키고 id 만 적은 새 행을 바로 표 끝에 더합니다(언리얼 Create Child Blueprint · 유니티 Prefab Variant). */
        [[nodiscard]] bool createVariant( int32 elementIndex );
        // ------------------------------------------------------------------------------
        // 자식 원소 편집 — 언제나 적은 칸만 바꾼다. 물려받은 원소를 고치면 그 원소만 열쇠와 함께 적고, 부모와 같아지면 칸 · 빈 원소를 지운다. 한 번이 되돌리기 한 단계다.
        // 고친 글이 펼쳐지지 않으면(`_before` 의 없는 열쇠 등) 없던 일로 하고 false 다.
        // ------------------------------------------------------------------------------
        /** @brief 행 아래 @p path 원소의 칸을 고칩니다. 물려받은 원소의 열쇠는 고칠 수 없습니다. 규칙에 없는 칸은 먼저 `overrideChildGroup` 합니다. */
        [[nodiscard]] bool setChildCell( int32 rowIndex, const CatalogChildPath& path, string_view column, string_view value );
        [[nodiscard]] bool unsetChildCell( int32 rowIndex, const CatalogChildPath& path, string_view column );
        /** @brief @p ownerPath 원소 아래에 @p name 원소를 더합니다. 열쇠 칸이면 표 안에서 겹치지 않는 열쇠(`new`, `new_2`)이고, 규칙에 없는 칸이면 마지막 원소의 값을 따릅니다. */
        [[nodiscard]] bool addChildNode( int32 rowIndex, const CatalogChildPath& ownerPath, string_view name, string_view keyAttribute );
        /** @brief 물려받은 원소는 `_op="Remove"` 로 빼고, 이 항목이 더한 원소는 지웁니다. */
        [[nodiscard]] bool removeChildNode( int32 rowIndex, const CatalogChildPath& path );
        /** @brief `_op="Remove"` 를 지워 물려받은 원소를 되돌립니다. */
        [[nodiscard]] bool restoreChildNode( int32 rowIndex, const CatalogChildPath& path );
        /** @brief 합친 순서에서 @p direction 쪽(Previous 면 앞, Next 면 뒤)으로 한 칸 옮깁니다(`_before` · `_after`). 이미 끝이면 아무것도 바뀌지 않습니다. */
        [[nodiscard]] bool moveChildNode( int32 rowIndex, const CatalogChildPath& path, StepDirection direction );
        /** @brief `_before` · `_after` 를 지웁니다. */
        [[nodiscard]] bool resetChildOrder( int32 rowIndex, const CatalogChildPath& path );
        /** @brief 규칙에 없는 칸의 물려받은 원소를 비웁니다(`<X _op="Clear"/>`). */
        [[nodiscard]] bool clearChildGroup( int32 rowIndex, const CatalogChildPath& ownerPath, string_view name );
        /** @brief 규칙에 없는 칸에 적은 것을 모두 지워 다시 물려받습니다. */
        [[nodiscard]] bool inheritChildGroup( int32 rowIndex, const CatalogChildPath& ownerPath, string_view name );
        /** @brief 규칙에 없는 칸의 물려받은 원소를 이 항목에 그대로 적어 고칠 수 있게 합니다. 글 값이 있는 원소는 글 상자에서 고칩니다(false). */
        [[nodiscard]] bool overrideChildGroup( int32 rowIndex, const CatalogChildPath& ownerPath, string_view name );
        /** @brief 어느 깊이의 원소든 @p parentIndex 의 마지막 자식으로 `<name a="…" />` 를 더합니다(곡선 키처럼 중첩된 원소를 고치는 길). 부모가 없으면 false 입니다. */
        [[nodiscard]] bool addChild( int32 parentIndex, string_view name, const vector<CatalogXMLNewAttribute>& listAttribute );
        /** @brief 여러 단계로 고친 원문을 한 단계로 넣습니다. 훑지 못하는 글이면 거절합니다. */
        [[nodiscard]] bool replaceTextChecked( string_view text );
        /**
         * @brief 글 상자 편집입니다. 훑지 못하는 글도 받습니다(`isParsed` 가 false 가 되고 테이블은 비어 보입니다).
         * @details 글 상자가 활성인 동안의 연속 입력은 끄는 구간 하나라 되돌리기 한 단계입니다(칸을 떠난 뒤 `flushEdit` 가 올린다). 글자마다 쌓으면 스택이 금방 찬다.
         */
        void replaceText( string_view text );
        /** @brief 쥔 편집 구간이 있고 칸을 떠났으면 한 단계로 올립니다. 창이 그리기마다 부른다. */
        void flushEdit() { _state.flush(); }
        /** @brief 문서 밖에서 고친 편집의 실패 이유를 남깁니다. */
        void setError( string_view error ) { _error = string( error ); }
        /** @brief 원문 읽기 · 고치기의 실패를 상태 글로 남깁니다(`<대상>: <문장>` — 읽기 오류는 `line N: …`). */
        void setError( const Error& error );

        // 되돌리기 · 다시 하기는 만들 때 받은 스택에만 있다(창은 `undoDocument`, 테스트는 자기 스택). 문서에 두면 스택을 나눠 쓸 때 남의 맨 위 명령을 되돌린다.
        /**
         * @brief 되돌리기 · 다시 하기가 원문을 넣은 뒤 부를 일 @p onApplied 를 겁니다(창의 표 편집기 비우기 · 도메인 모델 다시 짓기). 하나만 건다.
         * @details 넣기 콜백에서 돌아서 Ctrl+Z · History 창 · 단추 어느 입구로 되돌려도 같다. 단추 핸들러에 두면 Ctrl+Z 뒤에 표가 옛 원문을 가리킨다.
         */
        void setUndoAppliedDelegate( Delegate<void()> onApplied ) { _onUndoApplied = std::move( onApplied ); }

    private:
        /** @brief 원문을 @p text 로 두고 다시 훑은 뒤 적용 콜백을 부릅니다. 저장 지점은 부르는 쪽이 정한다. */
        void assignText( string_view text );
        /** @brief 원문을 @p text 로 두고 표를 다시 짓습니다. 훑지 못하는 글도 받고 `_error` 에 이유를 둡니다. */
        void replaceSource( string_view text );
        /** @brief 바뀐 원문(`_source`)에서 표 · 상속을 다시 짓습니다. 원문을 바꾼 쪽이 부른다. 앞 오류는 지운다. */
        void rebuildFromSource();
        /** @brief 훑을 수 있는 글 @p text 를 원문으로 넣습니다(기록하지 않는다 — 편집 창구의 mutate 본체). 훑지 못하면 `_error` 를 적고 false 입니다. */
        [[nodiscard]] bool applyParsedText( string_view text );
        /** @brief 자식 편집의 글을 넣습니다. 펼치지 못하게 되는 글이면 없던 일로 하고 false 입니다. */
        [[nodiscard]] bool commitChildEdit( string_view text );
        /** @brief 항목 표의 행이고 훑은 문서면 true 이고, 아니면 `_error` 를 적고 false 입니다. */
        [[nodiscard]] bool validateChildRow( int32 rowIndex );
        /** @brief 훑은 문서에 원소 @p elementIndex 가 있으면 true 이고, 아니면 `_error` 를 적고 false 입니다(편집 함수의 첫 검사). */
        [[nodiscard]] bool validateElement( int32 elementIndex );
        /** @brief 원소를 찾지 못한 편집의 실패입니다 — `_error` 를 적고 false 입니다. */
        [[nodiscard]] bool failNotParsed();
        /** @brief 원문 고치기(`CatalogXMLText` 의 편집 함수)의 결과를 받습니다. 고치기가 실패했으면 그 이유를 상태 글로 남기고 false 입니다. */
        [[nodiscard]] bool applyEdit( const expected<string>& edited );
        /** @brief 문서 루트 원소의 이름입니다. 훑지 못했으면 빈 문자열입니다. */
        FUNCTION( TestCallable )
        string getRootName() const;

    private:
        CatalogXMLSource            _source; ///< 지금 원문(정본)과 훑은 결과
        EditSnapshotHistory<string> _state;  ///< 저장된 원문 · 되돌리기
        string                      _error;
        vector<Group>               _listGroup;
        CatalogInheritanceView      _inheritance;
        Delegate<void()>            _onUndoApplied; ///< `setUndoAppliedDelegate`
        uint32                      _generation;    ///< `rebuildFromSource` 마다 하나 오른다
    };

    /**
     * @class CatalogVisibleRows
     * @brief 표마다 행 거르개(`CatalogDocument::collectVisibleRows`)를 지난 행을 들고 있습니다. 문서 세대와 거르개 글이 같으면 다시 거르지 않습니다.
     * @details 창이 프레임마다 모든 표를 거르면 행 수 × 칸 수가 프레임마다 든다(거르개가 비어도 행 목록을 복사한다).
     */
    class SW_EDITOR_API CatalogVisibleRows
    {
    public:
        /** @brief @p document 의 모든 표를 @p filter 로 거릅니다. 문서 · 세대 · 거르개가 지난번과 같으면 아무것도 하지 않습니다. */
        void sync( const CatalogDocument& document, string_view filter );
        /** @brief 표 번호 @p groupIndex(`CatalogDocument::getGroups` 의 순서)의 보이는 행입니다. `sync` 뒤에 부릅니다. */
        const vector<int32>& get( size_t groupIndex ) const { return _listGroupRow[groupIndex]; }

    private:
        const CatalogDocument* _pDocument{ nullptr }; ///< 주소만 견준다
        uint32                 _generation{ 0 };
        string                 _filter;
        vector<vector<int32>>  _listGroupRow;
    };
} // namespace sw::editor
