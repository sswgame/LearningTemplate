/**
 * @file EditorFolderListingJob.h
 * @brief 콘텐츠 브라우저 폴더 항목을 워커에서 모으는 잡입니다(`EditorFolderListing::collectFolderListing`).
 * @details 공통 규약(락 · 세대 · 완료 플래그)은 `EditorBackgroundJob` 에 있고 이 잡은 입력 형식과 작업 본문만 가진다.
 *          헤더는 결과 값 헤더와 잡 뼈대만 include 한다 — 패널 Model 이 잡을 값으로 들어도 커맨드 동작이 View 로 새지 않는다
 *          (`Config/Rules/Layers/EditorLayers.toml` 의 `[panelViewAllowed]`). 작업 본문이 부르는 커맨드는 .cpp 가 include 한다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/Types.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Common/Commands/Asset/EditorFolderListingEntry.h"
#include "Editor/Common/Job/EditorBackgroundJob.h"

namespace sw::editor
{
    /** @brief 폴더 하나의 직속 항목을 모으는 잡의 입력입니다. */
    struct EditorFolderListingInput
    {
        AbsolutePath _folder;
        bool         _bRecursive{ SW_FALSE }; ///< 하위 폴더의 파일까지 모은다(검색 중)
    };
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @class EditorFolderListingJob
     * @brief Content Browser 폴더 직속 항목을 워커에서 모읍니다.
     */
    class EditorFolderListingJob final : public EditorBackgroundJob<EditorFolderListingInput, vector<EditorFolderListingEntry>>
    {
    public:
        /** @brief 워커에 폴더 목록 스캔을 요청합니다. @p bRecursive 이면 하위 폴더의 파일까지 모읍니다. */
        void request( const AbsolutePath& folderAbs, bool bRecursive = false );

    private:
        static void runJob( const TaskArgs& args );
    };
} // namespace sw::editor
