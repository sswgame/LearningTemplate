#include "pch.h"

#include "Engine/Rendering/Graphics/Mesh/MeshImpostor.h"

#include "Core/File/PathUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Asset/BakeStepList.h"
#include "Engine/Data/Asset/Cook/AssetCompanionRule.h"
#include "Engine/Data/Asset/Image/DDSFormat.h"
#include "Engine/Data/Asset/Image/ImageFileWriter.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Material/MaterialStandardProperty.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"

#include "shared/surface/impostor_math.hlsli"

namespace sw
{
    namespace
    {
        /**
         * @struct MeshImpostorInternal
         * @brief 임포스터 굽기(CPU 래스터 · 빈 텍셀 채우기 · 밉)와 아틀라스 파일 경로의 도우미입니다.
         */
        struct MeshImpostorInternal
        {
            /** @brief 텍셀 하나의 바이트 수(RGBA8)입니다. */
            static constexpr uint32 kTexelBytes = 4;
            /** @brief 빈 텍셀을 이웃 표면 색으로 채우는 횟수입니다(밉 · 쌍선형이 끌어오는 거리만큼). */
            static constexpr uint32 kPaddingPassCount = 4;
            /** @brief 덮인 텍셀의 알파 바이트입니다. */
            static constexpr uint8 kCoveredAlpha = 255u;
            /** @brief 이보다 작은 화면 넓이의 삼각형은 프레임에 그리지 않는다(옆에서 본 면). */
            static constexpr float32 kMinTriangleArea = 1.0e-12f;
            /** @brief 밉을 줄일 때 빈 텍셀에도 주는 무게입니다 — 다 빈 칸의 색이 끊기지 않게. */
            static constexpr float32 kEmptyTexelWeight = 1.0e-3f;
            /** @brief 2 × 2 평균의 무게입니다. */
            static constexpr float32 kBoxAverage = 0.25f;

            /** @brief 래스터 한 텍셀의 값(굽는 동안만)입니다. */
            struct Texel
            {
                float4  _albedo{}; ///< 선형 rgb · 덮임 a(채운 빈 텍셀은 아주 작은 양수 — `padEmptyTexels`)
                float3  _normal{};
                float32 _depth{ 0.0f }; ///< 카메라 쪽 높이(+ 가 가깝다). 깊이 시험이 큰 값을 남긴다
                uint8   _bCovered{ SW_FALSE };
            };

            /** @brief sRGB 텍셀을 반복(wrap) 최근접으로 읽어 선형 색으로 냅니다. 텍스처가 없으면 흰색이다. */
            static float4 sampleSurface( const MeshImpostor::Surface& surface, float32 u, float32 v )
            {
                const bool bNoTexture = surface._listTexel.empty() || surface._width == 0 || surface._height == 0;
                if ( bNoTexture )
                    return float4{ 1.0f, 1.0f, 1.0f, 1.0f };
                const float32 wrappedU = u - MathUtil::floor( u );
                const float32 wrappedV = v - MathUtil::floor( v );
                const uint32  x        = MathUtil::min( static_cast<uint32>( wrappedU * static_cast<float32>( surface._width ) ), surface._width - 1u );
                const uint32  y        = MathUtil::min( static_cast<uint32>( wrappedV * static_cast<float32>( surface._height ) ), surface._height - 1u );
                const uint8*  pTexel   = surface._listTexel.data() + ( static_cast<size_t>( y ) * surface._width + x ) * kTexelBytes;
                const Color   linear   = Color::fromBytes( pTexel[0], pTexel[1], pTexel[2], pTexel[3] ).toLinear();
                return float4{ linear._r, linear._g, linear._b, linear._a };
            }

