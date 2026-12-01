/**
 * @file TileSetEditModel.h
 * @brief 타일셋 편집 창의 모델 — 런타임 내용(`TileSetContent`) 한 벌, 고른 브러시 · 규칙, 브러시 · 규칙 · 이웃 패턴 · 모습(셀 · 프레임) 편집, 규칙 위반 목록, 상태 줄. ImGui 를 모릅니다.
 * @details 런타임이 읽는 `.tileset.xml` 을 그대로 고친다(새 형식 · 별도 사본 없음). 읽기 · 쓰기 · 검증은 엔진의 짝(`TileSetAsset::loadFromDetachedText` · `TileSetContent::saveToXMLText` ·
 *          `validate`)이라 에디터가 보이는 문제와 로드 오류가 같다. 유니티 Tile Palette · Rule Tile 인스펙터, Godot TileSet 편집기의 아틀라스 셀 고르기와 같은 일을 한다.
 *          패널(`TileSetPanel`)은 그리기와 dirty · 되돌리기 기록만 한다(스프라이트 클립 창과 같은 선). 편집 명령은 바뀌었으면 true 를 돌려준다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Foundation/expected.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Common/Workspace/Asset/EditorDocumentModel.h"
#include "Editor/Common/Workspace/Selection/ListSelection.h"

#include "Engine/Reflection/ReflectionValidation.h"
#include "Engine/TileMap/TileSetAsset.h"

namespace sw::editor
{
    class AssetWriter;

    class DocumentEditRecorder;
    /**
     * @class TileSetEditModel
     * @brief 타일셋 편집 창의 상태와 명령입니다. 파일 머리말 참고.
     * @details 문서 읽기는 기반의 `loadDocument( path )` 다. 파일이 없으면 빈 타일셋(1 × 1 아틀라스)으로 시작하고, 읽지 못하면 열린 타일셋 · 고름 그대로다. 결과는 상태 줄에도 남는다.
     */
    class TileSetEditModel : public EditorDocumentModel<TileSetContent>
    {
    public:
        /** @brief 편집 알림 창구를 겁니다 — 문서 패널이 만들 때 한 번 건다(`EditorDocumentPanel::getDocumentEditRecorder`). 창구는 패널이 쥐어 이 모델보다 먼저 사라지지 않는다. */
        void bindDocumentEditRecorder( const DocumentEditRecorder& recorder ) { _pEditRecorder = &recorder; }
        TileSetEditModel();

        // ------------------------------------------------------------------------------
        // 1) 쓰기 · 되돌리기 글
        // ------------------------------------------------------------------------------
        /** @brief @p path 에 씁니다. 규칙 위반이 있으면 쓰지 않고 상태 줄에 첫 문제를 남기며 false 입니다(런타임이 읽지 못할 파일을 쓰지 않는다). */
        [[nodiscard]] bool saveDocument( AssetWriter& writer, string_view path );
        /** @brief 되돌리기 기록용 글입니다(파일과 같은 글). */
        string captureText() const { return _content.saveToXMLText(); }
        /** @brief 되돌리기 기록 글로 돌립니다. 규칙 위반이 든 글도 받는다(편집 중의 상태) — 읽기 규칙을 건너뛰지 않으려 글을 형식만 읽고 위반은 목록으로 보인다. */
        void applyText( string_view text );

        const TileSetContent& getContent() const { return _content; }
        /** @brief 지금 내용의 규칙 위반입니다(먼저 비운다). */
        void validate( ValidationContext& context ) const;
        /** @brief 규칙 위반을 다시 모아 들고 그 수를 돌려줍니다(패널이 그리기마다 부른다). 패널 뷰는 리플렉션 헤더를 보지 않으므로 아래 묻는 함수로 읽는다. */
        uint32 refreshIssues();
        /** @brief 지난 `refreshIssues` 의 위반 수입니다. */
        uint32 getIssueCount() const { return static_cast<uint32>( _issues.getIssues().size() ); }
        /** @brief 브러시 @p brushIndex 자신이나 그 규칙에 위반이 있으면 true 입니다. */
        [[nodiscard]] bool hasBrushIssue( int32 brushIndex ) const;
        /** @brief 자리(브러시 · 규칙)가 꼭 맞는 위반 글을 @p outListMessage 에 덧붙입니다(둘 다 비면 타일셋 전체). */
        void collectIssueMessages( const optional<int32>& brushIndex, const optional<int32>& ruleIndex, vector<string>& outListMessage ) const;

        // ------------------------------------------------------------------------------
        // 2) 아틀라스
        // ------------------------------------------------------------------------------
        [[nodiscard]] bool setAtlasPath( string_view path );
        /** @brief 아틀라스 격자(열 · 행, 1 이상)를 바꿉니다. 셀 번호는 그대로라 밖으로 나간 셀은 위반으로 보인다(조용히 옮기지 않는다). */
        [[nodiscard]] bool setAtlasGrid( int32 columnCount, int32 rowCount );
        [[nodiscard]] bool setTileSize( float32 tileSize );

        // ------------------------------------------------------------------------------
        // 3) 브러시
        // ------------------------------------------------------------------------------
        int32 getSelectedBrush() const { return _brushSelection.get(); }
        void  selectBrush( int32 brushIndex );
        /** @brief 고른 브러시입니다. 없으면 nullptr 입니다. */
        const TileBrush* findSelectedBrush() const;
        /** @brief 겹치지 않는 이름(`tile`, `tile2` …)의 브러시를 끝에 더하고 고릅니다. @p bRuleTile 이면 규칙 하나(모든 이웃 상관없음)로 시작합니다. 모습은 셀 0 입니다. */
        void               addBrush( bool bRuleTile );
        [[nodiscard]] bool removeSelectedBrush();
        /** @brief 고른 브러시의 이름을 바꿉니다. 비었거나 다른 브러시와 겹치면 상태 줄에 알리고 false 입니다(맵은 브러시를 이름으로 칠한다). */
        [[nodiscard]] bool renameSelectedBrush( string_view name );
        [[nodiscard]] bool setSelectedSolid( bool bSolid );
        /** @brief 이동 비용(1 ~ 255, 255 는 막힘)으로 묶어 씁니다. */
        [[nodiscard]] bool setSelectedNavCost( int32 navCost );
        [[nodiscard]] bool setSelectedOutsideSame( bool bOutsideIsSame );

        // ------------------------------------------------------------------------------
        // 4) 규칙(규칙 타일)
        // ------------------------------------------------------------------------------
        /** @brief 고른 규칙 번호입니다. 비어 있으면 브러시의 기본 모습을 고친다. */
        optional<int32> getSelectedRule() const { return _ruleSelection.isSet() ? optional<int32>{ _ruleSelection.get() } : nullopt; }
        /** @brief 규칙을 고릅니다. 비어 있으면 브러시의 기본 모습입니다. */
        void selectRule( optional<int32> ruleIndex );
        /** @brief 고른 브러시 끝에 규칙(모든 이웃 상관없음, 모습은 기본 모습)을 더하고 고릅니다. 브러시가 없으면 false 입니다. */
        [[nodiscard]] bool addRule();
        /** @brief 고른 규칙을 지웁니다. 규칙이 하나뿐이면 지우지 않고 false 입니다(규칙 없는 규칙 타일은 로드 오류다 — 그냥 타일로 바꾸려면 브러시를 다시 만든다). */
        [[nodiscard]] bool removeSelectedRule();
        /** @brief 고른 규칙을 @p delta 칸 옮깁니다(앞 규칙이 먼저 맞는다). 끝을 넘으면 false 입니다. */
        [[nodiscard]] bool moveSelectedRule( int32 delta );
        /** @brief 고른 규칙의 이웃 @p neighbor(0 ~ 7, `TileSetAsset::kNeighborOffset` 순서) 조건을 상관없음 → 같음 → 다름 → 상관없음으로 돌립니다. */
        [[nodiscard]] bool cycleNeighbor( int32 neighbor );

        // ------------------------------------------------------------------------------
        // 5) 모습(고른 규칙, 없으면 기본 모습)
        // ------------------------------------------------------------------------------
        /** @brief 고친 대상인 모습입니다. 없으면 nullptr 입니다. */
        const TileVisual* findSelectedVisual() const;
        /** @brief 아틀라스 셀 @p cell 을 모습으로 둡니다. @p bAppendFrame 이면 프레임으로 덧붙입니다(애니메이션 — fps 가 0 이면 기본 4 fps 로 둔다). 범위 밖이면 false 입니다. */
        [[nodiscard]] bool pickCell( int32 cell, bool bAppendFrame );
        /** @brief 마지막 프레임을 뺍니다. 하나만 남았으면 false 입니다(모습 없는 브러시는 로드 오류다). */
        [[nodiscard]] bool removeLastFrame();
        [[nodiscard]] bool setFramesPerSecond( float32 framesPerSecond );

    private:
        ToolAssetLoadResult readDocument( string_view path, TileSetContent& outStaged, string& outStatus ) const override;
        void                applyDocument( string_view path, TileSetContent&& staged, ToolAssetLoadResult result ) noexcept override;
        /**
         * @brief 문서를 고쳤음을 알립니다 — 되돌리기 한 단계와 미저장이 된다(위젯이 활성인 동안은 상호작용 구간 하나). 창구를 걸지 않았으면 멈춘다.
         * @details 이 모델의 편집 연산만 부른다(감사 E-16) — 무엇을 고쳤는지와 되돌리기 이름은 모델이 정하고, View 는 연산만 부른다.
         */
        void recordDocumentEdit( string_view label ) const;
        /** @brief 편집 연산의 본문입니다 — 알리지 않는다(공개 연산이 성공하면 알린다). */
        [[nodiscard]] bool applySetAtlasPath( string_view path );
        [[nodiscard]] bool applySetAtlasGrid( int32 columnCount, int32 rowCount );
        [[nodiscard]] bool applySetTileSize( float32 tileSize );
        [[nodiscard]] bool applyRemoveSelectedBrush();
        [[nodiscard]] bool applyRenameSelectedBrush( string_view name );
        [[nodiscard]] bool applySetSelectedSolid( bool bSolid );
        [[nodiscard]] bool applySetSelectedNavCost( int32 navCost );
        [[nodiscard]] bool applySetSelectedOutsideSame( bool bOutsideIsSame );
        [[nodiscard]] bool applyAddRule();
        [[nodiscard]] bool applyRemoveSelectedRule();
        [[nodiscard]] bool applyMoveSelectedRule( int32 delta );
        [[nodiscard]] bool applyCycleNeighbor( int32 neighbor );
        [[nodiscard]] bool applyRemoveLastFrame();
        [[nodiscard]] bool applySetFramesPerSecond( float32 framesPerSecond );
        [[nodiscard]] bool applyPickCell( int32 cell, bool bAppendFrame );
        TileBrush*         editSelectedBrush();
        TileVisual*        editSelectedVisual();
        /** @brief 고른 번호를 지금 목록 안으로 묶습니다. */
        void clampSelection();

    private:
        ValidationContext           _issues; ///< 지난 `refreshIssues` 의 위반(자리는 결과의 프로퍼티 경로)
        TileSetContent              _content;
        ListSelection               _brushSelection;
        ListSelection               _ruleSelection;            ///< 비어 있으면 브러시의 기본 모습을 고친다
        const DocumentEditRecorder* _pEditRecorder{ nullptr }; ///< 편집 알림 창구(`bindDocumentEditRecorder` — 문서 패널이 쥔다)
    };
} // namespace sw::editor
