/**
 * @file SelectionBoundsVisualizer.h
 * @brief 선택 상자 시각화(뷰포트 시각화 하나, 등록은 cpp)가 바깥에 보이는 상태 — 지난 프레임에 그린 상자 수, 씬 뷰가 알린 호버 오브젝트입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/AABB.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"

namespace sw
{
    class GameObjectManager;
} // namespace sw

namespace sw::editor
{
    class EditorSelectionSubsystem;

    /**
     * @class SelectionBoundsCollector
     * @brief 선택에서 상자를 하나씩 그릴 대상과 나머지를 감싸는 상자를 모읍니다. 선택 · 구조(편집 중이면 트랜스폼도)가 그대로인 프레임의 비용은 선택 수와 무관합니다.
     * @details 선택 · 구조 · 되돌리기 기록이 바뀌거나 편집 중(플레이 아님)에 트랜스폼이 바뀌면 바로 전부 모은다(씬 뷰 카메라가 스스로 쓴 트랜스폼은 뺀다 —
     *          `EditorSelectionSubsystem::getEditTransformGeneration`). 그 밖에는 `kObjectsPerUpdate` 개씩
     *          돌며 다시 봐 한 바퀴가 끝날 때 바꿔 싣는다(메시 도착은 알림이 없다). 하나씩 그리는 상자도 바퀴가 모은 값이라 창은 상자를 다시 세지 않는다(숨김만 그릴 때 본다).
     *          플레이 중에는 트랜스폼이 매 프레임 바뀌므로 하나씩 그리는 상자는 갱신마다 다시 읽고 감싸는 상자만 몇 프레임 늦는다.
     *          급하지 않은 에디터 값은 프레임보다 느리게 갱신해도 된다(유니티 `EditorWindow.OnInspectorUpdate`).
     *          알림 없는 변화의 최악은 도는 바퀴와 다음 바퀴를 합친 `2 × 선택 수 / kObjectsPerUpdate` 프레임이다(8000 개면 약 63 프레임).
     *          결정적 실행도 같은 조각으로 돈다 — 커서가 차례대로 정한 수만 봐 워커 · 벽시계가 끼지 않는다(`FrameCountLimit` 을 쓰지 않는 까닭).
     */
    class SW_EDITOR_API SelectionBoundsCollector
    {
    public:
        /** @brief 한 번 갱신이 다시 보는 수입니다. 하나씩 그리는 상한(`kMaxDrawnSelectionCount`)보다 작으면 그 안의 선택도 여러 프레임에 걸쳐 반영된다. */
        static constexpr uint32 kObjectsPerUpdate = 256;

        void update( const EditorSelectionSubsystem& selection, bool bScenePlaying = false );
        /** @brief 상자를 하나씩 그릴 대상(`EditorVisualizerDrawList::kMaxDrawnSelectionCount` 까지)입니다. */
        const vector<GameObjectHandle>& getDrawnHandles() const { return _listDrawn; }
        /** @brief `getDrawnHandles` 와 같은 차례의 월드 상자입니다. */
        const vector<AABB>& getDrawnBoxes() const { return _listDrawnBox; }
        /** @brief 상한을 넘은 선택을 감싸는 상자입니다. 없으면 nullptr 입니다. */
        const AABB* findRestBox() const { return _bHasRest ? &_restBox : nullptr; }

    private:
        /** @brief 돌던 바퀴를 버리고 처음부터 돕니다. */
        void restart();
        /** @brief 하나씩 그리는 상자를 지금 오브젝트에서 다시 읽습니다. */
        void refreshDrawnBoxes( GameObjectManager* pManager );

    private:
        vector<GameObjectHandle> _listDrawn{};
        vector<GameObjectHandle> _listPending{}; ///< 이번 바퀴가 모으는 `_listDrawn`
        vector<AABB>             _listDrawnBox{};
        vector<AABB>             _listPendingBox{}; ///< 이번 바퀴가 모으는 `_listDrawnBox`
        AABB                     _restBox{};
        AABB                     _pendingRestBox{};
        uint64                   _membershipDigest{ 0 };    ///< 선택 차례 · 구조 세대
        uint64                   _transformGeneration{ 0 }; ///< 지난번 처음부터 돌 때의 트랜스폼 세대
        size_t                   _cursor{ 0 };
        bool                     _bHasRest{ false };        // NOLINT(sw-bool-flag): 둘뿐이라 묶지 않는다
        bool                     _bPendingHasRest{ false }; // NOLINT(sw-bool-flag): 위와 같다
    };

    /** @brief 선택 상자 시각화의 그리기 기록입니다(`EditorViewportToolSubsystem` 이 소유한다). */
    class SelectionBoundsDrawState
    {
    public:
        /** @brief 씬 뷰가 이번 프레임의 호버 오브젝트를 알립니다(0 이면 없음). 선택한 오브젝트이면 그리지 않습니다. */
        void   setHoveredObjectID( uint64 objectID ) { _hoveredObjectID = objectID; }
        uint64 getHoveredObjectID() const { return _hoveredObjectID; }
        /** @brief 이번 프레임에 그린 선택 상자 수를 적습니다(감시 값 `Editor.SelectionOutlineBoxes`). */
        void   recordDrawnBoxCount( uint32 count ) { _drawnBoxCount = count; }
        uint32 getDrawnBoxCount() const { return _drawnBoxCount; }
        /** @brief 프레임에 걸쳐 선택의 상자를 모으는 수집기입니다. */
        SelectionBoundsCollector& editSweep() { return _sweep; }

    private:
        SelectionBoundsCollector _sweep{};
        uint64                   _hoveredObjectID{ 0 };
        uint32                   _drawnBoxCount{ 0 };
    };
} // namespace sw::editor