            /**
             * @brief 삼각형마다(첫 인덱스 / 3) 그 삼각형이 든 구간 번호를 한 번에 짓습니다. 구간이 겹치면 앞 구간이 이기고, 어느 구간에도 안 들면 0 입니다.
             * @details 프레임 · 삼각형마다 구간 목록을 훑지 않는다(프레임 수 x 삼각형 수 x 구간 수 가 삼각형 수 + 구간 크기 합이 된다).
             */
            static vector<uint32> makeTriangleSurfaceIndices( const vector<MeshSection>& listSection, size_t indexCount )
            {
                vector<uint32> listTriangleSurface( indexCount / 3, 0u );
                for ( size_t sectionIndex = listSection.size(); sectionIndex-- > 0; )
                {
                    const MeshSection& section = listSection[sectionIndex];
                    const uint64       end     = MathUtil::min<uint64>( static_cast<uint64>( section._firstIndex ) + section._indexCount, indexCount );
                    // 삼각형의 첫 인덱스는 3 의 배수다 — 구간 시작이 3 의 배수가 아니면 다음 배수부터 센다.
                    for ( uint64 first = ( static_cast<uint64>( section._firstIndex ) + 2 ) / 3 * 3; first < end && first / 3 < listTriangleSurface.size(); first += 3 )
                    {
                        listTriangleSurface[static_cast<size_t>( first / 3 )] = static_cast<uint32>( sectionIndex );
                    }
                }
                return listTriangleSurface;
            }

