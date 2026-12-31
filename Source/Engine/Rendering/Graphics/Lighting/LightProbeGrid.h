/**
 * @file LightProbeGrid.h
 * @brief 라이트 프로브 격자 하나의 베이크 결과(`.probes`)입니다. 균일 격자의 프로브마다 2차 구면 조화 함수(SH9 RGB)를 담습니다.
 * @details 유니티 APV 처럼 축 정렬 균일 격자입니다. 격자는 시작점(가장 낮은 모서리의 프로브), 축마다 간격, 축마다 프로브 수로 정해지고, 프로브 번호는
 *          (z × Y + y) × X + x 입니다. 베이크(CPU)가 쓰고 볼륨 컴포넌트(`LightProbeVolumeComponent`)가 읽습니다. 결과는 커밋합니다 — CI 에 GPU 가 없어
 *          내비메시처럼 결과를 저장소에 둡니다.
 *
 *          파일(리틀 엔디언): 매직 `SWLP`, 버전, 시작점 float3, 간격 float3, 프로브 수 uint32 셋, 프로브마다 float32 27 개(`SH9Color::_arrCoefficient` 순서).
 *          볼륨의 격자(위치 · 크기 · 간격)와 파일의 격자가 다르면 그 파일은 다른 볼륨의 베이크다 — 읽는 쪽이 오류로 멈추고 쓰지 않는다(다시 베이크한다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Math/SH9Color.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    /**
     * @struct LightProbeGridLayout
     * @brief 격자의 모양입니다 — 시작점, 축마다 간격, 축마다 프로브 수. 볼륨이 자기 트랜스폼에서 만들고 파일이 같은 값을 싣습니다.
     */
    struct SW_API LightProbeGridLayout
    {
        /// @brief 격자 하나의 프로브 수 상한(256 × 64 × 256)입니다. 깨진 파일 머리말이나 너무 큰 볼륨이 큰 할당과 32 비트 번호 넘침을 일으키지 않게 막는다.
        static constexpr uint32 kMaxProbeCount = 4194304;

        float3 _origin{};  ///< 가장 낮은 모서리 프로브의 월드 위치
        float3 _spacing{}; ///< 축마다 프로브 사이 거리(m), 모두 0 보다 크다
        uint32 _countX{ 0 };
        uint32 _countY{ 0 };
        uint32 _countZ{ 0 };

        /** @brief 프로브 수입니다. 빈 축이 있거나 `kMaxProbeCount` 를 넘는 격자는 쓸 수 없는 격자라 0 이다. */
        uint32 getProbeCount() const;
        /** @brief 모양이 같은지 봅니다(위치 · 간격은 @p tolerance 안에서). 다르면 다른 볼륨의 베이크입니다. */
        bool matches( const LightProbeGridLayout& other, float32 tolerance ) const;
    };

    /** @brief `.probes` 하나의 내용입니다. 파일 머리말을 참고하세요. */
    REFLECT( DevReflect )
    struct SW_API LightProbeGrid
    {
        REFLECT_BODY( DevReflect );
        static constexpr string_view kExtension = ".probes";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { kExtension, AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `LightProbeGrid.cpp` 의 `SW_SHARED_ASSET_CACHE`). */
        static constexpr AssetTypeDesc kAssetType{ "LightProbeGrid", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };

        LightProbeGridLayout _layout{};
        vector<SH9Color>     _listProbe; ///< 프로브마다 하나, 번호 순서((z × Y + y) × X + x)

        /** @brief 모양과 프로브 수가 맞는지(간격이 양수, 프로브가 모양만큼 있는지) 봅니다. */
        void validate( ValidationContext& context ) const;
        /** @brief 비웁니다. */
        void clear();

        /** @brief 파일로 씁니다. 부모 폴더가 없으면 만듭니다. */
        [[nodiscard]] bool saveToFile( const AbsolutePath& absPath ) const;
        /** @brief 에셋 경로(또는 절대 경로)에서 읽습니다. 못 읽거나 틀리면 그 까닭입니다. */
        [[nodiscard]] expected<void> loadFromAsset( const AssetID& assetID );

    private:
        /** @brief 바이트로 만듭니다(리틀 엔디언). */
        FUNCTION( TestCallable )
        void makeBytes( vector<uint8>& outBytes ) const;
        /** @brief 바이트를 읽습니다. 매직, 버전, 길이, 구조가 틀리면 그 까닭이고 내용은 부르기 전 그대로입니다(새 값에 읽어 다 읽었을 때만 옮긴다). */
        [[nodiscard]] FUNCTION( TestCallable )
        expected<void> readFromBytes( const uint8* pData, size_t size );
    };

    /** @brief 격자를 경로마다 한 번 읽어 나눠 줍니다("LightProbeGrid", 인스턴스화는 `LightProbeGrid.cpp`). 씬 · 셀의 미리 읽기가 붙들고 볼륨이 받는다(`BakedProbeData::reload`). */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_API_EXTERN_TEMPLATE, LightProbeGrid );
} // namespace sw
