/**
 * @file RenderTargetViewParams.h
 * @brief 렌더 타깃 창의 보기 계산을 담당합니다. CPU 로 읽은 픽셀을 값으로 풀고, 채널 선택과 깊이 선형화를 거쳐 미리보기 RGBA8 을 만듭니다. ImGui 에 의존하지 않으며 EditorTest 가 테스트합니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/GraphicsCore/RHIFormat.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct RHITextureMipSpan;
} // namespace sw

namespace sw::editor
{
    /** @brief 미리보기에 보여 줄 채널입니다. 한 채널만 고르면 그 값을 회색으로 보여 줍니다. */
    ENUM()
    enum class RenderTargetChannel : uint8
    {
        RGBA = 0, ///< 색 그대로 보여 준다. 알파는 무시한다
        Red,
        Green,
        Blue,
        Alpha,
        Count,
    };

    struct RenderTargetPreviewImage;

    /** @brief 미리보기 계산의 입력입니다. */
    struct RenderTargetViewParams
    {
        /** @brief 깊이 선형화 기본 면입니다 — 카메라 기본값(`CameraComponent::kDefaultNearZ` · `kDefaultFarZ`)과 같다. 창 View 가 컴포넌트 헤더를 보지 못해 .cpp 의 static_assert 가 맞춘다. */
        static constexpr float32 kDefaultNearPlane = 0.1f;
        static constexpr float32 kDefaultFarPlane  = 100.0f;

        float32             _nearPlane{ kDefaultNearPlane };       ///< 깊이 선형화에 쓰는 가까운 면(월드 단위). 다른 카메라를 보면 창에서 고친다
        float32             _farPlane{ kDefaultFarPlane };         ///< 깊이 선형화에 쓰는 먼 면(월드 단위)
        float32             _exposure{ 0.0f };                     ///< 색에 곱하는 노출(EV — 2^EV 배). HDR 타깃의 1 넘는 값을 내려 보거나 어두운 값을 올려 본다(언리얼 `vis` 의 범위 조절)
        float32             _rangeLow{ 0.0f };                     ///< 고정 범위(`_bFixedRange`)의 아래 끝 — 이 값이 검정이다. 깊이는 보는 값(선형화했으면 거리)이다
        float32             _rangeHigh{ 1.0f };                    ///< 고정 범위의 위 끝 — 이 값이 흰색이다
        RenderTargetChannel _channel{ RenderTargetChannel::RGBA }; ///< 보여 줄 채널
        uint8               _bLinearizeDepth{ SW_TRUE };           ///< 깊이를 원근 투영 값으로 보고 거리로 되돌린다
        uint8               _bAutoDepthRange{ SW_TRUE };           ///< 깊이의 회색 범위를 화면에 있는 값(배경 제외)의 최솟값과 최댓값에 맞춘다
        uint8               _bFixedRange{ SW_FALSE };              ///< 값 범위를 `_rangeLow` ~ `_rangeHigh` 로 고정한다(RenderDoc 텍스처 보기의 범위 고정). 깊이에서는 자동 범위보다 앞선다

        /** @brief 노출의 한계(EV)입니다. 반정밀도 실수의 범위(약 2^16)를 덮는다. */
        static constexpr float32 kMaxExposure = 16.0f;
        /** @brief 고정 범위의 가장 좁은 폭입니다. 0 폭은 나눌 수 없다. */
        static constexpr float32 kMinRangeSpan = 1.0e-6f;
        /** @brief 아래 끝 크기에 비례한 가장 좁은 폭입니다(실수 한 걸음의 약 8 배 — 더해도 반올림에 묻히지 않는다). */
        static constexpr float32 kMinRelativeSpan = 1.0e-6f;

        /** @brief 노출을 정합니다. [-kMaxExposure, kMaxExposure] 로 자른다. */
        void setExposure( float32 exposure );
        /** @brief 고정 범위를 정합니다. 위 끝은 `makeRangeHigh` 로 아래 끝보다 크게 맞춘다. */
        void setValueRange( float32 low, float32 high );
        /** @brief 아래 끝 @p low 보다 확실히 큰 위 끝입니다. @p high 가 이미 그렇다면 그대로다(폭은 `kMinRangeSpan` 과 |low| × `kMinRelativeSpan` 가운데 큰 쪽 이상). */
        [[nodiscard]] static float32 makeRangeHigh( float32 low, float32 high );
        /** @brief 색 미리보기를 GPU 텍스처 그대로가 아니라 CPU 스냅숏으로 만들어야 하면 true 입니다(채널 하나 · 노출 · 고정 범위). 깊이는 늘 스냅숏이다. */
        bool needsSnapshotImage( bool bDepth ) const { return bDepth || _channel != RenderTargetChannel::RGBA || _exposure != 0.0f || _bFixedRange != SW_FALSE; }
        /** @brief 밉 @p mip 의 한 축 크기입니다(최소 1). */
        static uint32 getMipExtent( uint32 extent, uint32 mip ) { return mip >= kExtentBits ? 1u : ( ( extent >> mip ) > 0u ? ( extent >> mip ) : 1u ); }
        /** @brief 크기 값의 비트 수입니다 — 이만큼 밀면 0 이다(시프트가 정의되지 않는 자리). */
        static constexpr uint32 kExtentBits = 32;

        /** @brief 깊이 선형화 범위를 정합니다. 가까운 면은 0.001 이상, 먼 면은 그보다 멀게 맞춥니다(0 이나 뒤집힌 범위는 선형화를 깨뜨린다). */
        void setDepthPlanes( float32 nearPlane, float32 farPlane );

        // 렌더 타깃 창이 쓰는 계산 모음입니다. 언리얼의 Buffer Visualization, 유니티 Frame Debugger 의 타깃 보기에 해당합니다.
        /** @brief 원근 투영 깊이를 시점에서의 거리로 되돌립니다. 0 이 가까운 면이고 1 이 먼 면입니다. 면 값이 잘못되었으면 깊이를 그대로 반환합니다. */
        static float32 linearizeDepth( float32 depth, float32 nearPlane, float32 farPlane );

        /**
         * @brief 읽은 픽셀로 미리보기 RGBA8 을 만듭니다. 깊이는 선형화와 범위 조정을 거쳐 회색으로, 한 채널은 회색으로, RGBA 는 [0,1] 로 자른 색으로 만듭니다. 색은 노출(2^EV)을 곱한 뒤 자른다(알파 채널은 곱하지 않는다).
         *        고정 범위가 켜졌으면 노출 뒤의 값을 그 범위의 0 ~ 1 로 옮겨 자르고, 깊이는 그 범위가 회색 범위다.
         * @details 자동 범위는 지운 값(깊이 1 이 배경)을 빼고 잡는다. 배경까지 넣으면 하늘이 범위를 차지해 장면이 한 색으로 뭉개진다. 배경은 흰색이다.
         * @return 포맷을 풀 수 없거나 바이트가 모자라면 false 입니다.
         */
        [[nodiscard]] static bool makePreviewImage( const vector<uint8>& byte, const RHITextureMipSpan& layout, RHIFormat format, bool bDepth,
                                                    const RenderTargetViewParams& viewParams, RenderTargetPreviewImage& outImage );

        /**
         * @brief 미리보기 안의 점이 가리키는 텍셀을 구합니다. @p localPosition 는 그려진 이미지의 왼쪽 위를 기준으로 한 화면 픽셀입니다.
         * @return 점이 이미지 밖이거나 크기가 0 이면 false 입니다.
         */
        [[nodiscard]] static bool mapPreviewToTexel( const float2& localPosition, const float2& drawSize, uint32 width, uint32 height, int2& outTexel );

        /** @brief 채널 버튼에 표시할 이름을 반환합니다. "RGBA", "R", "G", "B", "A" 중 하나입니다. */
        static const utf8* getChannelLabel( RenderTargetChannel channel );
    };
} // namespace sw::editor