            /**
             * @brief 프레임 하나를 굽습니다. 삼각형마다 프레임 그림 면에 직교로 투영하고 텍셀 중심의 무게 중심 좌표로 깊이 · 알베도 · 노멀을 고른다(양면 — 뒷면의 노멀은 뒤집는다).
             */
            static void rasterizeFrame( const MeshAssetData& data, const vector<MeshImpostor::Surface>& listSurface, const vector<uint32>& listTriangleSurface, const MeshImpostor& impostor, const float3& direction,
                                        vector<Texel>& inoutListTexel )
            {
                float3 right{};
                float3 up{};
                MeshImpostor::makeFrameBasis( direction, right, up );
                const uint32  resolution = impostor._frameResolution;
                const float32 scale      = static_cast<float32>( resolution ) * 0.5f;
                const float32 inverseR   = 1.0f / impostor._radius;
                for ( size_t triangle = 0; triangle + 2 < data._listIndex.size(); triangle += 3 )
                {
                    const MeshImpostor::Surface& surface = listSurface[listTriangleSurface[triangle / 3]];
                    const MeshVertex*            arrVertex[3];
                    float32                      arrX[3];
                    float32                      arrY[3];
                    float32                      arrZ[3];
                    for ( uint32 corner = 0; corner < 3; ++corner )
                    {
                        arrVertex[corner]   = &data._listVertex[data._listIndex[triangle + corner]];
                        const float3 offset = arrVertex[corner]->getPosition() - impostor._center;
                        // 픽셀 (x, y) 의 중심은 sx = (x + 0.5) / 해상도 × 2 - 1, sy = 1 - (y + 0.5) / 해상도 × 2 다(`makeFrameBasis`).
                        arrX[corner] = ( offset.dot( right ) * inverseR + 1.0f ) * scale;
                        arrY[corner] = ( 1.0f - offset.dot( up ) * inverseR ) * scale;
                        arrZ[corner] = offset.dot( direction ) * inverseR;
                    }
                    const float32 area = ( arrX[1] - arrX[0] ) * ( arrY[2] - arrY[0] ) - ( arrX[2] - arrX[0] ) * ( arrY[1] - arrY[0] );
                    if ( MathUtil::abs( area ) < kMinTriangleArea )
                        continue;
                    // 앞면은 시계 방향 감김이다(`RenderState` 기본, 왼손 좌표라 (p1 - p0) × (p2 - p0) 이 앞쪽). 프레임에서 뒷면이면 노멀을 뒤집는다 — 양면 머티리얼이
                    // SV_IsFrontFace 로 뒤집는 규칙과 같다. 정점 노멀 쪽으로 뒤집으면 바깥을 보게 다듬은 잎 노멀이 늘 빛을 받아 메시 LOD 보다 밝아진다.
                    const float3  corner0     = arrVertex[0]->getPosition();
                    const bool    bBackFace   = ( arrVertex[1]->getPosition() - corner0 ).cross( arrVertex[2]->getPosition() - corner0 ).dot( direction ) < 0.0f;
                    const float32 inverseArea = 1.0f / area;
                    const int32   lastPixel   = static_cast<int32>( resolution ) - 1;
                    const int32   minX        = MathUtil::max( 0, GridTopology::floorToCoordinate( MathUtil::min( arrX[0], MathUtil::min( arrX[1], arrX[2] ) ) ) );
                    const int32   maxX        = MathUtil::min( lastPixel, GridTopology::floorToCoordinate( MathUtil::max( arrX[0], MathUtil::max( arrX[1], arrX[2] ) ) ) );
                    const int32   minY        = MathUtil::max( 0, GridTopology::floorToCoordinate( MathUtil::min( arrY[0], MathUtil::min( arrY[1], arrY[2] ) ) ) );
                    const int32   maxY        = MathUtil::min( lastPixel, GridTopology::floorToCoordinate( MathUtil::max( arrY[0], MathUtil::max( arrY[1], arrY[2] ) ) ) );
                    for ( int32 y = minY; y <= maxY; ++y )
                    {
                        for ( int32 x = minX; x <= maxX; ++x )
                        {
                            const float32 pixelX = static_cast<float32>( x ) + 0.5f;
                            const float32 pixelY = static_cast<float32>( y ) + 0.5f;
                            // 감김 방향과 상관없이 넓이로 나눈 무게라 셋 다 0 이상이면 안이다.
                            const float32 w0               = ( ( arrX[1] - pixelX ) * ( arrY[2] - pixelY ) - ( arrX[2] - pixelX ) * ( arrY[1] - pixelY ) ) * inverseArea;
                            const float32 w1               = ( ( arrX[2] - pixelX ) * ( arrY[0] - pixelY ) - ( arrX[0] - pixelX ) * ( arrY[2] - pixelY ) ) * inverseArea;
                            const float32 w2               = 1.0f - w0 - w1;
                            const bool    bOutsideTriangle = w0 < 0.0f || w1 < 0.0f || w2 < 0.0f;
                            if ( bOutsideTriangle )
                                continue;
                            Texel&        texel = inoutListTexel[static_cast<size_t>( y ) * resolution + static_cast<size_t>( x )];
                            const float32 depth = arrZ[0] * w0 + arrZ[1] * w1 + arrZ[2] * w2;
                            if ( texel._bCovered == SW_TRUE && depth <= texel._depth )
                                continue;
                            const MeshVertex& v0      = *arrVertex[0];
                            const MeshVertex& v1      = *arrVertex[1];
                            const MeshVertex& v2      = *arrVertex[2];
                            const float2      uv      = v0.getUV() * w0 + v1.getUV() * w1 + v2.getUV() * w2;
                            const float4      texture = sampleSurface( surface, uv._x, uv._y );
                            float4            color   = float4{ v0._arrColor[0] * w0 + v1._arrColor[0] * w1 + v2._arrColor[0] * w2, v0._arrColor[1] * w0 + v1._arrColor[1] * w1 + v2._arrColor[1] * w2,
                                                                v0._arrColor[2] * w0 + v1._arrColor[2] * w1 + v2._arrColor[2] * w2, v0._arrColor[3] * w0 + v1._arrColor[3] * w1 + v2._arrColor[3] * w2 };
                            color                     = float4{ color._x * texture._x * surface._baseColor._x, color._y * texture._y * surface._baseColor._y, color._z * texture._z * surface._baseColor._z,
                                                                color._w * texture._w * surface._baseColor._w };
                            if ( surface._alphaCutoff > 0.0f && color._w < surface._alphaCutoff )
                                continue;
                            float3 normal = ( v0.getNormal() * w0 + v1.getNormal() * w1 + v2.getNormal() * w2 ).normalizedOr( direction, MathUtil::kEpsilon );
                            if ( bBackFace )
                                normal = normal * -1.0f;
                            texel._albedo   = float4{ color._x, color._y, color._z, 1.0f };
                            texel._normal   = normal;
                            texel._depth    = depth;
                            texel._bCovered = SW_TRUE;
                        }
                    }
                }
            }

