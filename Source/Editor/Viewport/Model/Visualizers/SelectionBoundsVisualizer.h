/**
 * @file SelectionBoundsVisualizer.h
 * @brief 선택 상자 시각화(뷰포트 시각화 하나, 등록은 cpp)가 바깥에 보이는 상태 — 지난 프레임에 그린 상자 수, 씬 뷰가 알린 호버 오브젝트입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/AABB.h"

#include "Foundation/Object/GameObjectHandle.h"

namespace sw::editor
{
    class EditorSelectionSubsystem;

    /**
     * @class SelectionBoundsSweep
     * @brief 선택에서 상자를 하나씩 그릴 대상과 나머지를 감싸는 상자를 모읍니다. 선택 · 구조 · 트랜스폼이 그대로인 프레임의 비용은 선택 수와 무관합니다.
     * @details 바뀌면 바로 전부 모으고, 그대로면 `kObjectsPerUpdate` 개씩 돌며 다시 봐 한 바퀴가 끝날 때 바꿔 싣는다(숨김 · 메시 도착은 알림이 없다).
     */
    class SW_EDITOR_API SelectionBoundsSweep
    {
    public:
        static constexpr uint32 kObjectsPerUpdate = 512;

        void update( const EditorSelectionSubsystem& selection );
        /** @brief 상자를 하나씩 그릴 대상(`EditorVisualizerDrawList::kMaxDrawnSelectionCount` 까지)입니다. */
        const vector<GameObjectHandle>& getDrawnHandles() const { return _listDrawn; }
        /** @brief 상한을 넘은 선택을 감싸는 상자입니다. 없으면 nullptr 입니다. */
        const AABB* findRestBox() const { return _bHasRest ? &_restBox : nullptr; }

    private:
        /** @brief 돌던 바퀴를 버리고 처음부터 돕니다. */
        void restart();

    private:
        vector<GameObjectHandle> _listDrawn{};
        vector<GameObjectHandle> _listPending{}; ///< 이번 바퀴가 모으는 `_listDrawn`
        AABB                     _restBox{};
        AABB                     _pendingRestBox{};
        uint64                   _sceneDigest{ 0 };
        size_t                   _cursor{ 0 };
        bool                     _bHasRest{ false };        // NOLINT(sw-bool-flag): 둘뿐이라 묶지 않는다
        bool                     _bPendingHasRest{ false }; // NOLINT(sw-bool-flag): 위와 같다
    };

    /** @brief 선택 상자 시각화가 지난 프레임에 그린 상자 수입니다. 감시 값 `Editor.SelectionOutlineBoxes` 가 읽습니다. */
    struct SW_EDITOR_API SelectionBoundsVisualizer
    {
        static uint32 getDrawnBoxCount();
        /** @brief 씬 뷰가 이번 프레임의 호버 오브젝트를 알립니다. 0 이면 없습니다. 선택한 오브젝트이면 그리지 않습니다. */
        static void   setHoveredObjectID( uint64 objectID );
        static uint64 getHoveredObjectID();
    };
} // namespace sw::editor
