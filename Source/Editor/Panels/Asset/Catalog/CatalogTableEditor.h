/**
 * @file CatalogTableEditor.h
 * @brief `CatalogDocument` 를 원소 이름별 테이블로 그리고 셀 · 행을 고치는 ImGui 위젯입니다. 카탈로그 편집기 창과 Data Table 의 게임 데이터 탭이 같이 씁니다.
 * @details 셀은 글을 칠 때 문서를 바꾸지 않고, 입력 필드를 떠날 때 한 번 반영합니다(되돌리기 한 단계 = 셀 편집 한 번). 반영 · 행 더하기 · 행 빼기는 테이블을 다 그린 뒤에 합니다 —
 *          그리는 도중 문서의 원소 인덱스가 바뀌면 그리던 테이블이 깨지기 때문입니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/fixed_string.h"

#include "Editor/Panels/Asset/Catalog/Model/CatalogChildSection.h"
#include "Editor/Panels/Asset/Catalog/Model/CatalogCurve.h"
#include "Editor/Panels/Asset/Catalog/Model/CatalogDocument.h"
#include "Editor/Panels/Asset/Catalog/Model/CatalogTableEditModel.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorCurveEditorState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    class EditorWidth; // Shell/Widget/EditorWidgets.h

    /** @brief 표 그리기 한 번이 반영한 편집의 결과입니다. 거절은 바뀐 것이 없음과 다르다 — 부르는 쪽이 `getLastActionText` 의 이유를 보인다. */
    ENUM()
    enum class CatalogTableEditResult : uint8
    {
        None,    ///< 반영할 편집이 없었다
        Changed, ///< 문서가 바뀌었다
        Refused, ///< 편집이 거절되었다(문서는 그대로)
    };

    /** @brief 창이 문서에서 모은 값(곡선 · 자식 표)이 어느 문서 · 세대 · 원소 것인지입니다. 셋이 그대로면 프레임마다 다시 모으지 않는다. */
    struct CatalogCollectKey
    {
        const CatalogDocument* _pDocument{ nullptr }; ///< 주소만 견준다
        uint32                 _generation{ 0 };
        optional<int32>        _owner{};

        [[nodiscard]] bool matches( const CatalogDocument& document, const optional<int32>& owner ) const { return _pDocument == &document && _generation == document.getGeneration() && _owner == owner; }
        void               store( const CatalogDocument& document, const optional<int32>& owner )
        {
            _pDocument  = &document;
            _generation = document.getGeneration();
            _owner      = owner;
        }
    };

    /**
     * @class CatalogTableEditor
     * @brief 테이블 그리기와 보류 중인 편집을 가진 위젯입니다. 문서는 가지지 않습니다.
     */
    class CatalogTableEditor
    {
    public:
        CatalogTableEditor();

        /** @brief 문서의 테이블을 그리고 보류된 편집을 반영합니다. 결과가 `Changed` · `Refused` 면 `getLastActionText` 가 그 설명 · 이유입니다. */
        [[nodiscard]] CatalogTableEditResult draw( CatalogDocument& inoutDocument );
        /** @brief 입력 중인 칸과 보류 편집을 버립니다. 다른 파일을 열 때 부릅니다. */
        void reset();
        /** @brief 마지막으로 반영한 편집의 한 줄 설명입니다. 실패했으면 그 이유입니다(상태 줄이 씁니다). */
        const string& getLastActionText() const { return _lastActionText; }

    private:
        /** @brief 그룹 하나의 제목 · 표 · "Add row" 단추를 그립니다. 자체 시험 표식(`bFirstCell` · `bFirstCurveButton`)은 문서 전체에서 처음 한 번만 남기도록 호출 사이로 이어 받습니다. */
        void drawGroup( const CatalogDocument& document, const CatalogDocument::Group& group, const vector<int32>& listVisibleRow, bool bFirstGroup, bool& bInOutFirstCell, bool& bInOutFirstCurveButton,
                        bool& bInOutFirstVariantButton );
        /** @brief 표의 한 행(칸 · 자식 수 · 곡선 단추 · 제거 단추)을 그립니다. */
        void drawRow( const CatalogDocument& document, const CatalogDocument::Group& group, int32 elementIndex, int32 rowPosition, bool bFirstGroup, bool& bInOutFirstCell, bool& bInOutFirstCurveButton, bool& bInOutFirstVariantButton );
        /** @param width 칸 폭입니다. 표 칸은 남은 폭 전부, 곡선 키 줄은 한 줄에 칸 셋이 서도록 글자 칸 수입니다. */
        void drawCell( const CatalogDocument& document, int32 elementIndex, const string& column, bool bFirstCell, EditorWidth width );
        /** @brief 칸 하나에서 사용자가 고른 편집입니다. */
        ENUM()
        enum class CellEdit : uint8
        {
            None,
            Commit, ///< 입력 칸을 떠날 때 값이 바뀌었다(`outCommitted`)
            Unset,  ///< 휠클릭 되돌리기나 맥락 메뉴의 Unset
        };
        /**
         * @brief 고칠 수 있는 칸 하나와 그 휠클릭 되돌리기(EditorUI R10) · Unset 맥락 메뉴를 그립니다. 행 칸과 자식 칸이 함께 쓴다.
         * @param bAbsent 이 항목이 적지 않은 칸입니다(어둡게 — 비어 있는 값과 다르다).
         * @param bDim 물려받은 값입니다(흐리게 — 이 항목이 적은 값이 아니다).
         * @param bCanRevert 휠클릭으로 상속값에 되돌릴 수 있는 칸입니다. @param bCanUnset 맥락 메뉴에 Unset 을 보입니다.
         */
        [[nodiscard]] CellEdit drawValueField( string_view shown, bool bAbsent, bool bDim, EditorWidth width, bool bMarkFirst, bool bCanRevert, bool bCanUnset, string& outCommitted );
        /** @brief "자식 원소" 창입니다 - 행의 자식 원소를 규칙대로 펼쳐 보이고 고칩니다. 적은 칸만 저장합니다(`CatalogDocument::setChildCell`). */
        void drawChildPopup( const CatalogDocument& document );
        void drawChildSection( const CatalogChildSection& section, bool& bInOutFirstCell, bool& bInOutFirstAdd, bool& bInOutFirstRemove );
        void drawChildSectionActions( const CatalogChildSection& section, bool& bInOutFirstAdd );
        void drawChildNode( const CatalogChildSection& section, const CatalogChildNode& node, int32 nodePosition, bool& bInOutFirstCell, bool& bInOutFirstRemove );
        /** @brief "곡선 편집" 창입니다 - @p _curveOwner 원소 아래의 모든 곡선을 그래프 · 그래디언트 띠 · 키 표로 고칩니다(키 칸은 `drawCell` 과 같은 길이라 되돌리기 한 단계 = 칸 편집 한 번). */
        void drawCurvePopup( const CatalogDocument& document );
        void drawGradientBar( const CatalogGradient& gradient );
        /** @brief 곡선 창 위쪽 그래프입니다 — 미리보기로 고른 곡선(`_graphCurveLabel`)의 키를 끌어 고치고, 놓으면 `SetCurveKeys` 편집 하나를 남깁니다. */
        void drawCurveGraph();
        void drawCurveBlock( const CatalogDocument& document, const CatalogCurve& curve );
        /** @brief 행 아래에 곡선이 있으면 true 입니다. 문서가 바뀔 때까지 한 번만 묻는다(그리기마다 곡선 경로 글을 짓지 않는다). */
        [[nodiscard]] bool                   probeRowHasCurve( const CatalogDocument& document, int32 elementIndex );
        [[nodiscard]] CatalogTableEditResult applyPending( CatalogDocument& inoutDocument );

    private:
        vector<CatalogCurve>                    _listCurve;         ///< 곡선 창이 이번 프레임에 그리는 곡선
        vector<CatalogGradient>                 _listGradient;      ///< 그 가운데 네 채널이 갖춰진 묶음
        CatalogCollectKey                       _curveKey;          ///< `_listCurve` · `_listGradient` 를 모은 곳
        CatalogCollectKey                       _childKey;          ///< `_listChildSection` 을 모은 곳
        vector<CatalogCurve>                    _listProbeCurve;    ///< 행마다 "곡선이 있나" 를 묻는 재사용 버퍼
        unordered_map<int32, bool>              _mapRowHasCurve;    ///< 원소 번호 → 곡선이 있나. 문서가 바뀌면(`_pProbeDocument` · `_probeGeneration`) 비운다
        const CatalogDocument*                  _pProbeDocument;    ///< `_mapRowHasCurve` 가 물은 문서(주소만 견준다)
        uint32                                  _probeGeneration;   ///< `_mapRowHasCurve` 가 물은 문서 세대
        string                                  _cellText;          ///< 칸 입력 버퍼 재사용(칸마다 사본을 짓지 않는다)
        vector<float32>                         _listSample;        ///< 곡선 표본 재사용 버퍼
        vector<float4>                          _listGradientColor; ///< 그래디언트 표본 재사용 버퍼
        CatalogVisibleRows                      _visibleRow;        ///< 표마다 행 거르개에 맞는 행(문서 세대 · 거르개 글이 같으면 다시 거르지 않는다)
        vector<CatalogChildSection>             _listChildSection;  ///< 자식 창이 이번 프레임에 그리는 표들
        optional<int32>                         _curveOwner;        ///< 곡선 창이 보는 원소(비면 닫힘)
        optional<int32>                         _childOwner;        ///< 자식 창이 보는 행(비면 닫힘). 고쳐도 번호가 그대로다 - 행 안쪽만 고치고 원소 번호는 문서 순서다
        string                                  _graphCurveLabel;   ///< 곡선 창의 그래프가 고치는 곡선의 경로(`CatalogCurve::_label`, 비면 그래프를 닫았다). 원소 번호는 키를 더하고 빼면 밀린다
        EditorDeferredPopup                     _openCurvePopup;    ///< 다음 그리기에서 창을 연다
        EditorDeferredPopup                     _openChildPopup;    ///< 다음 그리기에서 자식 창을 연다
        string                                  _editText;
        string                                  _lastActionText;
        uint32                                  _editID;
        CatalogTableEditModel                   _pending;    ///< 표를 다 그린 뒤 반영할 편집 하나
        EditorCurveEditorState                  _graphState; ///< 곡선 창 그래프(키 끌기 · 메뉴) 상태 — 놓을 때 `SetCurveKeys` 편집 하나가 된다
        fixed_string<constant::buffer::kMax128> _rowFilter;
    };
} // namespace sw::editor