            /** @brief 프레임 하나의 텍셀을 아틀라스 칸에 씁니다. 빈 텍셀은 덮임 0 이고 rgb 는 이웃 표면 값(`padEmptyTexels`)이다. */
            static void storeFrame( const vector<Texel>& listTexel, uint32 resolution, uint32 frameX, uint32 frameY, MeshImpostor::Atlas& inoutAtlas )
            {
                for ( uint32 y = 0; y < resolution; ++y )
                {
                    for ( uint32 x = 0; x < resolution; ++x )
                    {
                        const Texel& texel   = listTexel[static_cast<size_t>( y ) * resolution + x];
                        const size_t offset  = ( ( static_cast<size_t>( frameY ) * resolution + y ) * inoutAtlas._size + static_cast<size_t>( frameX ) * resolution + x ) * kTexelBytes;
                        const Color  srgb    = Color{ texel._albedo._x, texel._albedo._y, texel._albedo._z, 1.0f }.toSRGB();
                        uint8*       pAlbedo = inoutAtlas._listAlbedo.data() + offset;
                        uint8*       pNormal = inoutAtlas._listNormalDepth.data() + offset;
                        pAlbedo[0]           = unorm8::fromFloat( srgb._r ).getRaw();
                        pAlbedo[1]           = unorm8::fromFloat( srgb._g ).getRaw();
                        pAlbedo[2]           = unorm8::fromFloat( srgb._b ).getRaw();
                        pAlbedo[3]           = texel._bCovered == SW_TRUE ? kCoveredAlpha : 0u;
                        pNormal[0]           = unorm8::fromFloat( texel._normal._x * 0.5f + 0.5f ).getRaw();
                        pNormal[1]           = unorm8::fromFloat( texel._normal._y * 0.5f + 0.5f ).getRaw();
                        pNormal[2]           = unorm8::fromFloat( texel._normal._z * 0.5f + 0.5f ).getRaw();
                        pNormal[3]           = unorm8::fromFloat( shadermath::ImpostorMath::encodeDepth( texel._depth ) ).getRaw(); // 카메라 쪽 구 끝 0 · 먼 끝 1
                    }
                }
            }

            /** @brief 빈 텍셀에 둘레 표면 텍셀의 평균 알베도 · 노멀을 넣습니다(덮임은 그대로 0). 한 번에 한 텍셀씩 번진다. */
            static void padEmptyTexels( vector<Texel>& inoutListTexel, uint32 resolution )
            {
                for ( uint32 pass = 0; pass < kPaddingPassCount; ++pass )
                {
                    const vector<Texel> listSource = inoutListTexel;
                    vector<uint8>       listFilled( listSource.size(), SW_FALSE );
                    for ( size_t index = 0; index < listSource.size(); ++index )
                    {
                        listFilled[index] = ( listSource[index]._bCovered == SW_TRUE || listSource[index]._albedo._w > 0.0f ) ? SW_TRUE : SW_FALSE;
                    }
                    for ( uint32 y = 0; y < resolution; ++y )
                    {
                        for ( uint32 x = 0; x < resolution; ++x )
                        {
                            const size_t index = static_cast<size_t>( y ) * resolution + x;
                            if ( listFilled[index] == SW_TRUE )
                                continue;
                            float4  albedoSum{};
                            float3  normalSum{};
                            float32 count = 0.0f;
                            for ( int32 offsetY = -1; offsetY <= 1; ++offsetY )
                            {
                                for ( int32 offsetX = -1; offsetX <= 1; ++offsetX )
                                {
                                    const int32 nx            = static_cast<int32>( x ) + offsetX;
                                    const int32 ny            = static_cast<int32>( y ) + offsetY;
                                    const bool  bOutsideFrame = nx < 0 || ny < 0 || nx >= static_cast<int32>( resolution ) || ny >= static_cast<int32>( resolution );
                                    if ( bOutsideFrame )
                                        continue;
                                    const size_t neighbor = static_cast<size_t>( ny ) * resolution + static_cast<size_t>( nx );
                                    if ( listFilled[neighbor] == SW_FALSE )
                                        continue;
                                    albedoSum = albedoSum + float4{ listSource[neighbor]._albedo._x, listSource[neighbor]._albedo._y, listSource[neighbor]._albedo._z, 0.0f };
                                    normalSum = normalSum + listSource[neighbor]._normal;
                                    count += 1.0f;
                                }
                            }
                            if ( count <= 0.0f )
                                continue;
                            // 채운 텍셀은 알베도 w 를 작은 양수로 둬 다음 회차의 원본이 된다(덮임 `_bCovered` 는 거짓 그대로).
                            inoutListTexel[index]._albedo = float4{ albedoSum._x / count, albedoSum._y / count, albedoSum._z / count, kEmptyTexelWeight };
                            inoutListTexel[index]._normal = normalSum.normalizedOr( float3{ 0.0f, 1.0f, 0.0f }, MathUtil::kEpsilon );
                        }
                    }
                }
            }

