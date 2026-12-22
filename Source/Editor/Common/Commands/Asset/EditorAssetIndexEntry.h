/**
 * @file EditorAssetIndexEntry.h
 * @brief 콘텐츠 트리를 읽은 결과 값 — 퀵 런처 항목, 에셋 종류별 개수(분류 동작은 `EditorAssetClassifier.h`), 콘텐츠 브라우저 폴더 항목(읽는 동작은 `EditorFolderListing.h`).
 * @details 값만 둔다: 백그라운드 잡(`EditorAssetIndexJob.h`)과 패널 Model 이 결과를 값으로 들 때 분류 · 디스크 동작을 끌어오지 않게 가른다(MVVM View include 계약, `docs/agents/EditorUI.md`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Common/Workspace/Asset/EditorAssetType.h"

namespace sw::editor
{
    /** @brief Content Browser 폴더의 항목 하나입니다. */
    struct EditorFolderListingEntry
    {
        string       _name;
        string       _relativePath;
        AbsolutePath _absolutePath;
        string       _extension;
        bool         _bIsFolder{ false };
        bool         _bReadOnly{ false }; ///< 파일이 읽기 전용이다. 버전 관리가 잠그기 전이거나 사람이 막은 경우다. 목록을 만들 때 워커가 확인한다.
        string       _ownerSourceID{};    ///< 원본 폴더 목록에 더한 임포트 산출물이면 그 원본 항목의 에셋 id 다. 원본 아래 하위 에셋으로 보인다(`EditorFolderListing::attachImportedOutputs`)
        uint32       _subAssetCount{ 0 }; ///< 원본 항목이면 같은 목록에 든 하위 에셋 수다
    };
} // namespace sw::editor

namespace sw::editor
{
    /** @brief Resource 폴더 스캔으로 만든 퀵 런처용 파일 항목 */
    struct EditorAssetIndexEntry
    {
        EditorAssetType _kind{};   ///< 애셋 종류(`EditorAssetTypeRegistry::findKind`)
        string          _category; ///< 종류의 단수 이름(`EditorAssetTypeRegistration::_pDisplayName`)
        string          _title;
        string          _detail;
        string          _path; ///< 에셋 id(콘텐츠 브라우저 · 끌어 놓기와 같은 형태)
    };
} // namespace sw::editor

namespace sw::editor
{
    /** @brief 에셋 종류 하나 */
    struct EditorAssetKindCount
    {
        EditorAssetType _kind{};
        const utf8*     _pLabel{ nullptr }; ///< 종류의 브라우저 라벨(`EditorAssetTypeRegistration::_pBrowserLabel`)
        size_t          _count{ 0 };
    };
} // namespace sw::editor

namespace sw::editor
{
    /** @brief 프로파일러 에셋 종류별 개수 — 종류 등록의 순서대로 종류마다 한 줄 */
    struct EditorAssetKindCounts
    {
        vector<EditorAssetKindCount> _listKindCount;
    };
} // namespace sw::editor
