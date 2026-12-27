#include "pch.h"

#include "Editor/Panels/Diagnostics/RenderTarget/Model/RenderTargetViewParams.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/Memory/Memory.h"
#include "Core/Task/TaskSubsystem.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Rendering/Graphics/Diagnostics/RenderTargetRegistrySubsystem.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"
#include "Engine/World/Object/Component/CameraComponent.h"

namespace sw::editor
{
    static_assert( RenderTargetViewParams::kDefaultNearPlane == CameraComponent::kDefaultNearZ && RenderTargetViewParams::kDefaultFarPlane == CameraComponent::kDefaultFarZ,
                   "깊이 선형화 기본 면은 카메라 기본값과 같다" );

    namespace
    {
        struct RenderTargetViewParamsInternal
        {
            static constexpr int32   kMaxByte     = 255;
            static constexpr float32 kMinPlaneGap = 0.001f;

            /** @brief 분포를 나눠 셀 때 블록 하나의 행 수입니다. */
            static constexpr uint32 kRowsPerBlock = 32;

            /** @brief 값의 최소 · 최대입니다. 센 값이 없으면 `_low > _high` 입니다. */
            struct ValueRange
            {
                float32 _low{ std::numeric_limits<float32>::max() };
                float32 _high{ std::numeric_limits<float32>::lowest() };

                void add( float32 value )
                {
                    _low  = MathUtil::min( _low, value );
                    _high = MathUtil::max( _high, value );
                }
                static ValueRange merge( ValueRange left, const ValueRange& right )
                {
                    left._low  = MathUtil::min( left._low, right._low );
                    left._high = MathUtil::max( left._high, right._high );
                    return left;
                }
            };

            static uint8 toUnorm8( float32 value )
            {
                // NaN 은 saturate 를 그대로 지나가므로 먼저 0 으로 둔다.
                if ( MathUtil::isFinite( value ) == false )
                    return value > 0.0f ? kMaxByte : 0;
                return unorm8::fromFloat( value ).getRaw();
            }

            static float32 selectChannel( const float4& value, RenderTargetChannel channel )
            {
                switch ( channel )
                {
                    case RenderTargetChannel::Green:
                        return value._y;
                    case RenderTargetChannel::Blue:
                        return value._z;
                    case RenderTargetChannel::Alpha:
                        return value._w;
                    case RenderTargetChannel::Red:
                    case RenderTargetChannel::RGBA:
                    case RenderTargetChannel::Count:
                        return value._x;
                }
            }

            /** @brief 지운 깊이(배경)인지 봅니다. 엔진은 깊이를 1 로 지운다(파이프라인 XML 의 깊이 첨부 `_clearColor`). */
            static bool isClearedDepth( float32 depth ) { return depth >= 1.0f; }

            /** @brief 고정 범위가 켜졌으면 값을 그 범위의 0 ~ 1 로 옮깁니다. 꺼졌으면 그대로입니다. */
            static float32 applyFixedRange( float32 value, const RenderTargetViewParams& viewParams )
            {
                if ( viewParams._bFixedRange == SW_FALSE )
                    return value;
                return ( value - viewParams._rangeLow ) / ( viewParams._rangeHigh - viewParams._rangeLow ); // 폭은 `setValueRange` 가 0 보다 크게 둔다
            }

            /**
             * @brief 픽셀 값 @p value 가 분포에서 세는 한 값입니다(미리보기와 같은 채널 · 노출 · 깊이 보기, 고정 범위로 옮기기 전).
             * @return 세지 않는 값(깊이 배경 · 유한하지 않음)이면 false 입니다.
             */
            static bool readHistogramValue( const float4& value, bool bDepth, const RenderTargetViewParams& viewParams, float32 exposureScale, float32& outValue )
            {
                if ( bDepth )
                {
                    if ( isClearedDepth( value._x ) )
                        return false;
                    outValue = viewParams._bLinearizeDepth != SW_FALSE ? RenderTargetViewParams::linearizeDepth( value._x, viewParams._nearPlane, viewParams._farPlane ) : value._x;
                }
                else if ( viewParams._channel == RenderTargetChannel::Alpha )
                {
                    outValue = value._w;
                }
                else if ( viewParams._channel == RenderTargetChannel::RGBA )
                {
                    outValue = Color::getLuminance( float3{ value._x, value._y, value._z } ) * exposureScale; // RGBA 보기의 분포는 휘도 한 값으로 센다
                }
                else
                {
                    outValue = selectChannel( value, viewParams._channel ) * exposureScale;
                }
                return MathUtil::isFinite( outValue );
            }
        };
    } // namespace