            /**
             * @brief 아틀라스 밉 하나를 아래 밉에서 2 × 2 평균으로 만듭니다. 알베도는 선형에서 덮임 무게로, 노멀(× 0.5 + 0.5 라 평균이 곧 벡터 평균) · 덮임 · 깊이는 그대로 평균한다.
             * @details 2 × 2 는 늘 같은 프레임 안이다(프레임 한 변이 2 의 거듭제곱이고 `kMinMipFrameResolution` 에서 멈춘다).
             */
            static void downsample( const vector<uint8>& listSource, uint32 sourceSize, bool bAlbedo, vector<uint8>& outListMip )
            {
                const uint32 size = sourceSize / 2u;
                outListMip.assign( static_cast<size_t>( size ) * size * kTexelBytes, 0u );
                for ( uint32 y = 0; y < size; ++y )
                {
                    for ( uint32 x = 0; x < size; ++x )
                    {
                        float32 arrSum[kTexelBytes]{};
                        float32 weightSum = 0.0f;
                        for ( uint32 corner = 0; corner < 4; ++corner )
                        {
                            const size_t source = ( ( static_cast<size_t>( y ) * 2u + ( corner >> 1u ) ) * sourceSize + static_cast<size_t>( x ) * 2u + ( corner & 1u ) ) * kTexelBytes;
                            const uint8* pTexel = listSource.data() + source;
                            if ( bAlbedo )
                            {
                                const Color   linear = Color::fromBytes( pTexel[0], pTexel[1], pTexel[2], pTexel[3] ).toLinear();
                                const float32 weight = unorm8::fromRaw( pTexel[3] ).toFloat() + kEmptyTexelWeight;
                                arrSum[0] += linear._r * weight;
                                arrSum[1] += linear._g * weight;
                                arrSum[2] += linear._b * weight;
                                arrSum[3] += unorm8::fromRaw( pTexel[3] ).toFloat();
                                weightSum += weight;
                            }
                            else
                            {
                                for ( uint32 channel = 0; channel < kTexelBytes; ++channel )
                                {
                                    arrSum[channel] += unorm8::fromRaw( pTexel[channel] ).toFloat();
                                }
                            }
                        }
                        uint8* pOut = outListMip.data() + ( static_cast<size_t>( y ) * size + x ) * kTexelBytes;
                        if ( bAlbedo )
                        {
                            const Color srgb = Color{ arrSum[0] / weightSum, arrSum[1] / weightSum, arrSum[2] / weightSum, 1.0f }.toSRGB();
                            pOut[0]          = unorm8::fromFloat( srgb._r ).getRaw();
                            pOut[1]          = unorm8::fromFloat( srgb._g ).getRaw();
                            pOut[2]          = unorm8::fromFloat( srgb._b ).getRaw();
                            pOut[3]          = unorm8::fromFloat( arrSum[3] * kBoxAverage ).getRaw();
                            continue;
                        }
                        // 노멀은 정규화하지 않는다. 짧아진 길이가 잎 노멀의 갈림이고 impostor.hlsl 이 그 길이로 확산을 줄인다(Toksvig 2004 의 평균 노멀 길이).
                        for ( uint32 channel = 0; channel < kTexelBytes; ++channel )
                        {
                            pOut[channel] = unorm8::fromFloat( arrSum[channel] * kBoxAverage ).getRaw();
                        }
                    }
                }
            }

