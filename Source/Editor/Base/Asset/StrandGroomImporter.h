/**
 * @file StrandGroomImporter.h
 * @brief DCC 가 내보낸 머리카락 곡선(`Content/<x>/raw/grooms/` 의 Alembic `.abc`)을 `Content/<x>/resource/grooms/<이름>.groom` 으로 임포트합니다(`App --import-models`).
 * @details 첫 샘플의 곡선만 읽고 부모 변환을 곱한다. 단위는 m, 원점은 머리 구의 중심(`StrandHairComponent` 의 로컬 원점)이다. Alembic 은 오른손 +Y 위라 glTF 와 같이 X 를 뒤집는다(`ModelImportUtil::convertToEngineSpace`).
 *          가닥 점 수는 파일에서 가장 긴 곡선의 정점 수를 `StrandHairShape` 의 범위로 자른 값이고, 정점 수가 다른 곡선은 호 길이로 다시 나눈다.
 *          shortcut: 3 차 곡선의 제어점도 꺾은선으로 읽는다. 제어점이 성긴 베지어 그룸을 쓰게 되면 기저대로 샘플링한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/FileWritePolicy.h"

namespace sw
{
    class AssetPaths;
    struct StrandGroomAsset;
} // namespace sw

namespace sw::editor
{
    struct AssetImportSummary;
    struct AssetSourceBatch;

    /** @brief 머리카락 곡선 원본 → `.groom` 입니다. */
    struct StrandGroomImporter
    {
        /** @brief 원본(`raw/<x>/grooms/…`)과 결과(`<x>/grooms/…`)가 함께 쓰는 폴더 이름입니다. */
        static constexpr string_view kImportFolder = "grooms";

        /** @brief Alembic 파일 바이트를 그룸으로 읽습니다. 곡선이 없거나 개수 · 값이 범위 밖이면 이유를 남기고 false 이며 @p outGroom 은 그대로입니다. */
        [[nodiscard]] static bool readGroom( const vector<uint8>& bytes, string_view sourceLabel, StrandGroomAsset& outGroom );
        /** @brief 원본 트리의 모든 `grooms/` 를 스탬프와 대조하고, @p mode 가 Apply 이면 어긋난 것을 임포트합니다. */
        [[nodiscard]] static AssetImportSummary importAllGrooms( const AssetPaths& assetPaths, WriteMode mode );
        /** @brief 원본 id `raw/…/grooms/` 아래의 원본이면 true 입니다. */
        static bool isRawGroomPath( string_view path );
        /** @brief 에디터 핫 리로드가 넘긴 바뀐 원본만 임포트합니다. 워커에서 불린다. */
        static void importChangedSources( AssetSourceBatch& batch );
    };
} // namespace sw::editor
