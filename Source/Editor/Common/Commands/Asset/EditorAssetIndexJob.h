/**
 * @file EditorAssetIndexJob.h
 * @brief 콘텐츠 트리 명령(분류 · 폴더 목록)을 워커에서 돌리는 잡입니다 — 분류 색인 · 종류별 개수 · 폴더 목록 입력.
 * @details 공통 규약(락 · 세대 · 완료 플래그)은 `EditorBackgroundJob` 에 있다. 일이 본문 한 번인 잡(폴더 목록 · 게임 데이터 목록 · 로컬라이제이션 표)은
 *          드는 쪽이 `EditorBackgroundJob<입력, 결과>` 를 멤버로 들고 `start` 한다. 색인 · 개수 잡만 클래스인 까닭은 그 클래스 주석에 있다.
 *          헤더는 결과 값 헤더와 잡 뼈대만 include 한다 — 패널 View 가 잡을 값으로 들어도 커맨드 동작이 View 로 새지 않는다
 *          (`Config/Rules/Layers/EditorLayers.toml` 의 `[panelViewAllowed]`). 작업 본문이 부르는 커맨드는 .cpp 가 include 한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Common/Commands/Asset/EditorAssetIndexEntry.h"
#include "Editor/Common/Commands/Asset/EditorFolderListingEntry.h"
#include "Editor/Common/Commands/Asset/LocalizationSheet.h"
#include "Editor/Common/Job/EditorBackgroundJob.h"

namespace sw
{
    class AssetPaths;
    enum class ScanDepth : uint8; // Core/File/FileUtil.h — 값으로만 넘겨 헤더를 끌어오지 않는다
} // namespace sw

namespace sw::editor
{
    /**
     * @class EditorAssetIndexJob
     * @brief 콘텐츠 트리 분류 인덱스를 워커에서 만듭니다.
     * @details 파생 클래스로 두는 까닭: 요청이 게임 스레드에서 에디터 범위를 읽고(경로 상태 · 찬 색인) 색인이 찼으면 그 자리에서 결과를 싣는다(`publish`).
     *          드는 쪽이 View(`CatalogPanel` · `QuickLauncherPopup`)라 범위 · 분류 헤더를 볼 수 없어 그 일을 요청 함수 하나가 맡는다.
     */
    class EditorAssetIndexJob final : public EditorBackgroundJob<const AssetPaths*, vector<EditorAssetIndexEntry>>
    {
    public:
        /** @brief 워커에 에셋 스캔을 요청합니다. */
        void request();

    private:
        static optional<vector<EditorAssetIndexEntry>> collect( const AssetPaths* const& pAssetPaths, const StopToken& stopToken );
    };
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @class EditorAssetKindCountJob
     * @brief 프로파일러 에셋 종류별 개수를 워커에서 셉니다.
     * @details 파생 클래스로 두는 까닭은 `EditorAssetIndexJob` 과 같다(찬 색인이면 게임 스레드에서 바로 싣는다 — 보호된 `publish` 가 필요하다).
     */
    class EditorAssetKindCountJob final : public EditorBackgroundJob<const AssetPaths*, EditorAssetKindCounts>
    {
    public:
        /** @brief 워커에 카탈로그 스캔을 요청합니다. */
        void request();

    private:
        static optional<EditorAssetKindCounts> collect( const AssetPaths* const& pAssetPaths, const StopToken& stopToken );
    };
} // namespace sw::editor

namespace sw::editor
{
    /** @brief 폴더 하나의 직속 항목을 모으는 잡의 입력이고, 그 본문(`collect`)의 주인입니다. */
    struct EditorFolderListingInput
    {
        AbsolutePath      _folder;
        const AssetPaths* _pAssetPaths{ nullptr }; ///< 게임 스레드가 찾아 넣는다(워커는 서비스를 찾지 않는다). 엔진 수명이라 잡보다 오래 산다
        ScanDepth         _depth{};                ///< 파일을 모을 깊이(검색 중에는 `ScanDepth::Recursive`, 처음 값은 `TopOnly`)

        /** @brief 워커 본문(`EditorBackgroundJob::start`): @p input 폴더의 항목을 모읍니다. 종료 신호로 멈췄으면 싣지 않는다. */
        static optional<vector<EditorFolderListingEntry>> collect( const EditorFolderListingInput& input, const StopToken& stopToken );
    };
} // namespace sw::editor
