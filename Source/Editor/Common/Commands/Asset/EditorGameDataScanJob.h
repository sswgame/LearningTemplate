/**
 * @file EditorGameDataScanJob.h
 * @brief 게임 데이터 XML 파일 목록을 워커에서 모으는 잡입니다(`EditorDataTableCommands::collectGameDataFiles`).
 * @details 공통 규약(락 · 세대 · 완료 플래그)은 `EditorBackgroundJob` 에 있고 이 잡은 입력 형식과 작업 본문만 가진다.
 *          헤더는 결과 값 헤더와 잡 뼈대만 include 한다 — 패널 Model 이 잡을 값으로 들어도 커맨드 동작이 View 로 새지 않는다
 *          (`Config/Rules/Layers/EditorLayers.toml` 의 `[panelViewAllowed]`). 작업 본문이 부르는 커맨드는 .cpp 가 include 한다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/Types.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Common/Commands/Asset/LocalizationSheet.h"
#include "Editor/Common/Job/EditorBackgroundJob.h"

namespace sw::editor
{
    /**
     * @class EditorGameDataScanJob
     * @brief 게임 데이터 XML 파일 목록을 워커에서 모읍니다.
     */
    class EditorGameDataScanJob final : public EditorBackgroundJob<DiskPath, vector<GameDataFileEntry>>
    {
    public:
        /** @brief 워커에 XML 목록 스캔을 요청합니다. data 폴더는 호출한(에디터) 스레드에서 찾아 넘긴다 — 에디터 상태는 워커가 읽지 않는다. */
        void request();

    private:
        static void runJob( const TaskArgs& args );
    };
} // namespace sw::editor