    void RenderTargetViewParams::setValueRange( float32 low, float32 high )
    {
        _rangeLow  = low;
        _rangeHigh = makeRangeHigh( low, high );
    }

    float32 RenderTargetViewParams::makeRangeHigh( float32 low, float32 high )
    {
        // 절대 폭만 더하면 |low| 가 크면(32 이상) 더한 값이 반올림에 묻혀 폭이 0 이 된다 — 그 크기의 한 걸음보다 넓게 잡는다.
        const float32 span = MathUtil::max( kMinRangeSpan, MathUtil::abs( low ) * kMinRelativeSpan );
        return MathUtil::max( high, low + span );
    }

    bool RenderTargetHistogram::build( const vector<uint8>& byte, const RHITextureMipSpan& layout, RHIFormat format, bool bDepth, const RenderTargetViewParams& viewParams,
                                       TaskSubsystem* pTasks )
    {
        using Internal               = RenderTargetViewParamsInternal;
        *this                        = RenderTargetHistogram{};
        const bool bImageUndecodable = RenderTargetReadback::isDecodableFormat( format, bDepth ) == false || layout._width == 0 || layout._height == 0 ||
                                       static_cast<size_t>( layout._rowBytes ) * layout._height > byte.size();
        if ( bImageUndecodable )
            return false;
        const float32 exposureScale = MathUtil::pow( 2.0f, viewParams._exposure );
        const bool    bFixed        = viewParams._bFixedRange != SW_FALSE;
        // 고정 범위가 없으면 첫 훑기로 범위를 잡는다 — 칸의 폭이 값의 퍼짐에 맞아야 좁게 몰린 HDR 값도 칸이 갈린다.
        // 화소 수에 비례하는 일이라 행으로 나눠 돈다.
        const RenderTargetReadback::TexelReader reader = RenderTargetReadback::makeTexelReader( byte, layout, format, bDepth );
        float32                                 low    = viewParams._rangeLow;
        float32                                 high   = viewParams._rangeHigh;
        if ( bFixed == false )
        {
            const Internal::ValueRange found = TaskSubsystem::parallelReduce(
                pTasks, layout._height, Internal::kRowsPerBlock, Internal::ValueRange{},
                [&]( uint32 y, Internal::ValueRange& partial )
            {
                for ( uint32 x = 0; x < layout._width; ++x )
                {
                    float4  value{};
                    float32 counted = 0.0f;
                    if ( reader.read( x, y, value ) && Internal::readHistogramValue( value, bDepth, viewParams, exposureScale, counted ) )
                        partial.add( counted );
                }
            },
                &Internal::ValueRange::merge );
            const bool bAnyValue = found._low <= found._high; // 센 값이 없으면 0 ~ 1 칸에 아무것도 없다
            low                  = bAnyValue ? found._low : 0.0f;
            high                 = bAnyValue ? found._high : 1.0f;
        }
        _low                = low;
        _high               = RenderTargetViewParams::makeRangeHigh( low, high );
        const float32 scale = static_cast<float32>( kBucketCount ) / ( _high - _low );
        *this               = TaskSubsystem::parallelReduce(
            pTasks, layout._height, Internal::kRowsPerBlock, *this,
            [&]( uint32 y, RenderTargetHistogram& partial )
        {
            for ( uint32 x = 0; x < layout._width; ++x )
            {
                float4  value{};
                float32 counted = 0.0f;
                if ( reader.read( x, y, value ) == false || Internal::readHistogramValue( value, bDepth, viewParams, exposureScale, counted ) == false )
                {
                    ++partial._skippedCount;
                    continue;
                }
                const float32 position = ( counted - partial._low ) * scale;
                if ( MathUtil::isFinite( position ) == false )
                {
                    ++partial._skippedCount; // 범위가 실수 끝에 닿으면(폭이 무한) 칸을 정할 수 없다 — NaN 을 정수로 바꾸지 않는다
                    continue;
                }
                const bool bOutside = position < 0.0f || position >= static_cast<float32>( kBucketCount );
                if ( bFixed && bOutside )
                    ++partial._outsideCount; // 고정 범위 밖은 끝 칸에 몰아 센다. 자동 범위의 최댓값은 위 끝에 닿아 끝 칸에 든다(범위 밖이 아니다)
                const uint32 bucket = static_cast<uint32>( MathUtil::clamp( position, 0.0f, static_cast<float32>( kBucketCount - 1 ) ) );
                ++partial._arrBucket[bucket];
                ++partial._countedCount;
            }
        },
            []( RenderTargetHistogram left, const RenderTargetHistogram& right )
        {
            for ( uint32 bucket = 0; bucket < kBucketCount; ++bucket )
            {
                left._arrBucket[bucket] += right._arrBucket[bucket];
            }
            left._countedCount += right._countedCount;
            left._skippedCount += right._skippedCount;
            left._outsideCount += right._outsideCount;
            return left;
        } );
        for ( const uint32 count : _arrBucket )
        {
            _peakCount = MathUtil::max( _peakCount, count );
        }
        return true;
    }

