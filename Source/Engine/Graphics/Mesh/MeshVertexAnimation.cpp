#include "pch.h"

#include "Engine/Graphics/Mesh/MeshVertexAnimation.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetTypeRegistrar.h"
#include "Engine/Graphics/Mesh/MeshAssetFormat.h"

namespace sw
{
    namespace
    {
        struct MeshVertexAnimationInternal
        {
            /** @brief 쿠킹본 매직, 헤더 크기, 플래그입니다. */
            static constexpr size_t kHeaderSize     = 52;
            static constexpr uint32 kFlagLoop       = 1u;
            static constexpr uint32 kFlagAnchorRoot = 2u;

            /** @brief 값 하나를 리틀 엔디언 그대로 덧붙입니다(엔진은 리틀 엔디언만 생성한다). */
            template <typename T>
            static void appendValue( vector<uint8>& outBytes, const T& value )
            {
                const size_t offset = outBytes.size();
                outBytes.resize( offset + sizeof( T ) );
                Memory::copy( outBytes.data() + offset, &value, sizeof( T ) );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool MeshVertexAnimation::quantize( const vector<float3>& listPosition, const vector<float3>& listNormal )
    {
        const size_t elementCount = static_cast<size_t>( _frameCount ) * _vertexCount;
        _listFrameVertex.clear();
        const bool bSizeMismatch = listPosition.size() != elementCount || listNormal.size() != elementCount;
        if ( elementCount == 0 || bSizeMismatch )
        {
            SW_LOG_ERROR_ID( "MeshVertexAnimation.VertexAnimationQuantizeExpected", "Vertex animation quantize: expected %# elements, got %# positions and %# normals", elementCount, listPosition.size(), listNormal.size() );
            *this = MeshVertexAnimation{}; // 짓기다(읽기가 아님). 부르는 쪽이 이미 바꾼 프레임 수를 남기면 비어 보이지 않은 채 빈 표를 읽는다.
            return false;
        }
        float3 minimum = listPosition[0];
        float3 maximum = listPosition[0];
        for ( const float3& position : listPosition )
        {
            minimum = float3{ MathUtil::min( minimum._x, position._x ), MathUtil::min( minimum._y, position._y ), MathUtil::min( minimum._z, position._z ) };
            maximum = float3{ MathUtil::max( maximum._x, position._x ), MathUtil::max( maximum._y, position._y ), MathUtil::max( maximum._z, position._z ) };
        }
        _boundsCenter     = float3{ ( minimum._x + maximum._x ) * 0.5f, ( minimum._y + maximum._y ) * 0.5f, ( minimum._z + maximum._z ) * 0.5f };
        _boundsHalfExtent = float3{ ( maximum._x - minimum._x ) * 0.5f, ( maximum._y - minimum._y ) * 0.5f, ( maximum._z - minimum._z ) * 0.5f };
        // 한 축의 크기가 0 이면 정규화 값은 0 이고 풀면 중심이다(0 으로 나누지 않는다).
        const float32 invX = _boundsHalfExtent._x > 0.0f ? 1.0f / _boundsHalfExtent._x : 0.0f;
        const float32 invY = _boundsHalfExtent._y > 0.0f ? 1.0f / _boundsHalfExtent._y : 0.0f;
        const float32 invZ = _boundsHalfExtent._z > 0.0f ? 1.0f / _boundsHalfExtent._z : 0.0f;
        _listFrameVertex.resize( elementCount );
        for ( size_t index = 0; index < elementCount; ++index )
        {
            const float3&               position = listPosition[index];
            const OctahedralNormal      octant   = OctahedralNormal::fromNormal( listNormal[index] );
            MeshVertexAnimationElement& element  = _listFrameVertex[index];
            element._x                           = snorm16::fromFloat( ( position._x - _boundsCenter._x ) * invX ).getRaw();
            element._y                           = snorm16::fromFloat( ( position._y - _boundsCenter._y ) * invY ).getRaw();
            element._z                           = snorm16::fromFloat( ( position._z - _boundsCenter._z ) * invZ ).getRaw();
            element._normalU                     = snorm8::fromFloat( octant._u.toFloat() ).getRaw();
            element._normalV                     = snorm8::fromFloat( octant._v.toFloat() ).getRaw();
        }
        _contentID = IdentityToken::make();
        return true;
    }

    float3 MeshVertexAnimation::unpackPosition( const MeshVertexAnimationElement& element ) const
    {
        return float3{ _boundsCenter._x + _boundsHalfExtent._x * snorm16::fromRaw( element._x ).toFloat(),
                       _boundsCenter._y + _boundsHalfExtent._y * snorm16::fromRaw( element._y ).toFloat(),
                       _boundsCenter._z + _boundsHalfExtent._z * snorm16::fromRaw( element._z ).toFloat() };
    }

    float3 MeshVertexAnimation::unpackNormal( const MeshVertexAnimationElement& element )
    {
        return OctahedralNormal::decodeOctant( snorm8::fromRaw( element._normalU ).toFloat(), snorm8::fromRaw( element._normalV ).toFloat() );
    }

    float3 MeshVertexAnimation::samplePosition( float32 time, uint32 vertexIndex ) const
    {
        if ( isEmpty() || vertexIndex >= _vertexCount )
            return float3{};
        // 셰이더(swLoadVertexAnimation)와 같은 식이다. 반복이면 프레임 수로 감고, 아니면 마지막 프레임에 멈춘다.
        const float32 framePosition = MathUtil::max( time, 0.0f ) * _framesPerSecond;
        const float32 frameCount    = static_cast<float32>( _frameCount );
        float32       wrapped       = framePosition;
        if ( _loopMode == LoopMode::Loop )
            wrapped = framePosition - MathUtil::floor( framePosition / frameCount ) * frameCount;
        else
            wrapped = MathUtil::min( framePosition, frameCount - 1.0f );
        const uint32  firstFrame  = MathUtil::min( static_cast<uint32>( wrapped ), _frameCount - 1u );
        const uint32  secondFrame = ( _loopMode == LoopMode::Loop ) ? ( firstFrame + 1u ) % _frameCount : MathUtil::min( firstFrame + 1u, _frameCount - 1u );
        const float32 alpha       = wrapped - static_cast<float32>( firstFrame );
        const float3  first       = unpackPosition( _listFrameVertex[static_cast<size_t>( firstFrame ) * _vertexCount + vertexIndex] );
        const float3  second      = unpackPosition( _listFrameVertex[static_cast<size_t>( secondFrame ) * _vertexCount + vertexIndex] );
        return float3{ first._x + ( second._x - first._x ) * alpha, first._y + ( second._y - first._y ) * alpha, first._z + ( second._z - first._z ) * alpha };
    }

    void MeshVertexAnimation::makeBytes( vector<uint8>& outBytes ) const
    {
        outBytes.clear();
        outBytes.reserve( MeshVertexAnimationInternal::kHeaderSize + _listFrameVertex.size() * sizeof( MeshVertexAnimationElement ) );
        kFormat.write( outBytes );
        const uint32 flags = ( _loopMode == LoopMode::Loop ? MeshVertexAnimationInternal::kFlagLoop : 0u ) |
                             ( _bAnchorRootMotion == SW_TRUE ? MeshVertexAnimationInternal::kFlagAnchorRoot : 0u );
        MeshVertexAnimationInternal::appendValue( outBytes, _frameCount );
        MeshVertexAnimationInternal::appendValue( outBytes, _vertexCount );
        MeshVertexAnimationInternal::appendValue( outBytes, _framesPerSecond );
        MeshVertexAnimationInternal::appendValue( outBytes, _duration.toSecondsFloat32() ); // 파일은 float 초다
        MeshVertexAnimationInternal::appendValue( outBytes, flags );
        MeshVertexAnimationInternal::appendValue( outBytes, _boundsCenter._x );
        MeshVertexAnimationInternal::appendValue( outBytes, _boundsCenter._y );
        MeshVertexAnimationInternal::appendValue( outBytes, _boundsCenter._z );
        MeshVertexAnimationInternal::appendValue( outBytes, _boundsHalfExtent._x );
        MeshVertexAnimationInternal::appendValue( outBytes, _boundsHalfExtent._y );
        MeshVertexAnimationInternal::appendValue( outBytes, _boundsHalfExtent._z );
        const size_t offset = outBytes.size();
        outBytes.resize( offset + _listFrameVertex.size() * sizeof( MeshVertexAnimationElement ) );
        if ( _listFrameVertex.empty() == false )
            Memory::copy( outBytes.data() + offset, _listFrameVertex.data(), _listFrameVertex.size() * sizeof( MeshVertexAnimationElement ) );
    }

    bool MeshVertexAnimation::readFromBytes( const uint8* pData, size_t byteCount, string_view sourceLabel )
    {
        // 지역 값에 읽고 끝에서 모든 칸을 옮긴다. 진 다시 읽기는 쓰던 표를 남긴다.
        ByteReader reader{ pData, pData != nullptr ? byteCount : 0 };
        if ( kFormat.read( reader, sourceLabel, MeshVertexAnimationInternal::kHeaderSize ) == false )
            return false;
        const uint32  frameCount  = reader.readUint32();
        const uint32  vertexCount = reader.readUint32();
        const float32 frameRate   = reader.readFloat32(); // NaN 은 `<= 0` 을 지나 샘플링에서 미정의 정수 변환이 된다 — 읽기가 거절한다.
        const float32 duration    = reader.readFloat32();
        const uint32  flags       = reader.readUint32();
        float3        boundsCenter{};
        boundsCenter._x = reader.readFloat32();
        boundsCenter._y = reader.readFloat32();
        boundsCenter._z = reader.readFloat32();
        float3 boundsHalfExtent{};
        boundsHalfExtent._x = reader.readFloat32();
        boundsHalfExtent._y = reader.readFloat32();
        boundsHalfExtent._z = reader.readFloat32();
        // 원소 수는 나눠서 맞춘다(`readPodList`) — 곱하면 2^30 프레임 × 2^31 정점이 0 바이트로 넘쳐 머리만 있는 파일이 통과하고 거대한 표를 잡는다.
        Duration   parsedDuration{};
        const bool bReadable = reader.hasFailed() == false && frameCount > 0 && vertexCount > 0 && frameRate > 0.0f && duration >= 0.0f &&
                               Duration::fromKeyUnit( duration, constant::time::kNanosecondsPerSecond, parsedDuration );
        vector<MeshVertexAnimationElement> listFrameVertex;
        const bool                         bMalformedVertexAnimation = bReadable == false || reader.readPodList( listFrameVertex, static_cast<uint64>( frameCount ) * vertexCount ) == false || reader.isFullyRead() == false;
        if ( bMalformedVertexAnimation )
        {
            SW_LOG_ERROR_ID( "MeshVertexAnimation.VertexAnimationMalformedFrames", "Vertex animation '%#' is malformed (%# frames x %# vertices, %# bytes)", sourceLabel, frameCount, vertexCount, byteCount );
            return false;
        }
        _listFrameVertex   = std::move( listFrameVertex );
        _boundsCenter      = boundsCenter;
        _boundsHalfExtent  = boundsHalfExtent;
        _frameCount        = frameCount;
        _vertexCount       = vertexCount;
        _framesPerSecond   = frameRate;
        _duration          = parsedDuration;
        _loopMode          = ( flags & MeshVertexAnimationInternal::kFlagLoop ) != 0 ? LoopMode::Loop : LoopMode::Once;
        _bAnchorRootMotion = ( flags & MeshVertexAnimationInternal::kFlagAnchorRoot ) != 0 ? SW_TRUE : SW_FALSE;
        _contentID         = IdentityToken::make();
        return true;
    }

    bool MeshVertexAnimation::saveToFile( const AbsolutePath& absPath ) const
    {
        vector<uint8> bytes;
        makeBytes( bytes );
        return FileUtil::writeFile( absPath, bytes.data(), bytes.size() ).has_value();
    }

    bool MeshVertexAnimation::loadFromAsset( const AssetID& assetID )
    {
        const string_view path = assetID.view();
        vector<uint8>     bytes;
        if ( AssetIO::readBinaryAsset( assetID, ByteRange::whole(), bytes ) == false )
        {
            SW_LOG_ERROR_ID( "MeshVertexAnimation.VertexAnimationCouldNot", "Vertex animation '%#' could not be read", path );
            return false;
        }
        return readFromBytes( bytes.data(), bytes.size(), path );
    }

    string MeshVertexAnimation::makeCookedPath( string_view meshPath, const hashed_string& clipName )
    {
        if ( StringUtil::endsWith( meshPath, MeshAssetFormat::kExtension, TextCase::IgnoreCase ) == false || clipName.empty() )
            return string{};
        string path{ meshPath.substr( 0, meshPath.size() - MeshAssetFormat::kExtension.size() ) };
        path.append( "." );
        path.append( StringUtil::toLower( clipName.c_str() ) );
        path.append( kExtension.data(), kExtension.size() );
        return path;
    }
} // namespace sw

namespace sw
{
    SW_ASSET_TYPE( MeshVertexAnimation, MeshVertexAnimation::kAssetType );
} // namespace sw
