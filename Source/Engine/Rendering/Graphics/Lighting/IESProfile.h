/**
 * @file IESProfile.h
 * @brief IES 광도 분포 파일(IESNA LM-63)을 읽어 방향마다의 광도(cd)를 돌려주고, 셰이더가 읽는 고정 크기 표로 굽습니다.
 * @details 에셋 종류 "IESProfile"(접미사 `.ies`)이다. 빛 컴포넌트가 경로(`LightComponent::_iesProfile`)로 가리키고, 수집기가 구운 표를 프로브 버퍼(t13)에 붙인다
 *          (`LightProbeElementBuilder::appendLightProfile`). 팩에는 원본 글이 그대로 담기고 읽을 때 한 번 굽는다. 파일이 수 KB 라 따로 쿠킹본을 두지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct IESProfile
     * @brief LM-63(1986 · 1991 · 1995 · 2002 · 2019) 파일 하나의 광도 표입니다. 각은 도(°), 광도는 칸델라 배율을 곱한 값입니다.
     * @details 언리얼 `UTextureLightProfile` · 유니티 HDRP IES 임포터 · Godot 4 의 IES 지원처럼 Type C 광도계(수직각 0° 가 빛 축)만 받는다.
     *          수평각 대칭은 LM-63 의 규약대로 마지막 수평각이 정한다: 하나면 축 대칭, 90° 면 사분면 대칭, 180° 면 좌우 대칭, 360° 면 대칭 없음, 90°~270° 는 2019 판의 좌우 대칭이다.
     *          `TILT=<파일>` 은 다른 파일을 읽어야 해 받지 않는다(Unsupported). `TILT=INCLUDE` 의 기울기 표는 읽고 버린다(언리얼도 쓰지 않는다).
     */
    REFLECT( DevReflect )
    struct SW_API IESProfile
    {
        REFLECT_BODY( DevReflect );
        /** @brief 구운 표의 수직각 칸 수(0° ~ 180°, 양 끝 포함)와 수평각 칸 수(0° ~ 360°, 끝은 처음과 같아 뺀다)입니다. 셰이더와 같은 값이다(binding_slots.hlsli 8 절). */
        static constexpr uint32 kBakedVerticalCount   = shaderslot::kLightProfileVerticalCount;
        static constexpr uint32 kBakedHorizontalCount = shaderslot::kLightProfileHorizontalCount;
        /** @brief 구운 표의 float4 원소 수입니다(원소 하나에 수직 칸 넷). */
        static constexpr uint32 kBakedFloat4Count = kBakedVerticalCount * kBakedHorizontalCount / 4u;
        static_assert( kBakedVerticalCount % 4u == 0u, "셰이더는 float4 하나에서 수직 칸 넷을 읽는다(LightProfile::evaluate)" );

        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 원본 글을 그대로 담는다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".ies", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `IESProfile.cpp` 의 공유 캐시 줄 — 파일을 고치면 다시 읽고 `SharedAssetRef` 로 쥔 수집기가 새 판을 본다). */
        static constexpr AssetTypeDesc kAssetType{ "IESProfile", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };

        vector<float32> _listVerticalAngle;   ///< 수직각(오름차순, 0° = 빛 축)
        vector<float32> _listHorizontalAngle; ///< 수평각(오름차순)
        vector<float32> _listCandela;         ///< 광도(cd) — 수평각마다 수직각 줄 하나(`[수평 × 수직 수 + 수직]`)
        vector<float32> _listBakedValue;      ///< `bakeTable` 의 결과(`parse` 가 채운다). 프로브 버퍼에 붙일 값이다

        /** @brief 에셋 @p assetID 를 읽습니다(공유 캐시의 로더). 못 읽으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );

    private:
        /** @brief 수평각 @p horizontalDegrees 를 이 표의 대칭으로 접어 표 범위 안의 각으로 돌려줍니다. */
        [[nodiscard]] float32 foldHorizontal( float32 horizontalDegrees ) const;
        /** @brief LM-63 글 @p text 를 읽고 표를 굽습니다. 숫자가 모자라거나 각이 오름차순이 아니거나 Type C 가 아니면 실패입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static expected<IESProfile> parse( string_view text );
        /** @brief 가장 큰 광도(cd)입니다. 구운 표는 이 값으로 나눠 0 ~ 1 이다. */
        [[nodiscard]] FUNCTION( TestCallable )
        float32 findMaxCandela() const;
        /** @brief 수직각 @p verticalDegrees · 수평각 @p horizontalDegrees 의 광도(cd)입니다. 대칭을 접고 두 각 모두 선형 보간합니다. 표의 수직 범위 밖은 0 입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        float32 sampleCandela( float32 verticalDegrees, float32 horizontalDegrees ) const;
        /**
         * @brief 셰이더가 읽는 표(`kBakedVerticalCount` × `kBakedHorizontalCount`, 수평 줄 차례, 가장 큰 광도로 나눔)를 @p outListValue 에 씁니다.
         * @details 언리얼은 IES 를 1D/2D 텍스처로 굽는다. 여기는 텍스처 칸을 늘리지 않으려고 LTC 표처럼 프로브 버퍼(t13)에 붙일 값으로 굽는다(binding_slots.hlsli 8 절).
         */
        FUNCTION( TestCallable )
        void bakeTable( vector<float32>& outListValue ) const;
    };

    /** @brief IES 파일을 읽어 나눠 줍니다("IESProfile"). 다시 읽으면 새 판을 넣는다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_API_EXTERN_TEMPLATE, IESProfile );
} // namespace sw
