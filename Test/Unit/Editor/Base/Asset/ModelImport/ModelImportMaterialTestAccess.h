/**
 * @file ModelImportMaterialTestAccess.h
 * @brief 테스트가 `ModelImportMaterial` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Editor/Base/Asset/ModelImport/ModelImportMaterial.h"

#if defined( SW_SHIPPING )
    #error "ModelImportMaterialTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct ModelImportMaterialTestAccess @brief `ModelImportMaterial` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ModelImportMaterialTestAccess
    {
        static bool   tryMakeMaterialDeltaText( string_view fullText, string_view templateText, string_view templatePath, string_view fileStem, string& outText ) { return ModelImportMaterial::tryMakeMaterialDeltaText( fullText, templateText, templatePath, fileStem, outText ); }
        static string makeRemapMaterialText( string_view fileStem, string_view materialReference ) { return ModelImportMaterial::makeRemapMaterialText( fileStem, materialReference ); }
    };
} // namespace sw::editor
