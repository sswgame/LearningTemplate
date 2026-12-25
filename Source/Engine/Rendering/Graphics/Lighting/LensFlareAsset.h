/**
 * @file LensFlareAsset.h
 * @brief 빛 하나의 렌즈 플레어(`*.lensflare.xml`)입니다 — 빛에서 화면 가운데를 지나는 축 위에 놓는 스프라이트 원소 목록과 가림 · 가장자리 감쇠 값.
 * @details 빛 컴포넌트가 경로(`LightComponent::_lensFlarePath`)로 가리키고, 렌더러의 렌즈 플레어 패스(`RenderPassKind::LensFlare`, lens_flare.hlsl)가 그린다.
 *          블룸에서 고스트를 뽑는 화면 효과와 달리 빛마다 데이터로 정한 스프라이트다(언리얼 Lens Flare 의 이미지 기반 고스트와 다른, 유니티 SRP Lens Flare(Data Driven) 자리 — 기억에 의존한 비교).
 *          모양은 셰이더가 깎는 절차적 모양 넷과 텍스처 스프라이트(Image — 원소의 `_texture`, 유니티 SRP Lens Flare 의 Image 원소)다.
 *          파일은 공유 캐시(`SharedAssetCache<LensFlareAsset>`)가 읽고, 고치면 다시 읽는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/Data/Serialization/XML/ReflectedXMLFile.h"

#include "shared/binding/binding_slots.hlsli"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{

    /** @brief 플레어 원소의 모양입니다. 값은 셰이더(lens_flare.hlsl)의 `kLensFlareShape*` 와 같은 정의(binding_slots.hlsli)다. */
    ENUM()
    enum class LensFlareShape : uint8
    {
        Glow   = SW_LENS_FLARE_SHAPE_GLOW,   ///< 가운데가 밝고 바깥으로 지수로 줄어드는 빛무리
        Disc   = SW_LENS_FLARE_SHAPE_DISC,   ///< 가장자리가 부드러운 원판(고스트)
        Ring   = SW_LENS_FLARE_SHAPE_RING,   ///< 고리(헤일로)
        Streak = SW_LENS_FLARE_SHAPE_STREAK, ///< 가로로 긴 줄(아나모픽 줄무늬)
        Image  = SW_LENS_FLARE_SHAPE_IMAGE,  ///< 텍스처 스프라이트(원소의 `_texture` — rgb × 알파를 색에 곱한다)
    };

    /** @brief 플레어 원소 하나 — 축 위의 자리, 크기, 색, 모양입니다. */
    REFLECT()
    struct SW_API LensFlareElement
    {
        REFLECT_BODY();

        PROPERTY( Required )
        LensFlareShape _shape{ LensFlareShape::Glow };
        /** @brief 빛(0)에서 화면 가운데(1)를 지나는 축 위의 자리입니다. 1 보다 크면 가운데 너머 반대쪽이다(고스트). */
        PROPERTY( Required )
        float32 _axisPosition{ 0.0f };
        /** @brief 반지름(화면 높이에 대한 비율)입니다. */
        PROPERTY( Required, Min = 0 )
        float32 _size{ 0.0f };
        /** @brief 색 × 세기(HDR, 선형)입니다. 빛의 색 × 세기에 곱한다. */
        PROPERTY( Required, ColorHDR, Tooltip = "Colour times intensity, HDR linear; multiplied into the light colour" )
        float3 _color{};
        /** @brief 모양이 Image 인 원소의 텍스처입니다(스프라이트 사각형에 그대로 편다). 다른 모양은 비워야 한다 — 읽기가 어긋난 칸을 오류로 막는다. */
        PROPERTY( SkipIfEmpty, Tooltip = "Sprite texture of an Image element (empty for procedural shapes)" )
        DataPath _texture;
    };

    /** @brief 렌즈 플레어 파일 하나입니다. 파일 머리말을 참고하세요. */
    REFLECT()
    struct SW_API LensFlareAsset : public ReflectedXMLAsset<LensFlareAsset>
    {
        REFLECT_BODY();

        /** @brief 렌즈 플레어 파일의 확장자입니다. */
        static constexpr string_view kExtension = ".lensflare.xml";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { kExtension, AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `LensFlareAsset.cpp` 의 공유 캐시 줄 — 파일을 고치면 다시 읽고, `SharedAssetRef` 로 쥔 수집기가 새 판을 본다). */
        static constexpr AssetTypeDesc kAssetType{ "LensFlareAsset", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} };

        /** @brief 원소 목록입니다(비면 읽기 오류). */
        PROPERTY()
        vector<LensFlareElement> _listElement;
        /** @brief 화면 가장자리에서 줄어드는 폭(NDC 의 비율, 0 이면 가장자리에서 바로 꺼진다)입니다. */
        PROPERTY( Required, Min = 0, Max = 1 )
        float32 _edgeFade{ 0.0f };
        /** @brief 가림을 볼 깊이 표본 반지름(화면 높이에 대한 비율)입니다 — 빛 자리 둘레 표본 중 가리지 않은 몫이 보이는 정도다. */
        PROPERTY( Required, Min = 0 )
        float32 _occlusionRadius{ 0.0f };

        /** @brief 원소가 있고, Image 원소만 텍스처를 적었는지 봅니다(적은 칸이 그림에 들지 않는 일을 읽기에서 막는다). 어긋나면 @p context 에 오류를 적습니다. */
        void validate( ValidationContext& context ) const;
    };

    /** @brief 렌즈 플레어 파일을 읽어 나눠 줍니다("LensFlareAsset"). 다시 읽으면 새 판을 넣는다(언리얼 · 유니티 에셋 핫 리로드 자리). */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_API_EXTERN_TEMPLATE, LensFlareAsset );
} // namespace sw
