#include "pch.h"

#include "Engine/Rendering/Graphics/Lighting/ReflectionProbeFaceSet.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    namespace
    {
        struct ReflectionProbeFaceSetInternal
        {
            /// @brief 거칠기 단계 수 — 0(거울) · 0.2 · 0.4 · 0.6 · 0.8 · 1(언리얼 반사 캡처의 밉 수와 비슷하다). 셰이더는 데이터의 단계 수를 읽는다.
            static constexpr uint32 kLevelCount = 6;

            /** @brief 면 여섯의 보는 방향 — +X −X +Y −Y +Z −Z 순. 접기는 이 순서가 아니라 면마다 든 `_forward` · `_viewProj` 를 읽는다. */
            static constexpr float3 kArrFaceForward[ReflectionProbeAsset::kFaceCount] = {
                float3{ 1.0f,  0.0f,  0.0f},
                float3{-1.0f,  0.0f,  0.0f},
                float3{ 0.0f,  1.0f,  0.0f},
                float3{ 0.0f, -1.0f,  0.0f},
                float3{ 0.0f,  0.0f,  1.0f},
                float3{ 0.0f,  0.0f, -1.0f},
            };

            /** @brief IEEE 반정밀도 하나를 float32 로 폅니다(RGBA16F 첨부 읽기). 무한대 · NaN 은 가장 큰 값으로 — 거르기가 NaN 을 퍼뜨리지 않게(`half::toFiniteFloat`). */
            static float32 decodeHalf( uint16 bits ) { return half::fromBits( bits ).toFiniteFloat(); }
        };
    } // namespace

    ReflectionProbeFaceSet ReflectionProbeFaceSet::make( const float3& capturePosition, uint32 faceSize, uint32 resolution, uint32 sampleCount, uint32 mipCount )
    {
        ReflectionProbeFaceSet faceSet;
        faceSet._capturePosition  = capturePosition;
        faceSet._resolution       = resolution;
        faceSet._sampleCount      = sampleCount;
        faceSet._mipCount         = mipCount;
        const float4x4 projection = float4x4::makePerspectiveFieldOfView( MathUtil::kHalfPi, 1.0f, kCaptureNearPlane, kCaptureFarPlane );
        for ( uint32 faceIndex = 0; faceIndex < ReflectionProbeAsset::kFaceCount; ++faceIndex )
        {
            ReflectionProbeFaceCapture& face = faceSet._arrFace[faceIndex];
            face._forward                    = ReflectionProbeFaceSetInternal::kArrFaceForward[faceIndex];
            // 위 · 아래를 보는 면은 위 벡터와 나란하다 - `makeLookAt` 이 다른 위 방향으로 다시 잡는다. 접기는 이 행렬을 그대로 읽으므로 어느 쪽이 위든 맞는다.
            face._viewProj = float4x4::makeLookAt( capturePosition, capturePosition + face._forward, float3::Up ) * projection;
            face._size     = faceSize;
        }
        return faceSet;
    }

    expected<void> ReflectionProbeFaceSet::makeProbeData( ReflectionProbeAsset& outData ) const
    {
        using Internal = ReflectionProbeFaceSetInternal;
        outData.clear();
        ReflectionProbeFace arrFace[ReflectionProbeAsset::kFaceCount];
        for ( uint32 faceIndex = 0; faceIndex < ReflectionProbeAsset::kFaceCount; ++faceIndex )
        {
            const ReflectionProbeFaceCapture& source = _arrFace[faceIndex];
            ReflectionProbeFace&              face   = arrFace[faceIndex];
            const size_t                      size   = source._size;
            face._size                               = source._size;
            face._viewProj                           = source._viewProj;
            face._forward                            = source._forward;
            uint16       arrHalf[4]{};
            const size_t pixelBytes = sizeof( arrHalf );
            const bool   bFaceFits  = size * pixelBytes <= source._rowBytes && size * source._rowBytes <= source._bytes.size();
            if ( bFaceFits == false )
                return unexpected( Error{ ErrorType::InvalidArgument, "a captured face is shorter than its layout" } );
            face._listPixel.resize( size * size );
            for ( size_t row = 0; row < size; ++row )
            {
                for ( size_t column = 0; column < size; ++column )
                {
                    Memory::copy( arrHalf, source._bytes.data() + row * source._rowBytes + column * pixelBytes, pixelBytes );
                    face._listPixel[row * size + column] = float3{ Internal::decodeHalf( arrHalf[0] ), Internal::decodeHalf( arrHalf[1] ), Internal::decodeHalf( arrHalf[2] ) };
                }
            }
        }
        return ReflectionProbeAsset::makeFromFaces( _capturePosition, arrFace, _resolution, Internal::kLevelCount, _sampleCount, _mipCount, outData );
    }
} // namespace sw
