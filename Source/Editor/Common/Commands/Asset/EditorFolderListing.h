/**
 * @file EditorFolderListing.h
 * @brief 콘텐츠 브라우저가 그리는 폴더 목록을 디스크에서 읽습니다(ImGui · 에디터 범위 없음).
 * @details 하위 폴더를 읽은 횟수(`ScanStats`)는 에디터 범위의 상태 저장소(`EditorStateSubsystem`)가 센다 — 에디터 범위(또는 테스트가 건 저장소)가 있어야 `collectChildFolders` 를 부를 수 있다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Concurrency/StopToken.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Common/Commands/Asset/EditorFolderListingEntry.h"

namespace sw
{
    class AssetPaths;
    struct AssetIdentityRules;
    enum class ScanDepth : uint8; // Core/File/FileUtil.h — 값으로만 넘겨 헤더를 끌어오지 않는다
} // namespace sw

namespace sw::editor
{
    /**
     * @struct EditorFolderListing
     * @brief 폴더 하나의 항목과 직속 하위 폴더를 읽습니다. 백그라운드 워커와 폴더 트리 캐시가 부릅니다.
     */
    struct EditorFolderListing
    {
        /**
         * @brief 폴더의 직속 하위 폴더와 파일을 채웁니다. @p fileDepth 가 `ScanDepth::Recursive` 면 파일은 하위 폴더 전부에서 모으고 폴더는 직속만 모읍니다.
         * @details 원본 뿌리의 폴더(`raw/x`)면 `Content/` 의 짝 폴더(`x`)에서 그 원본들의 임포트 산출물을 하위 에셋으로 함께 싣는다(`attachImportedOutputs`).
         */
        static void collectFolderListing( const AssetPaths& assetPaths, const AbsolutePath& folderAbs, vector<EditorFolderListingEntry>& outList, ScanDepth fileDepth,
                                          const StopToken& stopToken = {} );
        /**
         * @brief 원본 폴더 목록 @p inoutList 에 더한 `Content/` 항목을 같은 목록의 원본 항목 아래 하위 에셋으로 묶습니다. 목록의 원본에서 나오지 않은 `Content/` 항목은 뺍니다. 디스크를 보지 않는다.
         * @details 산출물에서 원본을 찾는 길은 `AssetIdentityRules::collectImportedSources` 하나이고 폴더 이름은 보지 않는다. 원본에는 `_subAssetCount`, 산출물에는 `_ownerSourceID` 를 적는다.
         *          원본 뿌리 폴더의 목록에만 부른다. 유니티가 모델 아래에 메시 · 머티리얼을 하위 에셋으로 보이는 것과 같다.
         */
        static void attachImportedOutputs( const AssetIdentityRules& rules, vector<EditorFolderListingEntry>& inoutList );
        /** @brief 폴더의 직속 하위 폴더 절대 경로를 채웁니다. */
        static void collectChildFolders( const AbsolutePath& folderAbs, vector<AbsolutePath>& outList );

        /**
         * @brief `collectChildFolders` 가 디스크를 읽은 횟수의 상태입니다. 에디터 범위의 상태 저장소가 소유해 에디터마다(테스트마다) 따로 센다.
         * @details 상태 저장소의 열쇠가 형식이라 테스트가 `getEditorState<ScanStats>()` 로 읽으려면 이름이 보여야 한다("그릴 때마다 디스크를 읽지 않는다" 확인).
         */
        struct ScanStats
        {
            DevCounter _scanCount;
        };
    };
} // namespace sw::editor
