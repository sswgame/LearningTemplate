/**
 * @file EditorPropertyGrid.h
 * @brief 리플렉션 객체의 프로퍼티, 메서드, 이벤트를 그리고 편집하는 그리드입니다. 인스펙터, 환경설정, 다중 선택이 함께 씁니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Localization/EditorDataLocalization.h"
#include "Editor/Shell/Input/Model/EditorInputAction.h"
#include "Editor/Shell/Widget/Model/EditorTextFieldDraft.h"
#include "Editor/Shell/Widget/PropertyGrid/DeclaredNameCombo.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridBuiltinValue.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridComponentChoice.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridViewModel.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridViewState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct FunctionInfo;
    struct TypeInfo;
} // namespace sw

namespace sw::editor
{
    class ScopedEditorTable;
    class ScopedEditorTreeNode;
    class ScopedEditorID;
    class ScopedEditorChrome;

    /** @brief `EditorPropertyGrid::drawMethodsAndEvents` 가 그릴 멤버입니다. */
    ENUM()
    enum class PropertyGridMemberList : uint8
    {
        Methods = 0,      ///< 메서드만(인스펙터의 오브젝트 절)
        MethodsAndEvents, ///< 메서드 뒤에 이벤트까지(인스펙터의 컴포넌트 절)
    };

    /** @brief `EditorPropertyGrid::drawItemEditor` 에서 이번 프레임에 누른 목록 원소 연산입니다. */
    ENUM()
    enum class EditorItemEdit : uint8
    {
        None,
        Duplicate,
        Remove,
    };

    /**
     * @class EditorPropertyGrid
     * @brief 리플렉션 객체의 프로퍼티를 그리고 편집합니다. 상속한 프로퍼티, 카테고리, EditCondition, 컨테이너, enum, 중첩 구조체를 지원합니다.
     * @details 언리얼의 `IDetailsView` 에 해당한다. 대상 하나마다 모델이 값 행을 모으고(`PropertyGridViewModel::gather`), 그리드는 행을 그려 편집을 행 번호로
     *          모델 명령에 돌려준다 — 멤버 주소를 보지 않는다. 화면 밖 행은 높이만 차지한다(값을 채우지 않는다). 검색 입력란은 그리드가 가지고 있다.
     */
    class SW_EDITOR_API EditorPropertyGrid
    {
    public:
        /**
         * @struct ItemEditorDesc
         * @brief `EditorPropertyGrid::drawItemEditor` 가 그릴 목록 원소 편집 칸입니다. 글 · 이름은 정적 글이거나 부른 프레임 동안 사는 글입니다.
         */
        struct ItemEditorDesc
        {
            EditorPropertyGridTarget _target{};            ///< 고른 원소입니다. `_pInstance` 가 nullptr 이면 고른 원소가 없는 것이다
            hashed_string            _hiddenProperty{};    ///< 그리드가 감출 칸(빈 이름이면 없다)
            const utf8*              _pBaseID{ "" };       ///< 물려받은 부모의 에셋 id(빈 글이면 안내를 그리지 않는다)
            const utf8*              _pNotEditableText{};  ///< 고칠 수 없는 문서일 때의 까닭
            const utf8*              _pSelectText{};       ///< 고른 원소가 없을 때의 안내
            const utf8*              _pDuplicateTip{};     ///< 복사 단추의 툴팁(nullptr 이면 없다)
            const utf8*              _pDuplicateID{};      ///< 복사 단추의 안정 id
            const utf8*              _pRemoveID{};         ///< 빼기 단추의 안정 id
            const utf8*              _pDuplicateMark{};    ///< 시나리오가 복사 단추를 누르는 표식
            const utf8*              _pRemoveMark{};       ///< 시나리오가 빼기 단추를 누르는 표식
            const utf8*              _pSearchMark{};       ///< 시나리오가 검색 입력란을 누르는 표식
            bool                     _bEditable{ false };  ///< 편집 사본이 열려 있다
            bool                     _bCanRemove{ false }; ///< 원소를 뺄 수 있다(마지막 하나는 빼지 않는다)
        };

        /** @brief 칸 위 Ctrl+C 의 입력 맵 액션입니다(`editor.input.xml` 의 `Editor.Global` — 행 메뉴의 Copy Value 와 같다. 그리드 창이 포커스일 때만 읽는다). */
        static constexpr EditorInputAction kActionCopyValue = EditorInputAction::PropertyCopyValue;
        /** @brief 칸 위 Ctrl+V 의 입력 맵 액션입니다(행 메뉴의 Paste Value 와 같다 — 형식 검사를 지난 글만 붙인다). */
        static constexpr EditorInputAction kActionPasteValue = EditorInputAction::PropertyPasteValue;

        EditorPropertyGrid();
        ~EditorPropertyGrid(); ///< .cpp 에 둔다 — 멤버 `vector<ScopedEditorID>` · `vector<ScopedEditorTreeNode>` 의 형식은 거기서만 온전하다
        EditorPropertyGrid( const EditorPropertyGrid& )            = delete;
        EditorPropertyGrid& operator=( const EditorPropertyGrid& ) = delete;

        /**
         * @brief 그리드 위에 검색 입력란을 한 줄로 그립니다.
         * @param pMarkKey 값을 주면 지우기 버튼 없이 그리고 입력란에 이 이름을 남깁니다. 시나리오가 이 입력란을 누를 때 씁니다.
         */
        void drawSearchBar( const utf8* pMarkKey = nullptr );
        /**
         * @brief 검색 입력란과 그 오른쪽의 보기 옵션 버튼을 한 줄로 그립니다. 옵션은 바뀐 프로퍼티만 보기, 모두 펼치기, 모두 접기입니다.
         * @details 언리얼 Details 의 View Options(Show Only Modified Properties · Expand All · Collapse All)에 해당한다.
         *          펼치기 · 접기 요청은 이번 프레임에 그리는 모든 카테고리 머리에 적용하고 `endFrame` 이 지운다.
         */
        void drawSearchBarWithOptions( const utf8* pFieldTooltip = nullptr );
        /** @brief 이번 프레임의 펼치기(1) · 접기(-1) 요청을 반환합니다. 0 이면 요청이 없습니다. 컴포넌트 카드처럼 그리드 밖 머리에도 적용할 때 씁니다. */
        OpenAllRequest getOpenAllRequest() const { return _openAllRequest; }
        /** @brief 프레임 끝에 부릅니다. 펼치기 · 접기 요청을 지웁니다. */
        void endFrame()
        {
            _openAllRequest = OpenAllRequest::None;
            _model.endFrame(); // 닫힌 편집 구간을 되돌리기에 남긴다(그리기를 모두 마친 뒤 — 남기기는 이번 프레임의 쓰기 요청 뒤 게임 단계에 선다)
        }
        /** @brief 이 그리드의 편집 모델입니다 — 확장 영역의 편집 구간을 여는 View(`PropertyGridUndo::trackComponentRegion`)가 쓴다. */
        PropertyGridViewModel& editModel() { return _model; }
        /** @brief 현재 검색어를 반환합니다. 비어 있으면 빈 문자열입니다. 환경설정 창이 섹션을 거를 때 씁니다. */
        const utf8* getFilterText() const { return _propertyFilter.c_str(); }
        /**
         * @brief 대상의 프로퍼티를 그립니다. @p listDrawnName 은 이미 다른 곳(인스펙터 확장)이 그린 이름이므로 다시 그리지 않습니다.
         * @param pSectionTitle 그릴 프로퍼티가 있을 때만 위에 두는 구분선의 제목입니다. nullptr 이면 구분선이 없습니다.
         */
        void drawProperties( const EditorPropertyGridTarget& target, const utf8* pSectionTitle, const vector<hashed_string>& listDrawnName );
        /**
         * @brief 반사 문서의 목록 원소 하나(효과의 방출기 · 물리 에셋의 바디)의 편집 칸을 그립니다 — 고칠 수 없으면 까닭, 물려받은 문서면 부모 안내, 복사 · 빼기 단추, 검색 줄, 원소의 프로퍼티.
         * @return 누른 복사 · 빼기입니다. 원소 주소가 바뀌는 편집이라 프로퍼티를 다 그린 뒤에 돌려주니 부른 쪽이 그 자리에서 명령을 낸다.
         */
        [[nodiscard]] EditorItemEdit drawItemEditor( const ItemEditorDesc& desc );
        /** @brief 대상 타입의 메서드(FUNCTION)를 그리고, @p list 가 `MethodsAndEvents` 면 이벤트도 그립니다. 인스펙터의 Methods 영역입니다. */
        void drawMethodsAndEvents( const EditorPropertyGridTarget& target, PropertyGridMemberList list );
        /** @brief 목록에 오를 메서드가 있을 때만 "Methods" 머리와 메서드를 그립니다. 다중 선택의 공통 컴포넌트마다 부른다(메서드 없는 컴포넌트에 빈 절을 쌓지 않는다). */
        void drawListedMethods( const EditorPropertyGridTarget& target );
        /**
         * @brief 즐겨찾기 집합을 연결합니다. 연결하면 프로퍼티 행의 우클릭 메뉴에 즐겨찾기 토글이 생기고 즐겨찾기 행 이름 앞에 별을 그립니다. nullptr 이면 끕니다.
         * @details 집합의 주인은 인스펙터 패널이다. 환경설정 창처럼 즐겨찾기가 없는 그리드는 연결하지 않는다. 토글하면 저장 파일에 바로 쓴다.
         */
        void setFavorites( PropertyGridFavorites* pFavorites ) { _model.setFavorites( pFavorites ); }
        /** @brief 메서드 액션 즐겨찾기 집합을 연결합니다 — 별을 켠 메서드는 목록 맨 위에 선다(반복 작업용 액션 목록). 집합의 주인은 인스펙터 패널이다. */
        void setActionFavorites( PropertyGridFavorites* pActionFavorites ) { _model.setActionFavorites( pActionFavorites ); }
        /**
         * @brief 대상의 프로퍼티 중 즐겨찾기한 것만 타입 이름 머리 아래에 그립니다. 그릴 것이 없으면 아무것도 그리지 않습니다.
         * @details 인스펙터 맨 위 Favorites 구역이 쓴다. 키는 대상 타입 이름과 프로퍼티 이름이다(`PropertyGridFavorites::makeKey`).
         */
        void drawFavoriteProperties( const EditorPropertyGridTarget& target );

        /** @brief 배치 묶음을 새로 지은 횟수입니다(감시 값 `Editor.InspectorLayoutRebuildCount` — 선택 · 검색 글이 그대로면 늘지 않는다). */
        uint32 getLayoutRebuildCount() const { return _model.getLayoutRebuildCount(); }
        /** @brief 마지막으로 그린 프레임의 메서드 행 수입니다(감시 값 `Editor.InspectorMethodRows`). */
        uint32 getMethodRowCount() const { return _methodRowCount; }
        /** @brief 마지막으로 그린 프레임에 `CallInEditor` 가 없어 숨긴 메서드 수입니다(감시 값 `Editor.InspectorHiddenMethods`). 진단 보기를 켜면 0 입니다. */
        uint32 getHiddenMethodCount() const { return _hiddenMethodCount; }
        /** @brief 마지막으로 그린 프레임에 목록 맨 위에 그린 액션 즐겨찾기 메서드 행 수입니다(감시 값 `Editor.InspectorFavoriteMethodRows`). */
        uint32 getFavoriteMethodRowCount() const { return _favoriteMethodRowCount; }
        /** @brief 마지막 호출의 결과입니다(감시 값 `Editor.InspectorCallTargets` · `Editor.InspectorCallFailures`). */
        const PropertyGridInvokeResult& getLastInvokeResult() const { return _model.getLastInvokeResult(); }
        /** @brief 마지막으로 그린 프레임에 값을 채운 프로퍼티 행 수입니다(감시 값 `Editor.InspectorFilledRows` — 화면 밖 행은 세지 않는다). */
        uint32 getFilledRowCount() const { return _filledRowCount; }
        /** @brief 마지막으로 그린 프레임에 화면 밖이라 높이만 둔 깊이 0 행 수입니다(감시 값 `Editor.InspectorSkippedRows`). */
        uint32 getSkippedRowCount() const { return _skippedRowCount; }

    private:
        /** @brief 행 하나가 연 범위입니다(ImGui id · 막기 · 트리 노드). 다음 행의 깊이가 이 깊이 이하이면 닫는다. */
        struct ScopedOpenRow
        {
            uint32 _rowID{ 0 };
            uint16 _depth{ 0 };
            uint8  _bTreeOpen{ 0 }; ///< 트리 노드를 열었다(닫을 때 트리 범위 하나를 뺀다)
        };

        /** @brief ImGui 프레임이 바뀌었으면 프레임마다 세는 수(메서드 · 채운 행 · 건너뛴 행)를 0 으로 되돌립니다. */
        void resetFrameCounts();
        /** @brief 이번 프레임의 화면 · 행 높이로 gather 가 받는 그리기 영역을 만듭니다. */
        static PropertyGridRowVisibleRange makeRowVisibleRange();
        /** @brief 묶은 대상의 값 행을 모아 그립니다. 그릴 프로퍼티가 있을 때만 @p pSectionTitle 구분선을 둡니다. */
        void drawTargetProperties( const utf8* pSectionTitle, const vector<hashed_string>& listDrawnName );
        /** @brief `_viewState` 의 행을 위에서 아래로 그립니다 — 카테고리마다 표 하나, 자식 행은 부모 칸 안에. */
        void drawRows();
        /** @brief 카테고리 머리를 그리고 펴져 있으면 표를 엽니다. 연 표의 범위를 돌려준다(접혀 있으면 닫힌 범위). */
        ScopedEditorTable drawCategoryRow( const PropertyValueRow& row );
        /** @brief 화면 밖 행 묶음(`Skipped`, 행 @p firstIndex 부터)을 높이만 차지하는 표 행 하나로 둡니다. 다음 행 자리를 돌려줍니다. */
        uint32 drawSkippedRows( uint32 firstIndex );
        /** @brief 표의 새 행을 엽니다. 앞 깊이 0 행의 높이를 잰다(행 시작에서 행 시작까지). */
        void beginTableRow( float32 minHeight );
        /** @brief 열린 표 @p table 을 닫습니다. 마지막 깊이 0 행의 높이를 잰다. */
        void endTable( ScopedEditorTable& table );
        /** @brief 깊이 0 행의 이름 칸(혼합 표시 · 즐겨찾기 별 · 이름 · 행 메뉴 · 되돌리기 단추)을 그립니다. */
        void drawRowNameColumn( const PropertyValueRow& row );
        /** @brief 이름 글을 오른쪽 클릭하면 열리는 행 메뉴(즐겨찾기 · 기본값 · 복사 · 붙여넣기 · 에셋 칸의 찾기 · 참조)입니다. */
        void drawPropertyRowMenu( const PropertyValueRow& row );
        /** @brief 에셋 칸 행 메뉴의 Browse to Asset · Find References(콘텐츠 브라우저의 에셋 명령)입니다. 에셋 칸이 아니면 아무것도 그리지 않습니다. */
        void drawAssetRowMenuItems( const PropertyValueRow& row );
        /** @brief 행이 기본값과 다르고 기본값이 있으면 true 입니다 — 되돌리기 단추 · 휠클릭(R10)의 조건입니다. */
        static bool canResetRow( const PropertyValueRow& row );
        /** @brief 클립보드 글 @p pClipboard 를 행에 붙일 수 있으면 true 입니다(타입 핸들이 아니고 그 칸 타입으로 읽힌다 — R13). */
        [[nodiscard]] bool isPasteAllowed( const PropertyValueRow& row, const utf8* pClipboard ) const;
        /** @brief 행의 값 글을 클립보드에 씁니다(Copy Value · 칸 위 Ctrl+C). */
        void copyRowValue( const PropertyValueRow& row ) const;
        /** @brief 클립보드 글 붙이기를 행을 다 그린 뒤로 미룹니다(Paste Value · 칸 위 Ctrl+V). */
        void requestPaste( const PropertyValueRow& row, const utf8* pClipboard );
        /**
         * @brief 방금 그린 이름 글 · 값 묶음 위의 포인터 · 키입니다. @p bResetRequested 면 기본값 되돌리기를 미루고(R10),
         *        @p bHovered(그 위에 포인터가 있다)이고 Ctrl+C · Ctrl+V 액션이 발화했으면 복사 · 붙여넣기입니다(R13).
         */
        void handleRowPointer( const PropertyValueRow& row, bool bResetRequested, bool bHovered );
        /** @brief 입력 맵 액션 @p action 의 단축키 글(메뉴 오른쪽)입니다. 묶인 키가 없으면 빈 글입니다. */
        static string findShortcutLabel( EditorInputAction action );
        /**
         * @brief 행 하나의 범위를 열고(ImGui id · 막기) 자식 행 앞머리와 값 위젯을 그립니다. 노드가 펴져 있으면 범위가 자식 행까지 이어진다.
         */
        void openRowScope( const PropertyValueRow& row );
        /** @brief 범위 하나를 닫습니다 — 컨테이너의 "추가" 입력란, 트리 범위 빼기(`_listOpenNode`), 막기 끝, 깊이 0 행의 값 표식. */
        void closeRowScope();
        /** @brief 값 위젯을 그립니다. 그리기 확장이 먼저 그리고, 맡지 않으면 행 종류대로 그립니다. 펴진 노드면 true 이고 그 트리 범위를 `_listOpenNode` 에 쌓는다. */
        bool drawRowWidget( const PropertyValueRow& row );
        /** @brief 노드(구조체 · 컨테이너) 머리입니다. 펴졌으면 true 이고 그 트리 범위를 `_listOpenNode` 에 쌓는다. 상태가 바뀌었으면 모델에 돌려준다. */
        bool drawNodeHeader( const PropertyValueRow& row );
        /** @brief 열거형 값 행의 콤보입니다. 고른 값은 모델 명령으로 돌려준다. */
        void drawEnumRow( const PropertyValueRow& row );
        /** @brief 원소가 곧 키인 시퀀스(`set`)의 원소 하나입니다(지우기 단추 · 글 입력란 — Enter 로 고치면 지우고 다시 넣는다). */
        void drawKeyedElementRow( const PropertyValueRow& row );
        /** @brief 컨테이너 끝의 "추가" 텍스트 입력란입니다. Enter 로 비어 있지 않은 값을 입력했으면 true 를 반환하고, @p outText 에 담은 뒤 입력란을 비웁니다. */
        bool drawContainerAddRow( const utf8* pHint, string& outText );
        /** @brief 이번 프레임에 미룬 편집(컨테이너 더하기 · 지우기 · 바꾸기, 행 메뉴의 붙여넣기 · 기본값)을 모델에 부릅니다. 행을 다 그린 뒤 — 행 표의 원소 자리가 그리는 동안 살아 있게 한다. */
        void applyPendingRowEdit();
        /** @brief 타입의 메서드(FUNCTION) 목록을 그립니다. */
        void drawTypeMethods( const TypeInfo* pTypeInfo );
        /**
         * @brief 메서드 하나를 그립니다. 인자 없는 CallInEditor 는 "Run" 단추 하나, 나머지는 머리 · 인자 입력란 · "Invoke" 단추입니다. 생성자는 건너뜁니다.
         * @details 기본 목록은 `CallInEditor` 만이다(언리얼 Details 의 CallInEditor 단추와 같다). 나머지는 보기 옵션의 진단 보기(`_bShowAllMethods`)에서만 그린다.
         */
        void drawTypeMethod( const TypeInfo* pTypeInfo, const FunctionInfo& method );
        /** @brief 마지막 호출의 결과 한 줄을 그립니다 — 성공이면 반환값(없으면 대시), 실패면 오류 아이콘 · 첫 실패 갈래 · 실패 수/대상 수입니다. */
        void drawLastInvokeResult();
        /** @brief 메서드 줄 앞의 별(액션 즐겨찾기 토글)을 그리고 같은 줄을 잇습니다. 액션 즐겨찾기를 쓰지 않는 그리드는 그리지 않습니다. */
        void drawMethodFavoriteToggle( const TypeInfo* pTypeInfo, const FunctionInfo& method );
        /** @brief 이 메서드를 목록에 그리면 true 입니다 — 생성자가 아니고 `CallInEditor` 이거나 진단 보기가 켜져 있을 때입니다. */
        [[nodiscard]] bool isMethodListed( const FunctionInfo& method ) const;
        /** @brief 메서드의 인자 입력란을 인자 슬롯마다 그립니다. */
        void drawMethodArgumentInputs( const FunctionInfo& method, vector<PropertyGridMethodArgumentSlot>& inoutListSlot );
        /** @brief 타입의 이벤트(멀티캐스트 델리게이트 PROPERTY) 목록을 기반 클래스부터 그립니다. 인자 없는 이벤트는 즉시 호출할 수 있습니다. */
        void drawTypeEvents( const TypeInfo* pTypeInfo );

    private:
        /** @brief 행을 다 그린 뒤 부르는 편집 하나입니다(한 프레임에 누름은 하나다). 구조를 바꾸는 편집이라 뒤의 자식 행이 옛 자리를 그리지 않게 미룬다. */
        ENUM()
        enum class PendingRowEdit : uint8
        {
            None,
            PasteText,
            ResetToDefault,
            AddElement,
            ClearElements,
            RemoveMapEntry,
            AddMapEntry,
            ReplaceKeyedElement,
            RemoveKeyedElement,
            AddKeyedElement,
        };

        /** @brief 지울 수 있는 원소 행(@p row)의 지우기 단추를 그리고 누르면 지우기 @p edit 를 미룹니다(부모 행 · 원소 번호로). 같은 줄을 잇는다. */
        void drawRemoveElementButton( const PropertyValueRow& row, PendingRowEdit edit );

    private:
        /** @brief 메서드 하나의 인자 슬롯과 그 키 원문(타입 · 메서드 이름)입니다. 해시가 부딪혀 원문이 다르면 슬롯을 비우고 새 메서드 것으로 쓴다. */
        struct MethodArgumentSlots
        {
            string                                 _key;
            vector<PropertyGridMethodArgumentSlot> _listSlot;
        };

        fixed_string<constant::buffer::kMax64>              _propertyFilter;           ///< 프로퍼티 검색 필터
        unordered_map<uint64, MethodArgumentSlots>          _mapMethodArgumentSlot;    ///< FUNCTION() 인자 슬롯. 키는 타입 · 메서드 이름 원문의 해시(행마다 프레임마다 힙 글을 짓지 않는다)
        unordered_map<uint64, LocalizedFormatCache<string>> _mapRunLabel;              ///< 인자 없는 메서드 단추의 "실행" 글. 키는 단추 이름의 해시이고 칸 안의 키 글이 이름이라 해시가 부딪혀도 글은 틀리지 않는다
        EditorTextFieldDraft                                _containerAddDraft;        ///< 치는 중인 컨테이너 "추가" 입력란의 글(한 번에 하나만 친다 — 칸마다 버퍼를 두지 않는다. Enter 나 칸을 떠날 때 더한다)
        vector<PropertyGridComponentChoice>                 _listMethodArgumentChoice; ///< 메서드 인자 핸들 선택기의 선택지 — 콤보가 열리는 프레임에만 채운다
        vector<PropertyEnumChoice>                          _listEnumChoice;           ///< 열거형 콤보의 선택지 — 콤보가 열리는 프레임에만 채운다
        DeclaredNameCombo<TagID>                            _methodArgumentTagCombo;   ///< 메서드 인자 태그 선택기(속성 칸과 같은 콤보)
        PropertyGridViewModel                               _model;                    ///< 편집 모델 — 대상 · 값 행 · 배치 캐시 · 즐겨찾기 · 명령
        PropertyGridViewState                               _viewState;                ///< 그리는 대상의 값 행(저장 공간을 다시 쓴다)
        LocalizedFormatCache<uint64>                        _invokeResultText;         ///< 마지막 호출 결과 글(키는 `PropertyGridInvokeResult::_version`)
        LocalizedFormatCache<string>                        _inheritsText;             ///< 목록 원소 편집 칸의 "부모에서 물려받음" 글(키는 부모 에셋 id)
        vector<hashed_string>                               _listItemHidden;           ///< `drawItemEditor` 가 프레임마다 채우는 감출 칸(저장 공간을 다시 쓴다)
        vector<ScopedOpenRow>                               _listOpenScope;            ///< 지금 열린 행 범위(바깥에서 안쪽 순서)
        vector<ScopedEditorTreeNode>                        _listOpenNode;             ///< 펴진 노드의 트리 범위(`_listOpenScope` 의 `_bTreeOpen` 행마다 하나, 프레임 사이에 저장 공간을 다시 쓴다)
        vector<ScopedEditorID>                              _listRowIDScope;           ///< 열린 행마다 넣은 ImGui id(`_listOpenScope` 와 같은 순서)
        vector<ScopedEditorChrome>                          _listRowDisabledScope;     ///< 열린 행마다 연 막힘 구간(`_listOpenScope` 와 같은 순서)
        string                                              _pendingEditText;          ///< 미룬 편집의 글(붙여넣기 · 키 · 원소)
        PendingRowEdit                                      _pendingEdit;              ///< 미룬 편집
        uint32                                              _pendingEditRowID;         ///< 미룬 편집의 행(컨테이너 편집은 컨테이너 행)
        uint32                                              _pendingEditIndex;         ///< 미룬 편집의 원소 · 항목 자리
        uint32                                              _measureRowID;             ///< 높이를 재는 중인 깊이 0 행. `constant::invalid_index::kUint32` 면 없다
        float32                                             _measureStartY;            ///< 그 행이 시작한 높이(칸 여백 안)
        OpenAllRequest                                      _openAllRequest;           ///< 이번 프레임의 모두 펼치기 · 접기 요청
        uint8                                               _bFavoritesOnly    : 1;    ///< 다음 `drawTargetProperties` 한 번만 즐겨찾기 프로퍼티로 거른다
        uint8                                               _bShowAllMethods   : 1;    ///< 진단 보기: `CallInEditor` 가 없는 메서드도 그린다(보기 옵션). 기본은 꺼져 있다
        uint8                                               _bShowModifiedOnly : 1;    ///< 기본값과 다른 프로퍼티만 그린다(언리얼 Show Only Modified Properties)
        int32                                               _countFrame;               ///< 아래 수를 센 ImGui 프레임 번호. 프레임이 바뀌면 처음 그릴 때 다시 센다
        uint32                                              _methodRowCount;           ///< 그 프레임에 그린 메서드 행 수
        uint32                                              _hiddenMethodCount;        ///< 그 프레임에 숨긴(`CallInEditor` 없는) 메서드 수
        uint32                                              _favoriteMethodRowCount;   ///< 그 프레임에 맨 위에 그린 액션 즐겨찾기 메서드 행 수
        uint32                                              _filledRowCount;           ///< 그 프레임에 값을 채운 행 수
        uint32                                              _skippedRowCount;          ///< 그 프레임에 화면 밖이라 높이만 둔 깊이 0 행 수
    };
} // namespace sw::editor
