/**
 * @file EditorFileCollectJob.h
 * @brief 폴더의 파일 목록을 워커에서 모으는 잡입니다(코어 파일 함수만 쓴다).
 * @details 공통 규약(락 · 세대 · 완료 플래그)은 `EditorBackgroundJob` 에 있고 이 잡은 입력 형식과 작업 본문만 가진다.
 *          헤더는 결과 값 헤더와 잡 뼈대만 include 한다 — 패널 Model 이 잡을 값으로 들어도 커맨드 동작이 View 로 새지 않는다
 *          (`Config/Rules/Layers/EditorLayers.toml` 의 `[panelViewAllowed]`). 작업 본문이 부르는 커맨드는 .cpp 가 include 한다.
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
    /** @brief 폴더들, 확장자, 훑는 깊이로 파일을 모으는 잡의 입력입니다. */
    struct EditorFileCollectInput
    {
        vector<DiskPath> _listFolder; ///< 차례로 훑는다(게임이 싣는 팩마다의 폴더 — `EditorPaths::collectGamePackFolders`)
        string           _extension;
        ScanDepth        _depth{}; ///< 처음 값은 `ScanDepth::TopOnly`
    };
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @class EditorFileCollectJob
     * @brief 폴더의 파일 목록을 워커에서 모으고 게임 스레드에서 꺼냅니다.
     */
    class EditorFileCollectJob final : public EditorBackgroundJob<EditorFileCollectInput, vector<DiskPath>>
    {
    public:
        /** @brief 워커에 폴더들(@p listFolder 차례) 스캔을 요청합니다. 이미 대기 중이면 세대를 올립니다. */
        void request( const vector<DiskPath>& listFolder, string_view extension, ScanDepth depth );

    private:
        static void runJob( const TaskArgs& args );
    };
} // namespace sw::editor