namespace sw::editor
{
    /** @brief 미리보기 이미지와 그때 쓴 깊이 범위를 담습니다. */
    struct RenderTargetPreviewImage
    {
        vector<uint8> _byte; ///< RGBA8 이며 행 사이에 빈틈이 없다
        uint32        _width{ 0 };
        uint32        _height{ 0 };
        float32       _depthLow{ 0.0f };  ///< 회색 0 에 대응하는 깊이. 선형화했으면 거리다
        float32       _depthHigh{ 1.0f }; ///< 회색 1 에 대응하는 깊이
    };
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @struct RenderTargetHistogram
     * @brief 스냅숏 값의 분포입니다. 미리보기가 보이는 값(깊이는 보는 값, 채널 하나는 그 채널, RGBA 는 휘도 — 모두 노출을 곱한 뒤)을 `kBucketCount` 칸에 센다.
     * @details 칸의 범위는 고정 범위가 켜졌으면 그 범위, 아니면 센 값의 최솟값 ~ 최댓값이다. 깊이 배경(1)과 유한하지 않은 값은 세지 않고 `_skippedCount` 에 둔다.
     *          스냅숏은 채널 보기 · 픽셀 값을 위해 이미 CPU 에 있다. 그래서 GPU 컴퓨트로 다시 읽지 않고 그 바이트를 한 번 훑는다(RenderDoc 은 GPU 로 세지만 그 자리는 CPU 사본이 없다).
     */
    struct RenderTargetHistogram
    {
        static constexpr uint32 kBucketCount = 256;

        uint32  _arrBucket[kBucketCount]{};
        float32 _low{ 0.0f };       ///< 첫 칸의 아래 끝
        float32 _high{ 1.0f };      ///< 끝 칸의 위 끝
        uint32  _countedCount{ 0 }; ///< 칸에 든 값 수
        uint32  _outsideCount{ 0 }; ///< 고정 범위 밖이라 끝 칸에 몰아 센 값 수(칸에도 든다)
        uint32  _skippedCount{ 0 }; ///< 세지 않은 값 수(깊이 배경 · NaN · Inf)
        uint32  _peakCount{ 0 };    ///< 가장 많은 칸의 수(막대 높이의 기준)

        /**
         * @brief 읽은 픽셀(@p byte · @p layout · @p format)의 분포를 셉니다. 보기 설정 @p viewParams 의 채널 · 노출 · 깊이 선형화 · 고정 범위를 미리보기와 같은 식으로 쓴다.
         * @return 포맷을 풀 수 없거나 바이트가 모자라면 false 이고 값은 비운다.
         */
        [[nodiscard]] bool build( const vector<uint8>& byte, const RHITextureMipSpan& layout, RHIFormat format, bool bDepth, const RenderTargetViewParams& viewParams );
    };
} // namespace sw::editor
