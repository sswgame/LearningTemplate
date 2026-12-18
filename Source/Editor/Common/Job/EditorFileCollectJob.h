/**
 * @file EditorFileCollectJob.h
 * @brief 폴더의 파일 목록을 워커에서 모으는 잡입니다(코어 파일 함수만 쓴다).
 * @details 공통 규약(락 · 세대 · 완료 플래그)은 `EditorBackgroundJob` 에 있고 이 잡은 입력 형식과 본문(`EditorFileCollectInput::collect`)만 가진다.
 *          드는 쪽은 `start<&EditorFileCollectInput::collect>( "EditorFileCollect", 입력 )` 으로 낸다.
 *          헤더는 잡 뼈대만 include 한다 — 패널 Model 이 잡을 값으로 들어도 커맨드 동작이 View 로 새지 않는다
 *          (`Config/Rules/Layers/EditorLayers.toml` 의 `[panelViewAllowed]`). 본문이 부르는 파일 함수는 .cpp 가 include 한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Common/Job/EditorBackgroundJob.h"

namespace sw
{
    enum class ScanDepth : uint8; // Core/File/FileUtil.h — 값으로만 넘겨 헤더를 끌어오지 않는다
} // namespace sw

namespace sw::editor
{
    /** @brief 폴더들, 확장자, 훑는 깊이로 파일을 모으는 잡의 입력이고, 그 본문의 주인입니다. */
    struct EditorFileCollectInput
    {
        vector<DiskPath> _listFolder; ///< 차례로 훑는다(게임이 싣는 팩마다의 폴더 — `EditorPaths::collectGamePackFolders`)
        string           _extension;
        ScanDepth        _depth{}; ///< 처음 값은 `ScanDepth::TopOnly`

        /** @brief 워커 본문(`EditorBackgroundJob::start`): 폴더를 차례로 훑어 파일을 모읍니다. 종료 신호로 훑기가 멈췄으면 짧은 목록을 싣지 않는다. */
        static optional<vector<DiskPath>> collect( const EditorFileCollectInput& input, const StopToken& stopToken );
    };

    /** @brief 폴더의 파일 목록을 워커에서 모으고 게임 스레드에서 꺼내는 잡입니다. */
    using EditorFileCollectJob = EditorBackgroundJob<EditorFileCollectInput, vector<DiskPath>>;
} // namespace sw::editor
