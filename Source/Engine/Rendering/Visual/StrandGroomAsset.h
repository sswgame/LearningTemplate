/**
 * @file StrandGroomAsset.h
 * @brief DCC 에서 만든 가닥 머리카락(`.groom`)입니다. 가닥마다 점 수가 같은 쉬는 모양이고, 에디터의 `StrandGroomImporter` 가 Alembic(`.abc`) 곡선에서 만듭니다(언리얼 Groom Asset 자리).
 * @details 형식(리틀 엔디언)은 매직 `SWGR`, 판, 가닥 점 수, 가닥 수, 점(가닥 × 점, float3, 컴포넌트 로컬 m, 뿌리부터)이다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @struct StrandGroomAsset @brief `.groom` 하나의 내용입니다. */
    REFLECT( DevReflect )
    struct SW_API StrandGroomAsset
    {
        REFLECT_BODY( DevReflect );
        friend struct AssetTypeLoader;

        static constexpr FormatDesc  kFormat{ "SWGR" };
        static constexpr uint32      kVersion   = kFormat._version; ///< 임포트 스탬프가 섞는다
        static constexpr string_view kExtension = ".groom";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { kExtension, AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `StrandGroomAsset.cpp`). */
        static constexpr AssetTypeDesc kAssetType{ "StrandGroomAsset", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} };

        vector<float3> _listPoint;       ///< 가닥 × 점, 가닥 순서
        uint32         _pointCount{ 0 }; ///< 가닥 하나의 점 수(뿌리 포함)

        uint32 getStrandCount() const { return _pointCount == 0 ? 0u : static_cast<uint32>( _listPoint.size() ) / _pointCount; }
        /** @brief 점 수 · 가닥 수가 `StrandHairShape` 의 범위 안이고 점이 모두 유한하면 true 입니다. */
        bool isValid() const;
        /** @brief 쉬는 점(xyz 로컬 자리, w 뿌리 0 → 끝 1)을 채웁니다(`StrandHairShape::computeRestPoints` 와 같은 배치). */
        void computeRestPoints( vector<float4>& outListPoint ) const;
        /** @brief 파일 바이트를 만듭니다. */
        void makeBytes( vector<uint8>& outBytes ) const;

    private:
        /** @brief 에셋 경로의 파일을 읽습니다. 종류의 로더(공유 캐시)만 부른다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /** @brief 파일 바이트를 읽습니다. 형식 · 개수 · 값이 틀리면 false 이고 내용은 부르기 전 그대로입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        bool readFromBytes( const uint8* pData, size_t byteCount, string_view sourceLabel );
    };

    /** @brief 이 종류의 공유 캐시입니다 — 인스턴스화는 `StrandGroomAsset.cpp` 가 한다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_API_EXTERN_TEMPLATE, StrandGroomAsset );
} // namespace sw