            /** @brief 밉 사슬(`MeshImpostor::makeAtlasMipChain`)을 이어 붙여 DDS 하나로 씁니다. */
            [[nodiscard]] static bool writeMipChain( const AbsolutePath& path, const vector<vector<uint8>>& listMip, uint32 size, bool bAlbedo )
            {
                vector<uint8> payload;
                for ( const vector<uint8>& level : listMip )
                {
                    payload.insert( payload.end(), level.begin(), level.end() );
                }
                return ImageFileWriter::writeDDS( path, payload, size, size, static_cast<uint32>( listMip.size() ), bAlbedo ? DDSFormat::kDXGIFormatR8G8B8A8UnormSRGB : DDSFormat::kDXGIFormatR8G8B8A8Unorm );
            }

            /** @brief 메시 경로의 옆 폴더 안 `<이름><접미사>` 경로입니다(`ModelImporter::makeImportedSideFolder` 와 같은 폴더). */
            static string makeSidePath( string_view meshPath, string_view suffix )
            {
                const string                             folder{ PathUtil::removeExtension( meshPath ) };
                const string                             stem{ PathUtil::removeExtension( PathUtil::getFileNamePart( meshPath ) ) };
                StringBuilder<constant::buffer::kMax512> path;
                path.appendFormat( "%#/%#%#", folder, stem, suffix );
                return path.toString();
            }

            /** @brief `.mesh` 의 아틀라스 한 장을 내는 곁 파일 규칙입니다. 규칙 하나가 파일 하나라 두 장은 두 규칙이다. 식생이 이 이름으로 텍스처를 걸어 참조 칸이 없다. */
            template <bool bAlbedo>
            static string makeAtlasCompanion( string_view assetID )
            {
                if ( StringUtil::endsWith( assetID, MeshAssetFormat::kExtension, TextCase::IgnoreCase ) == false )
                    return {};
                return bAlbedo ? MeshImpostor::makeAlbedoPath( assetID ) : MeshImpostor::makeNormalDepthPath( assetID );
            }
        };
    } // namespace

    bool MeshImpostor::isValid() const
    {
        const bool bFrames     = kMinFramesPerAxis <= _framesPerAxis && _framesPerAxis <= kMaxFramesPerAxis && _framesPerAxis % 2u == 0u;
        const bool bResolution = kMinFrameResolution <= _frameResolution && _frameResolution <= kMaxFrameResolution && MathUtil::isPowerOfTwo( _frameResolution );
        return bFrames && bResolution && getAtlasSize() <= kMaxAtlasSize && MathUtil::isFinite( _radius ) && _radius > 0.0f;
    }

    uint32 MeshImpostor::getMipCount() const
    {
        uint32 mipCount   = 1;
        uint32 resolution = _frameResolution;
        while ( resolution > kMinMipFrameResolution )
        {
            resolution /= 2u;
            ++mipCount;
        }
        return mipCount;
    }

    float2 MeshImpostor::encodeHemisphereOctahedral( const float3& direction )
    {
        const shadermath::ImpostorUV uv = shadermath::ImpostorMath::encodeHemisphereOctahedral( direction._x, direction._y, direction._z );
        return float2{ uv._u, uv._v };
    }

    float3 MeshImpostor::decodeHemisphereOctahedral( const float2& uv )
    {
        const shadermath::ImpostorDirection direction = shadermath::ImpostorMath::decodeHemisphereOctahedral( uv._x, uv._y );
        return float3{ direction._x, direction._y, direction._z };
    }

    void MeshImpostor::makeFrameBasis( const float3& direction, float3& outRight, float3& outUp )
    {
        const shadermath::ImpostorBasis basis = shadermath::ImpostorMath::makeFrameBasis( direction._x, direction._y, direction._z );
        outRight                              = float3{ basis._rightX, 0.0f, basis._rightZ };
        outUp                                 = float3{ basis._upX, basis._upY, basis._upZ };
    }

    float3 MeshImpostor::computeFrameDirection( uint32 frameX, uint32 frameY ) const
    {
        const float32 last = static_cast<float32>( _framesPerAxis - 1u );
        return decodeHemisphereOctahedral( float2{ static_cast<float32>( frameX ) / last, static_cast<float32>( frameY ) / last } );
    }

