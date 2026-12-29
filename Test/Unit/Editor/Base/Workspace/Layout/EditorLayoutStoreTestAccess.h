/**
 * @file EditorLayoutStoreTestAccess.h
 * @brief 테스트가 `EditorLayoutStore` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Path/AbsolutePath.h"

#include "Editor/Base/Workspace/Layout/EditorLayoutStore.h"

#if defined( SW_SHIPPING )
    #error "EditorLayoutStoreTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct EditorLayoutStoreTestAccess @brief `EditorLayoutStore` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorLayoutStoreTestAccess
    {
        static AbsolutePath makeImguiINIPath( const AbsolutePath& folder, string_view name ) { return EditorLayoutStore::makeImguiINIPath( folder, name ); }
    };
} // namespace sw::editor
