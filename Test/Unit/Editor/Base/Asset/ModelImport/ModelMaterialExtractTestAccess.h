/**
 * @file ModelMaterialExtractTestAccess.h
 * @brief 테스트가 `ModelMaterialExtract` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Path/AbsolutePath.h"

#include "Editor/Base/Asset/ModelImport/ModelMaterialExtract.h"

#if defined( SW_SHIPPING )
    #error "ModelMaterialExtractTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct ModelMaterialExtractTestAccess @brief `ModelMaterialExtract` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ModelMaterialExtractTestAccess
    {
        static AbsolutePath makeExtractPath( const AbsolutePath& sourcePath, string_view slot ) { return ModelMaterialExtract::makeExtractPath( sourcePath, slot ); }
    };
} // namespace sw::editor