    MeshImpostor::FrameBlend MeshImpostor::selectFrames( const float3& localViewDirection ) const
    {
        const shadermath::ImpostorBlend blend = shadermath::ImpostorMath::selectFrames( localViewDirection._x, localViewDirection._y, localViewDirection._z, static_cast<float32>( _framesPerAxis ) );
        return FrameBlend{
            {blend._x0, blend._x1, blend._x2},
            {blend._y0, blend._y1, blend._y2},
            {blend._w0, blend._w1, blend._w2}
        };
    }

    bool MeshImpostor::bake( const BakeStepKey<MeshImpostor>& /*key*/, const MeshAssetData& data, const vector<Surface>& listSurface, uint32 framesPerAxis, uint32 frameResolution, MeshImpostor& outImpostor,
                             Atlas& outAtlas )
    {
        using Internal                    = MeshImpostorInternal;
        outImpostor                       = MeshImpostor{};
        outAtlas                          = Atlas{};
        const size_t expectedSurfaceCount = data._listSection.empty() ? 1u : data._listSection.size();
        const bool   bNoGeometry          = data._listVertex.empty() || data._listIndex.empty();
        if ( bNoGeometry || listSurface.size() != expectedSurfaceCount )
        {
            SW_LOG_ERROR_ID( "MeshImpostor.BakeInput", "Impostor bake needs vertices, indices and one surface per section (%# surfaces for %# sections)", static_cast<uint32>( listSurface.size() ),
                             static_cast<uint32>( data._listSection.size() ) );
            return false;
        }
        // 경계 구는 메시와 같은 정의다(`MeshBounds` — 상자 중심과 그 중심에서 가장 먼 정점).
        const MeshBounds bounds = MeshBounds::compute( data._listVertex );
        MeshImpostor     impostor{};
        impostor._framesPerAxis   = framesPerAxis;
        impostor._frameResolution = frameResolution;
        impostor._center          = bounds._center;
        impostor._radius          = bounds._radius;
        if ( impostor.isValid() == false )
        {
            SW_LOG_ERROR_ID( "MeshImpostor.BakeSettings", "Impostor bake settings are out of range: %# frames per axis (even, %#..%#), %# px frames (power of two, %#..%#), atlas at most %# px, radius %#",
                             framesPerAxis, kMinFramesPerAxis, kMaxFramesPerAxis, frameResolution, kMinFrameResolution, kMaxFrameResolution, kMaxAtlasSize, impostor._radius );
            return false;
        }
        outAtlas._size = impostor.getAtlasSize();
        outAtlas._listAlbedo.assign( static_cast<size_t>( outAtlas._size ) * outAtlas._size * Internal::kTexelBytes, 0u );
        outAtlas._listNormalDepth.assign( outAtlas._listAlbedo.size(), 0u );
        const vector<uint32>    listTriangleSurface = Internal::makeTriangleSurfaceIndices( data._listSection, data._listIndex.size() );
        vector<Internal::Texel> listTexel;
        for ( uint32 frameY = 0; frameY < framesPerAxis; ++frameY )
        {
            for ( uint32 frameX = 0; frameX < framesPerAxis; ++frameX )
            {
                listTexel.assign( static_cast<size_t>( frameResolution ) * frameResolution, Internal::Texel{} );
                Internal::rasterizeFrame( data, listSurface, listTriangleSurface, impostor, impostor.computeFrameDirection( frameX, frameY ), listTexel );
                Internal::padEmptyTexels( listTexel, frameResolution );
                Internal::storeFrame( listTexel, frameResolution, frameX, frameY, outAtlas );
            }
        }
        outImpostor = impostor;
        return true;
    }

    bool MeshImpostor::writeAtlasTextures( const Atlas& atlas, const AbsolutePath& albedoPath, const AbsolutePath& normalDepthPath ) const
    {
        using Internal                         = MeshImpostorInternal;
        const vector<vector<uint8>> listAlbedo = makeAtlasMipChain( atlas, true );
        const vector<vector<uint8>> listNormal = makeAtlasMipChain( atlas, false );
        if ( listAlbedo.empty() || listNormal.empty() )
            return false;
        return Internal::writeMipChain( albedoPath, listAlbedo, atlas._size, true ) && Internal::writeMipChain( normalDepthPath, listNormal, atlas._size, false );
    }

