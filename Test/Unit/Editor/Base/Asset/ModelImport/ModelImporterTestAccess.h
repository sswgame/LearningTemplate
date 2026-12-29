/**
 * @file ModelImporterTestAccess.h
 * @brief 테스트가 `ModelImporter` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Task/TaskSubsystem.h"

#include "Editor/Base/Asset/ModelImport/ModelImportConfig.h"
#include "Editor/Base/Asset/ModelImport/ModelImporter.h"

#if defined( SW_SHIPPING )
    #error "ModelImporterTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct ModelImporterTestAccess @brief `ModelImporter` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ModelImporterTestAccess
    {
        static bool readModelAsset( const AbsolutePath& sourcePath, const ModelImportRule& rule, ModelImportResult& outResult, TaskSubsystem* pTaskManager = nullptr ) { return ModelImporter::readModelAsset( sourcePath, rule, outResult, pTaskManager ); }
        static bool collectSideFiles( const AbsolutePath& importedMeshPath, vector<AbsolutePath>& outListPath ) { return ModelImporter::collectSideFiles( importedMeshPath, outListPath ); }
    };
} // namespace sw::editor
