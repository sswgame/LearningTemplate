/**
 * @file ModelImportMaterialTestAccess.h
 * @brief 테스트가 `ModelImportMaterial` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Editor/Base/Asset/ModelImport/ModelImportMaterial.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "ModelImportMaterialTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct ModelImportMaterialTestAccess @brief `ModelImportMaterial` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ModelImportMaterialTestAccess
    {
        static constexpr const utf8* kTryMakeMaterialDeltaText = "tryMakeMaterialDeltaText";
        static constexpr const utf8* kMakeRemapMaterialText = "makeRemapMaterialText";

        static bool   tryMakeMaterialDeltaText( string_view fullText, string_view templateText, string_view templatePath, string_view fileStem, string& outText ) { return test::ReflectedMethod<bool( string_view, string_view, string_view, string_view, string& )>::callStatic<ModelImportMaterial>( kTryMakeMaterialDeltaText, fullText, templateText, templatePath, fileStem, outText ); }
        static string makeRemapMaterialText( string_view fileStem, string_view materialReference ) { return test::ReflectedMethod<string( string_view, string_view )>::callStatic<ModelImportMaterial>( kMakeRemapMaterialText, fileStem, materialReference ); }
    };
} // namespace sw::editor
