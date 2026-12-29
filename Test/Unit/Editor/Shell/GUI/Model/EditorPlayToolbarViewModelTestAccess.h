/**
 * @file EditorPlayToolbarViewModelTestAccess.h
 * @brief 테스트가 `EditorPlayToolbarViewModel` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Editor/Shell/GUI/Model/EditorPlayToolbarViewModel.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#if defined( SW_SHIPPING )
    #error "EditorPlayToolbarViewModelTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct EditorPlayToolbarViewModelTestAccess @brief `EditorPlayToolbarViewModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorPlayToolbarViewModelTestAccess
    {
        static constexpr const utf8* kUIStateField = "_uiState";

        static const EditorPlayToolbarUIState& getUIState( const EditorPlayToolbarViewModel& self ) { return test::ReflectedFieldRead::readReference<EditorPlayToolbarUIState>( self, kUIStateField ); }
    };
} // namespace sw::editor
