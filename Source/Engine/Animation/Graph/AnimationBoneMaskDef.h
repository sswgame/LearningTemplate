/**
 * @file AnimationBoneMaskDef.h
 * @brief 애니메이션 레이어가 쓰는 본 마스크 데이터입니다(언리얼 Layered Blend Per Bone 의 Branch Filter, 유니티 Avatar Mask 에 해당합니다).
 * @details XML 형식은 다음과 같다. 그래프 에셋의 `<bone_masks>` 항목에 바로 적거나, 같은 내용을 `*.bonemask.xml` 프리셋 파일(루트 `AnimationBoneMaskDef`)에 두고 "file" 로 가리킨다.
 *          @code
 *          <AnimationBoneMaskDef><roots><entry bone="Spine" weight="1" /></roots><bones><entry bone="Spine" weight="0.5" /></bones></AnimationBoneMaskDef>
 *          @endcode
 *          - roots: 그 본과 모든 자손에 가중치를 퍼뜨린다. 자손 쪽에 다른 root 가 있으면 그 아래는 그 root 의 값이다.
 *          - bones: 그 본 하나만 가중치를 바꾼다(퍼뜨리지 않는다). 퍼뜨린 뒤에 적용한다.
 *          어느 쪽에도 닿지 않는 본은 0 이다. 가중치는 0 이상 1 이하이고 필수다. 스켈레톤에 없는 본 이름은 오류다(조용히 건너뛰지 않는다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Skeleton;
    class ValidationContext;

    /** @brief 본 마스크의 항목 하나입니다. */
    struct AnimationBoneMaskEntry
    {
        hashed_string _bone{};
        float32       _weight{ 0.0f };
        uint8         _bPropagate{ SW_TRUE }; ///< "roots" 면 자손에 퍼뜨리고, "bones" 면 그 본 하나다.
    };

    /** @brief 본 마스크의 `<roots>` · `<bones>` 아래 `<entry>` 입니다(그래프 안에 적은 마스크와 프리셋 파일 `*.bonemask.xml` 이 같다). */
    REFLECT()
    struct SW_API AnimationBoneMaskEntryParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _bone{};
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _weight{ 0.0f };
    };

    /** @brief 본 마스크 프리셋 파일의 루트입니다. */
    REFLECT()
    struct SW_API AnimationBoneMaskRootParams
    {
        REFLECT_BODY();

        PROPERTY( ChildElement, ItemElement = "entry", Name = "roots" )
        vector<AnimationBoneMaskEntryParams> _listRoot{};
        PROPERTY( ChildElement, ItemElement = "entry", Name = "bones" )
        vector<AnimationBoneMaskEntryParams> _listBone{};
    };

    /**
     * @struct AnimationBoneMaskDef
     * @brief 이름 붙은 본 마스크 하나입니다. 파일 머리말의 형식을 읽고, 스켈레톤에 맞춰 본마다의 가중치를 구합니다.
     */
    struct SW_API AnimationBoneMaskDef
    {
        /** @brief 본 마스크 프리셋 파일의 접미사입니다. */
        static constexpr string_view kExtension = ".bonemask.xml";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { kExtension, AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `AnimationBoneMaskDef.cpp` 의 `SW_ASSET_TYPE`). */
        static constexpr AssetTypeDesc kAssetType{ "AnimationBoneMaskDef", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} };

        hashed_string                  _name{};
        string                         _filePath{}; ///< 프리셋 파일에서 읽었으면 그 경로입니다. 그래프를 쓸 때 본문 대신 이 경로를 씁니다.
        vector<AnimationBoneMaskEntry> _listEntry{};

        /** @brief 읽은 칸 @p params 의 항목으로 바꿉니다. 항목이 하나도 없으면 @p context 에 오류를 적고 false 입니다. */
        [[nodiscard]] bool assignEntries( const AnimationBoneMaskRootParams& params, ValidationContext& context );
        /** @brief 프리셋 파일을 읽습니다. 성공하면 `_filePath` 를 그 경로로 둡니다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /** @brief 항목을 파일 칸으로 옮깁니다(`assignEntries` 의 짝). */
        [[nodiscard]] AnimationBoneMaskRootParams makeParams() const;
        /**
         * @brief 스켈레톤의 본마다 가중치를 구해 @p outListWeight(본 수 크기)에 씁니다.
         * @return 스켈레톤에 없는 본을 가리키면 오류를 남기고 false 입니다. 그때 @p outListWeight 는 모두 0 입니다.
         */
        [[nodiscard]] bool tryComputeBoneWeights( const Skeleton& skeleton, vector<float32>& outListWeight ) const;
    };
} // namespace sw
