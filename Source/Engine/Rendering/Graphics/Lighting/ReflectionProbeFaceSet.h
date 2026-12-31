/**
 * @file ReflectionProbeFaceSet.h
 * @brief 반사 프로브 하나를 GPU 로 찍은 면 여섯과 그것을 프로브 데이터로 접는 CPU 일입니다. 에디터 베이크와 실시간 갱신이 함께 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Graphics/Lighting/ReflectionProbeAsset.h"

namespace sw
{
    /**
     * @struct ReflectionProbeFaceSet
     * @brief 프로브 하나의 면 여섯과 접기 인자입니다.
     * @details 찍기와 접기를 나눈다 - 찍기는 GPU 를 기다리는 일이고, 풀기 · 접기(`makeProbeData`)는 CPU 일이라 워커에 맡긴다. 거르기는 베이크면 같은 워커, 실시간이면 GPU 다(`ReflectionFilterMode`).
     */
    struct SW_API ReflectionProbeFaceSet
    {
        /** @struct Capture @brief GPU 에서 읽은 면 하나입니다 - 후처리 앞 조명 결과(RGBA16F) 바이트 그대로와 그린 카메라입니다. */
        struct Capture
        {
            vector<uint8> _bytes;         ///< 행 0 이 위, 행마다 `_rowBytes`
            float4x4      _viewProj{};    ///< 그린 카메라의 뷰-투영(`ReflectionProbeAsset::Face::_viewProj`)
            float3        _forward{};     ///< 그 카메라가 보는 방향
            uint32        _rowBytes{ 0 }; ///< 한 행의 바이트(읽기 레이아웃)
            uint32        _size{ 0 };     ///< 한 변 픽셀 수
        };

        /// @brief 찍는 카메라의 가까운 면 · 먼 면(m) — 프로브 둘레의 벽이 잘리지 않을 만큼 가깝고, 방 몇 개를 덮을 만큼 멀다.
        static constexpr float32 kCaptureNearPlane = 0.05f;
        static constexpr float32 kCaptureFarPlane  = 500.0f;

        Capture _arrFace[ReflectionProbeAsset::kFaceCount];
        float3  _capturePosition{};
        uint32  _resolution{ 0 };  ///< 옥타헤드럴 한 변(프로브의 칸)
        uint32  _sampleCount{ 0 }; ///< 거르기 표본 수(프로브의 칸)
        uint32  _mipCount{ 0 };    ///< 거르기 원본의 밉 수 상한(`RenderSettings::_reflectionProbeFilterMipCount` — 찍을 때 정해 워커에 넘긴다)

        /** @brief @p capturePosition 에서 여섯 축을 90° 정사각으로 보는 면의 크기와 카메라를 채웁니다. 픽셀은 비어 있다 - 찍는 쪽이 채운다. */
        static ReflectionProbeFaceSet make( const float3& capturePosition, uint32 faceSize, uint32 resolution, uint32 sampleCount, uint32 mipCount );

        /**
         * @brief 찍은 면을 선형 RGB 로 풀고(half → float) 접어 @p outData 에 담습니다. 거칠기 단계는 @p mode 대로 여기서 거르거나 원본만 남긴다. GPU · 씬 · 서비스를 쓰지 않아 아무 스레드에서 불러도 된다(워커).
         * @return 면의 바이트가 모자라거나 거르기가 거절하면 그 까닭입니다.
         */
        [[nodiscard]] expected<void> makeProbeData( ReflectionProbeAsset& outData, ReflectionFilterMode mode = ReflectionFilterMode::Bake ) const;
    };
} // namespace sw
