/**
 * @file EditorVisualizerDrawListTestAccess.h
 * @brief 테스트가 `EditorVisualizerDrawList` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/Visualizer/EditorVisualizerDrawList.h"

#if defined( SW_SHIPPING )
    #error "EditorVisualizerDrawListTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct EditorVisualizerDrawListTestAccess @brief `EditorVisualizerDrawList` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorVisualizerDrawListTestAccess
    {
        static void clear( EditorVisualizerDrawList& self ) { self.clear(); }
        static void gatherOne( EditorVisualizerDrawList& self, uint32 slot, EditorVisualizerDrawList::RetainedShapes::GatherFunction pGather, const EditorViewportVisualizerArgs& args ) { self.gatherOne( slot, pGather, args ); }
    };
} // namespace sw::editor