    void RenderTargetViewParams::setDepthPlanes( float32 nearPlane, float32 farPlane )
    {
        _nearPlane = MathUtil::max( nearPlane, RenderTargetViewParamsInternal::kMinPlaneGap );
        _farPlane  = MathUtil::max( farPlane, _nearPlane + RenderTargetViewParamsInternal::kMinPlaneGap );
    }

    void RenderTargetViewParams::setExposure( float32 exposure )
    {
        _exposure = MathUtil::clamp( exposure, -kMaxExposure, kMaxExposure );
    }

    float32 RenderTargetViewParams::linearizeDepth( float32 depth, float32 nearPlane, float32 farPlane )
    {
        if ( nearPlane <= 0.0f || farPlane <= nearPlane )
            return depth;
        // 투영 깊이 d = f(z - n) / (z(f - n)) 를 z 에 대해 푼 것이다. d = 0 이면 n, d = 1 이면 f.
        const float32 denominator = farPlane - depth * ( farPlane - nearPlane );
        if ( denominator <= 0.0f )
            return farPlane;
        return nearPlane * farPlane / denominator;
    }

    bool RenderTargetViewParams::makePreviewImage( const vector<uint8>& byte, const RHITextureMipSpan& layout, RHIFormat format, bool bDepth,
                                                   const RenderTargetViewParams& viewParams, RenderTargetPreviewImage& outImage )
    {
        outImage._byte.clear();
        outImage._width              = 0;
        outImage._height             = 0;
        const bool bImageUndecodable = RenderTargetReadback::isDecodableFormat( format, bDepth ) == false || layout._width == 0 || layout._height == 0;
        if ( bImageUndecodable )
            return false;
        if ( static_cast<size_t>( layout._rowBytes ) * layout._height > byte.size() )
            return false;

        const bool bLinearize  = bDepth && viewParams._bLinearizeDepth != SW_FALSE;
        auto       toDepthView = [&viewParams, bLinearize]( float32 depth )
        { return bLinearize ? linearizeDepth( depth, viewParams._nearPlane, viewParams._farPlane ) : depth; };

        // 깊이의 회색 범위: 자동이면 배경을 뺀 최소 ~ 최대, 아니면 선형화했을 때 가까운 면 ~ 먼 면, 원래 깊이면 0 ~ 1.
        // 고정 범위가 켜졌으면 그 범위다(자동 범위보다 앞선다).
        const bool           bFixed     = viewParams._bFixedRange != SW_FALSE;
        float32              low        = bFixed ? viewParams._rangeLow : ( bLinearize ? viewParams._nearPlane : 0.0f );
        float32              high       = bFixed ? viewParams._rangeHigh : ( bLinearize ? viewParams._farPlane : 1.0f );
        const bool           bAutoRange = bFixed == false && viewParams._bAutoDepthRange != SW_FALSE;
        TaskSubsystem* const pTasks     = editor::findSubsystem<TaskSubsystem>();

        const RenderTargetReadback::TexelReader reader = RenderTargetReadback::makeTexelReader( byte, layout, format, bDepth );
        if ( bDepth && bAutoRange )
        {
            using Internal                   = RenderTargetViewParamsInternal;
            const Internal::ValueRange found = TaskSubsystem::parallelReduce(
                pTasks, layout._height, Internal::kRowsPerBlock, Internal::ValueRange{},
                [&]( uint32 y, Internal::ValueRange& partial )
            {
                for ( uint32 x = 0; x < layout._width; ++x )
                {
                    float4 value{};
                    if ( reader.read( x, y, value ) == false || Internal::isClearedDepth( value._x ) )
                        continue;
                    partial.add( toDepthView( value._x ) );
                }
            },
                &Internal::ValueRange::merge );
            if ( found._low <= found._high )
            {
                low  = found._low;
                high = found._high;
            }
        }
        outImage._depthLow  = low;
        outImage._depthHigh = high;
        const float32 span  = high - low;
        // 노출은 색에만 — 깊이는 위의 범위가, 알파는 덮임 비율이라 배율이 뜻이 없다.
        const float32 exposureScale = MathUtil::pow( 2.0f, viewParams._exposure );

        outImage._width  = layout._width;
        outImage._height = layout._height;
        outImage._byte.resize( static_cast<size_t>( layout._width ) * layout._height * 4 );
        uint8* const pImage = outImage._byte.data();
        // 행마다 제 출력 행만 쓴다.
        const auto convertRows = [&]( uint32 startRow, uint32 endRow )
        {
            uint8* pOut = pImage + static_cast<size_t>( startRow ) * layout._width * 4;
            for ( uint32 y = startRow; y < endRow; ++y )
            {
                for ( uint32 x = 0; x < layout._width; ++x )
                {
                    float4 value{};
                    (void)reader.read( x, y, value ); // 크기는 위에서 확인했다
                    float4 shown = value;
                    if ( bDepth )
                    {
                        float32 gray = 1.0f; // 배경은 먼 쪽 = 흰색
                        if ( RenderTargetViewParamsInternal::isClearedDepth( value._x ) == false )
                            gray = span > 0.0f ? ( toDepthView( value._x ) - low ) / span : 0.0f;
                        shown = float4{ gray, gray, gray, 1.0f };
                    }
                    else if ( viewParams._channel == RenderTargetChannel::Alpha )
                    {
                        const float32 gray = RenderTargetViewParamsInternal::applyFixedRange( value._w, viewParams );
                        shown              = float4{ gray, gray, gray, 1.0f };
                    }
                    else if ( viewParams._channel != RenderTargetChannel::RGBA )
                    {
                        const float32 gray = RenderTargetViewParamsInternal::applyFixedRange( RenderTargetViewParamsInternal::selectChannel( value, viewParams._channel ) * exposureScale, viewParams );
                        shown              = float4{ gray, gray, gray, 1.0f };
                    }
                    else
                    {
                        shown = float4{ RenderTargetViewParamsInternal::applyFixedRange( value._x * exposureScale, viewParams ),
                                        RenderTargetViewParamsInternal::applyFixedRange( value._y * exposureScale, viewParams ),
                                        RenderTargetViewParamsInternal::applyFixedRange( value._z * exposureScale, viewParams ), value._w };
                    }
                    pOut[0] = RenderTargetViewParamsInternal::toUnorm8( shown._x );
                    pOut[1] = RenderTargetViewParamsInternal::toUnorm8( shown._y );
                    pOut[2] = RenderTargetViewParamsInternal::toUnorm8( shown._z );
                    pOut[3] = RenderTargetViewParamsInternal::kMaxByte; // 알파는 미리보기를 비치게 하지 않는다 — 알파는 A 채널로 본다
                    pOut += 4;
                }
            }
        };
        TaskSubsystem::parallelFor( pTasks, layout._height, ParallelSchedule::byCost(), convertRows );
        return true;
    }

