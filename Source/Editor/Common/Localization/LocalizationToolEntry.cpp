/**
 * @file LocalizationToolEntry.cpp
 * @brief 에디터 모듈의 헤드리스 로컬라이제이션 진입점(`EditorAPI::runLocalizationTask`)입니다. `App --gather-text` · `--check-text` ·
 *        `--import-po=<파일>` · `--export-po` 가 부릅니다.
 */
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"

#include "Editor/Common/EditorHeadlessEntry.h"
#include "Editor/Common/Localization/LocalizationTools.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Host/ModuleAPI/ABI/EditorAPI.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 작업 하나를 돌립니다. 성공하면 true 입니다(모르는 작업은 false). */
        bool runTask( EditorLocalizationTask task, const AbsolutePath& poPath, string_view projectArgument )
        {
            switch ( task )
            {
                case EditorLocalizationTask::GatherText:
                    return LocalizationTools::runGatherCommand( WriteMode::Apply, projectArgument );
                case EditorLocalizationTask::CheckText:
                    return LocalizationTools::runGatherCommand( WriteMode::CheckOnly, projectArgument );
                case EditorLocalizationTask::ImportPo:
                    return LocalizationTools::runImportCommand( poPath, projectArgument );
                case EditorLocalizationTask::ExportPo:
                    return LocalizationTools::runExportCommand( projectArgument );
            }
            SW_LOG_ERROR_ID( "LocalizationToolEntry.UnknownLocalizationTask", "Unknown localization task %#", static_cast<uint32>( task ) );
            return false;
        }
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    int32 EditorHeadlessEntry::runLocalizationTask( uint32 task, const utf8* pPoPath, const utf8* pProjectArgument, const ISubsystemLocator* pService )
    {
        // 인스턴스가 없는 헤드리스 호출이라 서비스 범위를 이 호출 동안만 묶는다(`importAssets` 와 같은 길).
        if ( pService != nullptr )
            linkEditorSubsystems( *pService );
        const bool bSucceeded = runTask( static_cast<EditorLocalizationTask>( task ), pPoPath != nullptr ? FileUtil::toDiskPath( pPoPath ) : AbsolutePath{}, pProjectArgument != nullptr ? pProjectArgument : "" );
        if ( pService != nullptr )
            unlinkEditorSubsystems();
        return bSucceeded ? 0 : 1;
    }
} // namespace sw::editor
