#include "pch.h"

#include "Editor/Common/Config/EditorToolDefaults.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"

#include "Engine/System/Config/ConfigSubsystem.h"

#include "sw/config/ConfigConstants.h"

namespace sw::editor
{
    AbsolutePath EditorToolDefaults::getHostPath()
    {
        // 경로의 원본은 `Scripts/common/project_constants.py` 하나다. 경로를 바꾸는 칸을 `EditorAppearanceConfig` 에 두지 말 것 — 그 파일은
        // 테마를 저장할 때마다 기계가 다시 쓴다. 상수는 프로젝트 루트 기준 상대 경로라 푸는 일이 실패할 수 없다.
        const optional<AbsolutePath> path = AbsolutePath::tryResolve( config::kFileRuntimeEditorToolDefaults, ProcessRoots::get()._project );
        SW_ASSERT( path.has_value() );
        return *path;
    }

    bool EditorToolDefaults::loadFromHost()
    {
        const AbsolutePath absPath = getHostPath();
        // 값의 원본은 이 파일 하나다. 없으면 대신 쓸 값이 없다(헤더는 형식만 가진다).
        if ( FileUtil::isRegularFile( absPath ) == false )
        {
            SW_LOG_ERROR_ID( "EditorToolDefaults.EditorToolDefaultsMissing", "Editor tool defaults %# is missing - the editor needs this data file", absPath.str() );
            return false;
        }
        string jsonText;
        if ( FileUtil::readTextFile( absPath, jsonText ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "EditorToolDefaults.EditorToolDefaultsCould", "Editor tool defaults %# could not be read", absPath.str() );
            return false;
        }

        // 따로 읽고 성공할 때만 덮는다. 틀린 파일의 앞부분 값이 섞이면 어느 값이 맞는지 알 수 없다.
        // 빠진 `PROPERTY( Required )` 키는 엄격한 JSON 읽기가 실패로 돌린다(`JSONSerializer::collectMissingRequired`).
        EditorToolDefaults loaded{};
        if ( ConfigSubsystem::readConfigJSON( loaded, jsonText, absPath.c_str() ) == false )
            return false;
        *this = std::move( loaded );
        SW_LOG_INFO_ID( "EditorToolDefaults.Loaded", "Loaded from %#", absPath.str() );
        return true;
    }
} // namespace sw::editor