    bool RenderTargetViewParams::mapPreviewToTexel( const float2& localPosition, const float2& drawSize, uint32 width, uint32 height, int2& outTexel )
    {
        const bool bInvalidPreviewSize = width == 0 || height == 0 || drawSize._x <= 0.0f || drawSize._y <= 0.0f;
        if ( bInvalidPreviewSize )
            return false;
        const bool bOutsidePreview = localPosition._x < 0.0f || localPosition._y < 0.0f || localPosition._x >= drawSize._x || localPosition._y >= drawSize._y;
        if ( bOutsidePreview )
            return false;
        const int32 texelX = static_cast<int32>( localPosition._x / drawSize._x * static_cast<float32>( width ) );
        const int32 texelY = static_cast<int32>( localPosition._y / drawSize._y * static_cast<float32>( height ) );
        outTexel           = int2{ MathUtil::min( texelX, static_cast<int32>( width ) - 1 ), MathUtil::min( texelY, static_cast<int32>( height ) - 1 ) };
        return true;
    }

    const utf8* RenderTargetViewParams::getChannelLabel( RenderTargetChannel channel )
    {
        static constexpr auto kArrChannelLabel = EnumArray<RenderTargetChannel, const utf8*>::makeKeyed( {
            { RenderTargetChannel::RGBA, "RGBA"},
            {  RenderTargetChannel::Red,    "R"},
            {RenderTargetChannel::Green,    "G"},
            { RenderTargetChannel::Blue,    "B"},
            {RenderTargetChannel::Alpha,    "A"},
        } );
        return channel < RenderTargetChannel::Count ? kArrChannelLabel[channel] : "";
    }
} // namespace sw::editor
