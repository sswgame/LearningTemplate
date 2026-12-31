/**
 * @file PropertyGridCatalogKeyJob.h
 * @brief 카탈로그 키 콤보(`CatalogKey<Tag>`)의 항목 id 를 워커에서 읽는 잡입니다. 데이터 XML 을 모두 읽는 일이라 그리는 스레드에서 하지 않는다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Base/Commands/Asset/EditorAssetIndexJob.h"
#include "Editor/Base/Job/EditorBackgroundJob.h"

namespace sw
{
    struct DataCatalogKeyTarget; // Dev/Tools/Cook/DataCatalogKeyTable.h
} // namespace sw

namespace sw::editor
{
    /** @brief 카탈로그 키 항목 읽기의 입력이고, 워커 본문의 주인입니다. */
    struct PropertyGridCatalogKeyInput
    {
        EditorAssetScanInput        _scan{};             ///< 읽을 콘텐츠 에셋(`EditorAssetScanInput::capture`)
        AbsolutePath                _scratchFolder{};    ///< 실행의 작업 도메인 폴더 — 색인에 없어 따로 훑는다
        const DataCatalogKeyTarget* _pTarget{ nullptr }; ///< 참조 표(`DataCatalogKeyTable::makeBuilt`)의 정적 줄

        /** @brief 워커 본문(`EditorBackgroundJob::start`): 그 카탈로그의 항목 id 를 이름순 · 중복 없이 모읍니다. 종료 신호로 멈췄으면 싣지 않는다. */
        static optional<vector<string>> collect( const PropertyGridCatalogKeyInput& input, const StopToken& stopToken );
    };

    /** @brief 카탈로그 키 콤보의 항목을 워커에서 읽고 게임 스레드에서 꺼내는 잡입니다. */
    using PropertyGridCatalogKeyJob = EditorBackgroundJob<PropertyGridCatalogKeyInput, vector<string>>;
} // namespace sw::editor
