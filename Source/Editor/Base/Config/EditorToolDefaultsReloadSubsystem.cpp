#include "pch.h"

#include "Editor/Base/Config/EditorToolDefaultsReloadSubsystem.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"

#include "Dev/Tools/AssetReload/ConfigHotReloadSubsystem.h"

#include "Editor/Base/Config/EditorToolDefaults.h"
#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

namespace sw::editor
{
    namespace
    {
        /** @brief @p fullPath 가 도구 기본값 파일이면 다시 읽습니다. 아니면 `NotTracked`, 깨졌으면(이전 값을 지켰다) `Failed` 입니다. */
        ReloadResult reloadIfToolDefaults( string_view fullPath )
        {
            const AbsolutePath toolDefaultsPath = EditorToolDefaults::getHostPath();
            if ( PathUtil::isSameDiskPath( toolDefaultsPath.str(), fullPath ) == false )
                return ReloadResult::NotTracked;
            // 편집기가 저장하며 잠시 지웠다 다시 쓰는 사건은 다시 읽을 것이 없다 — 이어지는 생성 사건이 읽는다. 정말 지웠으면 다음 기동이 오류로 멈춘다.
            if ( FileUtil::exists( toolDefaultsPath ) == false )
                return ReloadResult::NotTracked;
            EditorToolDefaults reloaded{};
            if ( reloaded.loadFromHost() == false )
                return ReloadResult::Failed;
            editor::EditorSubsystem::getSubsystem<EditorToolDefaults>() = std::move( reloaded );
            SW_LOG_INFO_ID( "EditorToolDefaultsReloadSubsystem.EditorToolDefaultsReloaded", "Editor tool defaults reloaded from %#", toolDefaultsPath.c_str() );
            return ReloadResult::Reloaded;
        }
    } // namespace

    SubsystemInitResult EditorToolDefaultsReloadSubsystem::initializeSubsystem()
    {
        // 설정 리로드는 개발 빌드의 엔진 서브시스템이다 — 없으면(감시를 끈 호스트) 손 저장만 남는다.
        if ( ConfigHotReloadSubsystem* pConfigReload = editor::EditorSubsystem::findSubsystem<ConfigHotReloadSubsystem>() )
            _handler = pConfigReload->registerFileHandler( SW_DELEGATE_FUNCTION( ConfigFileReloadDelegate, &reloadIfToolDefaults ) );
        return SubsystemInitResult::Succeeded;
    }

    SW_EDITOR_SUBSYSTEM( EditorToolDefaultsReloadSubsystem );
} // namespace sw::editor
