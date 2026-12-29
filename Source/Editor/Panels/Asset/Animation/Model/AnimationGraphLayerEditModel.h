/**
 * @file AnimationGraphLayerEditModel.h
 * @brief 애니메이션 그래프의 레이어 · 본 마스크 목록을 고치는 명령입니다. ImGui 없이 그래프 값만 다룹니다.
 * @details 그리기는 `AnimationGraphPanel::LayerEditor` 가 맡고, 고른 항목 번호와 되돌리기 이름도 거기에 남습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class AnimationGraphAsset;

    struct AnimationBoneMaskDef;
    struct AnimationGraphLayerDef;
} // namespace sw

namespace sw::editor
{
    /** @brief 프리셋 칸을 고른 결과입니다. 값이 그대로면 `Failed` 입니다. */
    ENUM()
    enum class BoneMaskPresetResult : uint8
    {
        Embedded, ///< 프리셋을 비워 지금 항목을 그래프에 넣었다
        Loaded,   ///< 프리셋 파일로 항목을 채웠다
        Failed,   ///< 읽지 못해 마스크가 그대로다(이유는 로그에 있다)
    };

    /**
     * @struct AnimationGraphLayerEditModel
     * @brief 레이어 · 마스크 목록 명령입니다.
     */
    struct AnimationGraphLayerEditModel
    {
        /** @brief 빈 이름과 첫 클립을 가진 레이어를 끝에 더하고 그 번호를 돌려줍니다. */
        static int32 addLayer( AnimationGraphAsset& inoutGraph );
        /** @brief @p index 의 레이어를 @p step(-1 · +1) 만큼 옮기고 새 번호를 돌려줍니다. 범위를 벗어나면 그대로 @p index 입니다. */
        static int32 moveLayer( AnimationGraphAsset& inoutGraph, int32 index, int32 step );
        /** @brief @p index 의 레이어를 지웁니다. 범위를 벗어나면 그대로 false 입니다. */
        [[nodiscard]] static bool removeLayer( AnimationGraphAsset& inoutGraph, int32 index );
        /**
         * @brief 마스크 @p inoutMask 의 이름을 @p name 으로 바꾸고, 그 마스크를 쓰던 레이어도 새 이름을 가리키게 합니다(이름이 곧 레이어의 참조다).
         * @return 바꿨으면 true 입니다. 같은 이름이면 false, 비었거나 다른 마스크가 쓰는 이름이면 경고를 남기고 false 입니다.
         */
        [[nodiscard]] static bool renameMask( AnimationGraphAsset& inoutGraph, AnimationBoneMaskDef& inoutMask, const hashed_string& name );
        /**
         * @brief 새 마스크(@p firstBoneName 과 그 자손)를 끝에 더하고 그 번호를 돌려줍니다.
         * @param[in] firstBoneName 고른 스켈레톤의 루트 본입니다. 스켈레톤이 없으면 빈 이름이고, 고쳐 쓸 새 이름이 들어갑니다.
         */
        static int32 addMask( AnimationGraphAsset& inoutGraph, const hashed_string& firstBoneName );
        /** @brief 마지막 항목의 사본을 마스크 끝에 더합니다. 항목이 없으면(Undo 로 되살린 깨진 마스크) `addMask` 와 같은 첫 항목을 더합니다. */
        static void addMaskEntry( AnimationBoneMaskDef& inoutMask, const hashed_string& firstBoneName );
        /** @brief 그 마스크를 쓰는 첫 레이어입니다. 없으면 nullptr 입니다. */
        static const AnimationGraphLayerDef* findLayerUsingMask( const AnimationGraphAsset& graph, const hashed_string& maskName );
        /** @brief 마스크를 지웁니다. 레이어가 쓰는 마스크는 저장한 그래프가 로드 오류가 되므로 지우지 않고 false 입니다. */
        [[nodiscard]] static bool removeMask( AnimationGraphAsset& inoutGraph, int32 index );
        /** @brief 프리셋 칸 값을 적용합니다. 빈 글이면 지금 항목을 그래프에 넣고, 아니면 파일을 읽어 항목을 바꿉니다. */
        [[nodiscard]] static BoneMaskPresetResult applyMaskPreset( AnimationBoneMaskDef& inoutMask, string_view presetPath );
    };
} // namespace sw::editor
