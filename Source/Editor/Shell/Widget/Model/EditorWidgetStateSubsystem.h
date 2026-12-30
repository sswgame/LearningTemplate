/**
 * @file EditorWidgetStateSubsystem.h
 * @brief 공용 위젯이 프레임 사이에 남기는 값(그래프 복사 버퍼 · 그린 기록 · 0건 안내 · 컴포넌트 메뉴와 아이콘 캐시)의 주인입니다.
 * @details 위젯 함수는 어느 창에서나 불려 값을 창에 둘 수 없다. 언리얼이 복사 버퍼 · 스타일 캐시를 `FSlateApplication` 에 두는 것과 같은 자리이고, 여기서는 에디터 범위마다 하나다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Base/EditorSubsystem.h"
#include "Editor/Base/Localization/EditorDataLocalization.h"
#include "Editor/Shell/Widget/Model/EditorComponentTypeItem.h"

namespace sw
{
    struct TypeInfo;
} // namespace sw

namespace sw::editor
{
    /**
     * @class EditorWidgetStateSubsystem
     * @brief 에디터 범위 서브시스템입니다(`EditorSubsystem::getInEditorScope<EditorWidgetStateSubsystem>()`). UI 스레드에서만 쓴다.
     */
    class EditorWidgetStateSubsystem final : public EditorSubsystem
    {
    public:
        /** @brief 그래프 복사 버퍼 — 마지막으로 복사한 노드 조각과 그 애셋 종류입니다(유니티처럼 편집기 프로세스 안에 둔다). */
        struct GraphClipboard
        {
            string _type{};
            string _text{};
        };

        /** @brief 가장 최근에 그린 그래프 캔버스가 남긴 감시 값(`Editor.Graph*`, `EditorWidgetWatches.cpp`)입니다. */
        class GraphDrawnRecord
        {
        public:
            void recordNodeCount( uint32 count ) { _nodeCount = count; }
            /** @brief 핀을 끌어 만든 노드에 링크를 하나 이었다고 적습니다(누적). */
            void   recordAutoLink() { ++_autoLinkCount; }
            void   recordAlignedNodeCount( uint32 count ) { _alignedNodeCount = count; }
            void   recordCommentCount( uint32 count ) { _commentCount = count; }
            void   recordMinimapShown( bool bShown ) { _bMinimapShown = bShown; }
            uint32 getNodeCount() const { return _nodeCount; }
            uint32 getAutoLinkCount() const { return _autoLinkCount; }
            uint32 getAlignedNodeCount() const { return _alignedNodeCount; }
            uint32 getCommentCount() const { return _commentCount; }
            bool   isMinimapShown() const { return _bMinimapShown; }

        private:
            uint32 _nodeCount{ 0 };
            uint32 _autoLinkCount{ 0 };    ///< 누적
            uint32 _alignedNodeCount{ 0 }; ///< 마지막 정렬이 옮긴 노드 수
            uint32 _commentCount{ 0 };     ///< 주석 상자 수
            bool   _bMinimapShown{ false };
        };

        /** @brief 0건 안내 · 빈 상태 안내를 그린 기록입니다. 감시 값이 읽는다. */
        class SearchHintRecord
        {
        public:
            /** @brief 검색어가 있는 0건 안내를 ImGui 프레임 @p frame 에 그렸다고 적습니다. */
            void   recordFilteredHint( uint32 frame ) { _filteredHintFrame = frame; }
            uint32 getFilteredHintFrame() const { return _filteredHintFrame; }
            /** @brief 창 @p windowID 에 큰 그림을 곁들인 빈 상태 안내(`EditorWidgets::drawEmptyState`)를 그렸다고 적습니다. */
            void   recordEmptyStateIcon( uint32 windowID, uint32 frame ) { _mapEmptyStateIconFrame[windowID] = frame; }
            uint32 findEmptyStateIconFrame( uint32 windowID ) const
            {
                const auto itFrame = _mapEmptyStateIconFrame.find( windowID );
                return itFrame != _mapEmptyStateIconFrame.end() ? itFrame->second : 0;
            }
            /** @brief 에셋 경로 칸의 아는 종류 아이콘(`EditorWidgets::drawAssetTypeIcon`)을 그렸다고 적습니다. */
            void   recordAssetTypeIcon( uint32 frame ) { _assetTypeIconFrame = frame; }
            uint32 getAssetTypeIconFrame() const { return _assetTypeIconFrame; }
            /** @brief 0건 안내 글의 캐시(검색어가 키)입니다. */
            LocalizedFormatCache<string>& editText() { return _text; }

        private:
            unordered_map<uint32, uint32> _mapEmptyStateIconFrame{}; ///< ImGui 창 id → 마지막으로 그린 ImGui 프레임. 빈 패널이 여럿이면 저마다 줄이 있다
            LocalizedFormatCache<string>  _text{};
            uint32                        _filteredHintFrame{ 0 };  ///< 0 = 그린 적 없음
            uint32                        _assetTypeIconFrame{ 0 }; ///< 0 = 그린 적 없음
        };

        /** @brief 타입 → 아이콘 줄 캐시입니다. 뷰포트 빌보드가 프레임마다 모든 컴포넌트를 묻는다(오브젝트 8000 개면 메타 조회가 수백만 번). 타입 테이블 세대가 바뀌면 비운다. */
        struct ComponentIconCache
        {
            /** @brief 컴포넌트 타입 하나의 아이콘 이름 · 색 키입니다. 글리프 · 색 값은 담지 않는다 — 글꼴을 다시 세우면 표를 다시 읽고, 테마를 바꾸면 색이 바뀐다. */
            struct Name
            {
                hashed_string _iconName{};
                hashed_string _colorKey{};
                bool          _bBillboard{ false };
            };

            unordered_map<const TypeInfo*, Name> _mapRow{};
            Name                                 _objectRow{}; ///< 빌보드 컴포넌트가 없는 오브젝트 줄 — 계층 패널이 줄마다 묻는다(색 키를 줄마다 이어 붙이지 않게)
            uint32                               _generation{ constant::InvalidIndex::kUint32 };
            bool                                 _bObjectRow{ false };
        };

        SW_SUBSYSTEM_NAME( "EditorWidgetStateSubsystem", MemoryTag::Editor );

        void resetToFreshEditor() override;

        GraphClipboard&     getGraphClipboard() { return _graphClipboard; }
        GraphDrawnRecord&   getGraphDrawnRecord() { return _graphDrawnRecord; }
        SearchHintRecord&   getSearchHintRecord() { return _searchHintRecord; }
        ComponentIconCache& getComponentIconCache() { return _componentIconCache; }
        /** @brief 지금 타입 표 세대의 "Add Component" 메뉴입니다. 반환한 참조는 세대가 바뀐 뒤의 다음 호출까지만 유효하다. */
        const EditorComponentTypeMenu& refreshComponentTypeMenu();

    private:
        GraphClipboard          _graphClipboard{};
        GraphDrawnRecord        _graphDrawnRecord{};
        SearchHintRecord        _searchHintRecord{};
        ComponentIconCache      _componentIconCache{};
        EditorComponentTypeMenu _componentTypeMenu{};
    };
} // namespace sw::editor