    vector<vector<uint8>> MeshImpostor::makeAtlasMipChain( const Atlas& atlas, const bool bAlbedo ) const
    {
        vector<vector<uint8>> listMip;
        if ( isValid() == false || atlas._size != getAtlasSize() )
            return listMip;
        const uint32 mipCount = getMipCount();
        listMip.reserve( mipCount );
        listMip.push_back( bAlbedo ? atlas._listAlbedo : atlas._listNormalDepth );
        uint32 levelSize = atlas._size;
        for ( uint32 mip = 1; mip < mipCount; ++mip )
        {
            vector<uint8> listNext;
            MeshImpostorInternal::downsample( listMip.back(), levelSize, bAlbedo, listNext );
            levelSize /= 2u;
            listMip.push_back( std::move( listNext ) );
        }
        return listMip;
    }

    string MeshImpostor::makeAlbedoPath( string_view meshPath )
    {
        return MeshImpostorInternal::makeSidePath( meshPath, ".impostor_albedo.dds" );
    }

    string MeshImpostor::makeNormalDepthPath( string_view meshPath )
    {
        return MeshImpostorInternal::makeSidePath( meshPath, ".impostor_normal.dds" );
    }

    shared_ptr<Mesh> MeshImpostor::createCard() const
    {
        constexpr float32 arrCorner[4][3] = {
            {-1.0f, -1.0f, -1.0f},
            { 1.0f, -1.0f,  1.0f},
            { 1.0f,  1.0f, -1.0f},
            {-1.0f,  1.0f,  1.0f}
        };
        vector<MeshVertex> listVertex( 4 );
        for ( uint32 corner = 0; corner < 4; ++corner )
        {
            const float3 offset{ arrCorner[corner][0], arrCorner[corner][1], arrCorner[corner][2] };
            listVertex[corner] = MeshVertex::make( _center + offset * _radius, float3{ 0.0f, 0.0f, 1.0f }, float2{ offset._x * 0.5f + 0.5f, 0.5f - offset._y * 0.5f } );
        }
        shared_ptr<Mesh> card = Mesh::create( MeshCPUAccess::Keep );
        return card->setGeometry( std::move( listVertex ), vector<uint32>{ 0, 1, 2, 0, 2, 3 } ) ? card : nullptr;
    }

    void MeshImpostor::applyMaterialParameters( MaterialInstance& material, string_view meshPath, const float4& linearTint ) const
    {
        material.setVectorParameter( kMaterialStandardProperties._tint.makeName(), linearTint );
        material.setVectorParameter( hashed_string( "_impostorSphere" ), float4{ _center._x, _center._y, _center._z, _radius } );
        material.setVectorParameter( hashed_string( "_impostorGrid" ),
                                     float4{ static_cast<float32>( _framesPerAxis ), MathUtil::log2( static_cast<float32>( _frameResolution ) ), 0.0f, 0.0f } );
        material.setTextureParameter( kMaterialStandardProperties._albedoMap.makeName(), makeAlbedoPath( meshPath ) );
        material.setTextureParameter( kMaterialStandardProperties._normalMap.makeName(), makeNormalDepthPath( meshPath ) );
    }

    bool MeshImpostor::selectByScreenSize( bool bShowingImpostor, float32 screenSize, float32 threshold, float32 hysteresis )
    {
        if ( threshold <= 0.0f )
            return false;
        if ( screenSize <= 0.0f )
            return bShowingImpostor;
        return screenSize < ( bShowingImpostor ? threshold * ( 1.0f + hysteresis ) : threshold );
    }

    SW_STATIC_REGISTRATION( AssetCompanionRule, MeshImpostorAlbedo, "MeshImpostorAlbedo", &MeshImpostorInternal::makeAtlasCompanion<true> );
    SW_STATIC_REGISTRATION( AssetCompanionRule, MeshImpostorNormalDepth, "MeshImpostorNormalDepth", &MeshImpostorInternal::makeAtlasCompanion<false> );
} // namespace sw
