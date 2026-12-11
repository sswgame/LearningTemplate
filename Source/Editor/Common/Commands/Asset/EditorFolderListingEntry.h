/**
 * @file EditorFolderListingEntry.h
 * @brief 콘텐츠 브라우저 폴더 목록의 항목 값(읽는 동작은 `EditorFolderListing.h`).
 * @details 값만 둔다: 백그라운드 잡(`EditorAssetIndexJob.h`)과 패널 Model 이 목록을 값으로 들 때 디스크 동작을 끌어오지 않게 가른다(MVVM View include 계약, `docs/agents/EditorUI.md`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Path/AbsolutePath.h"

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
