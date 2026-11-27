/**
 * @file EditorAssetIndexJob.h
 * @brief 콘텐츠 트리 명령(분류 · 폴더 목록 · 데이터 표)을 워커에서 돌리는 잡입니다 — 분류 색인 · 종류별 개수 · 폴더 목록 · 게임 데이터 목록 · 로컬라이제이션 표.
 * @details 공통 규약(락 · 세대 · 완료 플래그)은 `EditorBackgroundJob` 에 있고 잡은 입력 형식과 작업 본문만 가진다. 코어 파일 함수만 쓰는 잡은 `Common/Job/EditorFileCollectJob.h` 다.
 *          헤더는 결과 값 헤더와 잡 뼈대만 include 한다 — 패널 Model 이 잡을 값으로 들어도 커맨드 동작이 View 로 새지 않는다
 *          (`Config/Rules/Layers/EditorLayers.toml` 의 `[panelViewAllowed]`). 작업 본문이 부르는 커맨드는 .cpp 가 include 한다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Common/Commands/Asset/EditorAssetIndexEntry.h"
#include "Editor/Common/Commands/Asset/EditorFolderListingEntry.h"
#include "Editor/Common/Commands/Asset/LocalizationSheet.h"
#include "Editor/Common/Job/EditorBackgroundJob.h"

namespace sw::editor
{
    /**
     * @class EditorAssetIndexJob
     * @brief 콘텐츠 트리 분류 인덱스를 워커에서 만듭니다.
     */
    class EditorAssetIndexJob final : public EditorBackgroundJob<EditorBackgroundNoInput, vector<EditorAssetIndexEntry>>
    {
    public:
        /** @brief 워커에 에셋 스캔을 요청합니다. */
        void request();

    private:
        static void runJob( const TaskArgs& args );
    };
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @class EditorAssetKindCountJob
     * @brief 프로파일러 에셋 종류별 개수를 워커에서 셉니다.
     */
    class EditorAssetKindCountJob final : public EditorBackgroundJob<EditorBackgroundNoInput, EditorAssetKindCounts>
    {
    public:
        /** @brief 워커에 카탈로그 스캔을 요청합니다. */
        void request();

    private:
        static void runJob( const TaskArgs& args );
    };
} // namespace sw::editor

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

namespace sw::editor
{
    /**
     * @class EditorLocalizationLoadJob
     * @brief 로컬라이제이션 프로젝트(원문 테이블, 번역 테이블)를 워커에서 읽고 게임 스레드에서 적용합니다.
     */
    class EditorLocalizationLoadJob final : public EditorBackgroundJob<string, LocalizationSheet>
    {
    public:
        /** @brief 워커에 프로젝트 로드를 요청합니다. */
        void request( string_view projectPath );

    private:
        static void runJob( const TaskArgs& args );
    };
} // namespace sw::editor
