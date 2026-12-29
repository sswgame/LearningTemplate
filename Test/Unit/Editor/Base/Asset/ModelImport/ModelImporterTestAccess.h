/**
 * @file ModelImporterTestAccess.h
 * @brief 테스트가 `ModelImporter` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Task/TaskSubsystem.h"

#include "Editor/Base/Asset/ModelImport/ModelImportConfig.h"
#include "Editor/Base/Asset/ModelImport/ModelImporter.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "ModelImporterTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct ModelImporterTestAccess @brief `ModelImporter` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ModelImporterTestAccess
    {
        static constexpr const utf8* kReadModelAsset = "readModelAsset";
        static constexpr const utf8* kCollectSideFiles = "collectSideFiles";

        static bool readModelAsset( const AbsolutePath& sourcePath, const ModelImportRule& rule, ModelImportResult& outResult, TaskSubsystem* pTaskManager = nullptr ) { return test::ReflectedMethod<bool( const AbsolutePath&, const ModelImportRule&, ModelImportResult&, TaskSubsystem* )>::callStatic<ModelImporter>( kReadModelAsset, sourcePath, rule, outResult, pTaskManager ); }
        static bool collectSideFiles( const AbsolutePath& importedMeshPath, vector<AbsolutePath>& outListPath ) { return test::ReflectedMethod<bool( const AbsolutePath&, vector<AbsolutePath>& )>::callStatic<ModelImporter>( kCollectSideFiles, importedMeshPath, outListPath ); }
    };
} // namespace sw::editor
